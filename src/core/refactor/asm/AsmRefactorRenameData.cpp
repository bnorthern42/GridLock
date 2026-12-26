/**
 * @file AsmRefactorRenameData.cpp
 * @brief Assembly symbol/label rename (Global, NASM `.local` + `parent.local`, `%%macro`,
 *        GAS `.L*`, GAS numeric `0:`..`9:`), equates, data widths, `.rodata` extraction,
 *        header directive organization, and safe Move Routine to Sibling File.
 */

#include "AsmRefactorEngine.hpp"

#include "../ast/CodeFormatHelpers.hpp"

#include <QFileInfo>

#include <algorithm>
#include <cctype>
#include <limits>
#include <set>
#include <unordered_set>

namespace gridlock::core::refactor::asm_engine {

namespace {

[[nodiscard]] std::string_view trimSv(std::string_view sv) noexcept {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
  return sv;
}

[[nodiscard]] bool isValidAsmIdent(std::string_view sv, bool allowLeadingDot, bool allowMacroPct) noexcept {
  if (sv.empty()) return false;
  std::size_t i = 0;
  if (allowMacroPct) {
    if (sv.size() < 3 || sv[0] != '%' || sv[1] != '%') return false;
    i = 2;
  } else if (allowLeadingDot) {
    if (sv.size() < 2 || sv[0] != '.') return false;
    i = 1;
  } else {
    const auto u = static_cast<unsigned char>(sv[0]);
    if (std::isalpha(u) == 0 && sv[0] != '_') return false;
    i = 1;
  }
  for (; i < sv.size(); ++i) {
    const auto u = static_cast<unsigned char>(sv[i]);
    if (std::isalnum(u) == 0 && sv[i] != '_' && sv[i] != '$') return false;
  }
  return true;
}

[[nodiscard]] bool spanHits(const ast::SyntaxSpan& sel, const ast::SyntaxSpan& target) noexcept {
  if (sel.isEmpty()) return sel.start >= target.start && sel.start <= target.end;
  return sel.start >= target.start && sel.end <= target.end;
}

[[nodiscard]] ast::FileEdit makeModifyFileEdit(const DocumentId& docId,
                                               const DocumentRevision& rev,
                                               std::vector<ast::SpanEdit> edits) {
  std::sort(edits.begin(), edits.end(), [](const ast::SpanEdit& a, const ast::SpanEdit& b) {
    if (a.span.start != b.span.start) return a.span.start < b.span.start;
    return a.span.end < b.span.end;
  });
  edits.erase(std::unique(edits.begin(), edits.end(),
                          [](const ast::SpanEdit& a, const ast::SpanEdit& b) {
                            return a.span.start == b.span.start && a.span.end == b.span.end;
                          }),
              edits.end());
  ast::FileEdit fe;
  fe.kind = ast::FileEditKind::Modify;
  fe.document = docId;
  fe.expectedRevision = rev;
  fe.edits = std::move(edits);
  return fe;
}

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> err(RefactorErrorCode code, QString msg) {
  return std::unexpected(RefactorError{code, std::move(msg)});
}

}  // namespace

std::expected<ast::PatchSet, RefactorError> planAsmRenameSymbolOrLabel(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view newName,
    const SiblingFilesMap* siblingFiles) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot safely rename labels."));
  }
  const std::string_view trimmedNew = trimSv(newName);
  if (trimmedNew.empty()) {
    return err(RefactorErrorCode::InvalidArguments, QStringLiteral("New symbol name cannot be empty."));
  }

  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const bool isNasm = (dialect == AsmDialect::X86NasmMasm);

  // Locate target occurrence or label def at selection (also allow selecting `1:` including `:`).
  const AsmSymbolOccurrence* targetOcc = nullptr;
  for (const AsmSymbolOccurrence& occ : prog.occurrences) {
    ast::SyntaxSpan hitSpan = occ.span;
    if (occ.role == AsmSymbolRole::LabelDef && occ.span.end < source.size() &&
        source[occ.span.end] == ':') {
      hitSpan.end += 1;
    }
    if (spanHits(selection, occ.span) || spanHits(selection, hitSpan)) {
      targetOcc = &occ;
      break;
    }
  }
  if (!targetOcc) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Place cursor on an assembly label or symbol."));
  }

  // Case A: GAS numeric local label (`0:`..`9:` or `1f`/`1b`).
  if (!isNasm && (targetOcc->numericId >= 0)) {
    if (trimmedNew.size() != 1 || trimmedNew[0] < '0' || trimmedNew[0] > '9') {
      return err(RefactorErrorCode::InvalidArguments,
                 QStringLiteral("GAS numeric labels must be renumbered to a single digit 0..9."));
    }
    const int oldNum = targetOcc->numericId;
    const int newNum = trimmedNew[0] - '0';
    if (oldNum == newNum) {
      return err(RefactorErrorCode::InvalidArguments, QStringLiteral("New numeric label matches current digit."));
    }

    // Resolve the target label definition `defIdx`.
    std::optional<std::size_t> defLblIdx;
    if (targetOcc->role == AsmSymbolRole::LabelDef) {
      for (std::size_t i = 0; i < prog.labels.size(); ++i) {
        if (prog.labels[i].kind == AsmLabelKind::GasNumeric &&
            prog.labels[i].nameSpan == targetOcc->span) {
          defLblIdx = i;
          break;
        }
      }
    } else if (targetOcc->role == AsmSymbolRole::NumericRef) {
      const std::uint32_t refLine = targetOcc->lineIndex;
      if (targetOcc->numericForward) {
        for (std::size_t i = 0; i < prog.labels.size(); ++i) {
          if (prog.labels[i].kind == AsmLabelKind::GasNumeric && prog.labels[i].numericId == oldNum &&
              prog.labels[i].sectionIndex == targetOcc->sectionIndex &&
              prog.labels[i].lineIndex > refLine) {
            defLblIdx = i;
            break;
          }
        }
      } else {
        for (std::size_t i = prog.labels.size(); i > 0; --i) {
          const std::size_t idx = i - 1;
          if (prog.labels[idx].kind == AsmLabelKind::GasNumeric && prog.labels[idx].numericId == oldNum &&
              prog.labels[idx].sectionIndex == targetOcc->sectionIndex &&
              prog.labels[idx].lineIndex <= refLine) {
            defLblIdx = idx;
            break;
          }
        }
      }
    }
    if (!defLblIdx.has_value()) {
      return err(RefactorErrorCode::InvalidSelection,
                 QStringLiteral("Could not resolve GAS numeric label definition in section."));
    }

    const AsmLabelDef& defLbl = prog.labels[*defLblIdx];
    const auto routIdx = prog.routineAtLine(defLbl.lineIndex);
    std::uint32_t scopeStart = routIdx ? prog.routines[*routIdx].startLine
                                       : prog.sections[defLbl.sectionIndex].startLine;
    std::uint32_t scopeEnd = routIdx ? prog.routines[*routIdx].endLine
                                     : prog.sections[defLbl.sectionIndex].endLine;

    // Narrow to immediate previous/next same-digit label definitions inside scope.
    std::uint32_t prevSameLine = scopeStart;
    std::uint32_t nextSameLine = scopeEnd;
    for (const AsmLabelDef& other : prog.labels) {
      if (other.kind != AsmLabelKind::GasNumeric || other.numericId != oldNum ||
          other.sectionIndex != defLbl.sectionIndex) {
        continue;
      }
      if (other.lineIndex >= scopeStart && other.lineIndex < defLbl.lineIndex) {
        prevSameLine = std::max(prevSameLine, other.lineIndex);
      } else if (other.lineIndex > defLbl.lineIndex && other.lineIndex <= scopeEnd) {
        nextSameLine = std::min(nextSameLine, other.lineIndex);
      }
    }

    // Refuse cleanly if scope spans an Opaque `#if`/macro boundary!
    if (defLbl.isOpaque || prog.hasOpaqueInLines(scopeStart, scopeEnd)) {
      return err(RefactorErrorCode::SemanticConflict,
                 QStringLiteral("Refused numeric label renumbering across Opaque preprocessor or macro region."));
    }

    // Refuse if `newNum:` already exists in `[prevSameLine, nextSameLine]`.
    for (const AsmLabelDef& other : prog.labels) {
      if (other.kind == AsmLabelKind::GasNumeric && other.numericId == newNum &&
          other.sectionIndex == defLbl.sectionIndex &&
          other.lineIndex >= prevSameLine && other.lineIndex <= nextSameLine) {
        return err(RefactorErrorCode::SemanticConflict,
                   QStringLiteral("Numeric label '%1:' already exists in reachable scope.").arg(newNum));
      }
    }

    std::vector<ast::SpanEdit> edits;
    edits.push_back(ast::SpanEdit{defLbl.nameSpan, std::string(trimmedNew)});
    for (const AsmSymbolOccurrence& occ : prog.occurrences) {
      if (occ.role != AsmSymbolRole::NumericRef || occ.numericId != oldNum ||
          occ.sectionIndex != defLbl.sectionIndex) {
        continue;
      }
      const bool pointsToDef =
          (occ.numericForward && occ.lineIndex >= prevSameLine && occ.lineIndex < defLbl.lineIndex) ||
          (!occ.numericForward && occ.lineIndex > defLbl.lineIndex && occ.lineIndex <= nextSameLine);
      if (pointsToDef) {
        ast::SyntaxSpan digitSpan = occ.span;
        digitSpan.end = digitSpan.start + 1;
        edits.push_back(ast::SpanEdit{digitSpan, std::string(trimmedNew)});
      }
    }

    ast::PatchSet patch;
    patch.title = QStringLiteral("Renumber GAS Numeric Label '%1:' to '%2:'").arg(oldNum).arg(newNum);
    patch.description = QStringLiteral("Renumber GAS numeric label and matching %1f/%1b references.").arg(oldNum);
    patch.actionKind = ast::ActionKind::Rename;
    patch.requiresPreview = false;
    patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
    return patch;
  }

  // Case B: NASM `%%macro` local label rename (strictly scoped to enclosing `%macro`).
  if (isNasm && (targetOcc->role == AsmSymbolRole::MacroLocal || targetOcc->name.starts_with("%%"))) {
    if (targetOcc->macroIndex < 0) {
      return err(RefactorErrorCode::InvalidSelection,
                 QStringLiteral("NASM '%%' macro-local label is outside any %macro block."));
    }
    if (!isValidAsmIdent(trimmedNew, false, true)) {
      return err(RefactorErrorCode::InvalidArguments,
                 QStringLiteral("NASM macro-local label must start with '%%' (e.g. '%%retry')."));
    }
    if (targetOcc->name == trimmedNew) {
      return err(RefactorErrorCode::InvalidArguments, QStringLiteral("New macro label matches current name."));
    }
    std::vector<ast::SpanEdit> edits;
    for (const AsmSymbolOccurrence& occ : prog.occurrences) {
      if (occ.macroIndex != targetOcc->macroIndex) continue;
      if (occ.name == trimmedNew) {
        return err(RefactorErrorCode::SemanticConflict,
                   QStringLiteral("Macro-local label '%1' already exists in macro.").arg(
                       QString::fromUtf8(trimmedNew.data(), static_cast<qsizetype>(trimmedNew.size()))));
      }
      if (occ.name == targetOcc->name) {
        edits.push_back(ast::SpanEdit{occ.span, std::string(trimmedNew)});
      }
    }
    ast::PatchSet patch;
    patch.title = QStringLiteral("Rename Macro Label '%1' to '%2'")
                      .arg(QString::fromStdString(targetOcc->name),
                           QString::fromUtf8(trimmedNew.data(), static_cast<qsizetype>(trimmedNew.size())));
    patch.actionKind = ast::ActionKind::Rename;
    patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
    return patch;
  }

  // Case C: NASM `.local` label (either bare `.loop` or qualified `func_a.loop`).
  const bool isNasmLocal =
      isNasm && ((!targetOcc->name.empty() && targetOcc->name[0] == '.') || targetOcc->isQualifiedNasmLocal);
  if (isNasmLocal) {
    std::string ownerParent = targetOcc->parentLabelName;
    std::string oldLocal = targetOcc->name;
    if (targetOcc->isQualifiedNasmLocal) {
      const std::size_t dot = targetOcc->name.find('.');
      ownerParent = targetOcc->name.substr(0, dot);
      oldLocal = targetOcc->name.substr(dot);
    }
    if (!isValidAsmIdent(trimmedNew, true, false) || isAsmReservedIdentifier(trimmedNew, dialect)) {
      return err(RefactorErrorCode::InvalidArguments,
                 QStringLiteral("NASM local label must start with '.' and not collide with reserved words."));
    }
    if (oldLocal == trimmedNew) {
      return err(RefactorErrorCode::InvalidArguments, QStringLiteral("New label name matches current name."));
    }

    const std::string oldQualified = ownerParent.empty() ? std::string() : (ownerParent + oldLocal);
    const std::string newQualified =
        ownerParent.empty() ? std::string() : (ownerParent + std::string(trimmedNew));

    bool sawDef = false;
    std::vector<ast::SpanEdit> edits;
    for (const AsmSymbolOccurrence& occ : prog.occurrences) {
      if (occ.macroIndex >= 0) continue;
      if (occ.parentLabelName == ownerParent && !occ.isQualifiedNasmLocal) {
        if (occ.name == trimmedNew) {
          return err(RefactorErrorCode::SemanticConflict,
                     QStringLiteral("Label '%1' already exists under '%2'.")
                         .arg(QString::fromUtf8(trimmedNew.data(), static_cast<qsizetype>(trimmedNew.size())),
                              QString::fromStdString(ownerParent)));
        }
        if (occ.name == oldLocal) {
          if (occ.role == AsmSymbolRole::LabelDef) sawDef = true;
          edits.push_back(ast::SpanEdit{occ.span, std::string(trimmedNew)});
        }
      } else if (!oldQualified.empty() && occ.isQualifiedNasmLocal) {
        if (occ.name == newQualified) {
          return err(RefactorErrorCode::SemanticConflict,
                     QStringLiteral("Qualified label '%1' already exists.").arg(QString::fromStdString(newQualified)));
        }
        if (occ.name == oldQualified) {
          edits.push_back(ast::SpanEdit{occ.span, newQualified});
        }
      }
    }
    if (!sawDef) {
      return err(RefactorErrorCode::InvalidSelection,
                 QStringLiteral("Local label '%1' has no definition under '%2'.")
                     .arg(QString::fromStdString(oldLocal), QString::fromStdString(ownerParent)));
    }
    ast::PatchSet patch;
    patch.title = QStringLiteral("Rename NASM Local Label '%1' to '%2'")
                      .arg(QString::fromStdString(oldLocal),
                           QString::fromUtf8(trimmedNew.data(), static_cast<qsizetype>(trimmedNew.size())));
    patch.description = QStringLiteral("Rename NASM local label inside '%1' (including qualified refs).")
                            .arg(QString::fromStdString(ownerParent));
    patch.actionKind = ast::ActionKind::Rename;
    patch.requiresPreview = false;
    patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
    return patch;
  }

  // Case D: Global symbol or GAS `.L*` local label rename.
  const bool isGasDotL = (!isNasm && targetOcc->name.starts_with(".L"));
  if (isAsmReservedIdentifier(trimmedNew, dialect)) {
    return err(RefactorErrorCode::InvalidArguments,
               QStringLiteral("'%1' collides with an assembly register, mnemonic, or directive.")
                   .arg(QString::fromUtf8(trimmedNew.data(), static_cast<qsizetype>(trimmedNew.size()))));
  }
  if (isGasDotL) {
    if (!trimmedNew.starts_with(".L") || !isValidAsmIdent(trimmedNew, true, false)) {
      return err(RefactorErrorCode::InvalidArguments,
                 QStringLiteral("GAS local labels must start with '.L'."));
    }
  } else {
    if (!isValidAsmIdent(trimmedNew, false, false)) {
      return err(RefactorErrorCode::InvalidArguments,
                 QStringLiteral("'%1' is not a valid assembly symbol identifier.")
                     .arg(QString::fromUtf8(trimmedNew.data(), static_cast<qsizetype>(trimmedNew.size()))));
    }
  }
  const std::string oldName = targetOcc->name;
  if (oldName == trimmedNew) {
    return err(RefactorErrorCode::InvalidArguments, QStringLiteral("New symbol name matches current name."));
  }

  bool sawDef = false;
  std::vector<ast::SpanEdit> edits;
  for (const AsmSymbolOccurrence& occ : prog.occurrences) {
    if (occ.name == trimmedNew) {
      return err(RefactorErrorCode::SemanticConflict,
                 QStringLiteral("Symbol '%1' already exists in file.")
                     .arg(QString::fromUtf8(trimmedNew.data(), static_cast<qsizetype>(trimmedNew.size()))));
    }
    if (occ.name == oldName) {
      if (occ.role == AsmSymbolRole::LabelDef || occ.role == AsmSymbolRole::EquateDef) sawDef = true;
      edits.push_back(ast::SpanEdit{occ.span, std::string(trimmedNew)});
    } else if (isNasm && occ.isQualifiedNasmLocal && occ.name.starts_with(oldName + ".")) {
      ast::SyntaxSpan parentSpan = occ.span;
      parentSpan.end = parentSpan.start + oldName.size();
      edits.push_back(ast::SpanEdit{parentSpan, std::string(trimmedNew)});
    }
  }
  if (!sawDef) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Symbol '%1' has no definition in current file.").arg(QString::fromStdString(oldName)));
  }

  ast::PatchSet patch;
  patch.title = QStringLiteral("Rename Symbol '%1' to '%2'")
                    .arg(QString::fromStdString(oldName),
                         QString::fromUtf8(trimmedNew.data(), static_cast<qsizetype>(trimmedNew.size())));
  patch.description = QStringLiteral("Rename assembly symbol across %1 occurrence(s).").arg(edits.size());
  patch.actionKind = ast::ActionKind::Rename;
  patch.requiresPreview = false;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));

  // Optional cross-file global symbol rename across sibling workspace files (requiresPreview = true).
  if (!isGasDotL && siblingFiles != nullptr) {
    for (const auto& [sibPath, sibEntry] : *siblingFiles) {
      if (QString::fromStdString(sibPath) == docId.filePath) continue;
      const AsmProgram sibProg = parseAsm(sibEntry.first, dialect, isPreprocessed);
      std::vector<ast::SpanEdit> sibEdits;
      for (const AsmSymbolOccurrence& occ : sibProg.occurrences) {
        if (occ.name == trimmedNew) {
          return err(RefactorErrorCode::SemanticConflict,
                     QStringLiteral("Symbol '%1' already exists in sibling file '%2'.")
                         .arg(QString::fromUtf8(trimmedNew.data(), static_cast<qsizetype>(trimmedNew.size())),
                              QString::fromStdString(sibPath)));
        }
        if (occ.name == oldName) {
          sibEdits.push_back(ast::SpanEdit{occ.span, std::string(trimmedNew)});
        }
      }
      if (!sibEdits.empty()) {
        patch.requiresPreview = true;
        patch.fileEdits.push_back(makeModifyFileEdit(
            DocumentId::fromPath(QString::fromStdString(sibPath)), sibEntry.second, std::move(sibEdits)));
      }
    }
  }
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmExtractEquate(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view constName,
    bool replaceAllDuplicates) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot extract equate."));
  }
  if (selection.isEmpty() || selection.end > source.size()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Select a single-line immediate constant to extract."));
  }
  const std::string_view nameSv = trimSv(constName);
  if (!isValidAsmIdent(nameSv, false, false) || isAsmReservedIdentifier(nameSv, dialect)) {
    return err(RefactorErrorCode::InvalidArguments,
               QStringLiteral("'%1' is invalid or collides with a reserved assembly word.")
                   .arg(QString::fromUtf8(nameSv.data(), static_cast<qsizetype>(nameSv.size()))));
  }

  std::uint64_t ts = selection.start;
  std::uint64_t te = selection.end;
  while (ts < te && (source[ts] == ' ' || source[ts] == '\t')) ++ts;
  while (te > ts && (source[te - 1] == ' ' || source[te - 1] == '\t')) --te;
  const std::string_view rawSel = source.substr(ts, te - ts);
  if (rawSel.empty() || rawSel.find('\n') != std::string_view::npos) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Equate selection must be a non-empty single-line constant."));
  }

  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  for (const AsmSymbolOccurrence& occ : prog.occurrences) {
    if (occ.name == nameSv) {
      return err(RefactorErrorCode::SemanticConflict,
                 QStringLiteral("Symbol '%1' already exists in file.")
                     .arg(QString::fromUtf8(nameSv.data(), static_cast<qsizetype>(nameSv.size()))));
    }
  }

  std::string rawVal(rawSel);
  std::string replacement(nameSv);
  if (dialect == AsmDialect::X86Gas && rawVal.size() > 1 && rawVal[0] == '$') {
    rawVal.erase(rawVal.begin());
    replacement = "$" + std::string(nameSv);
  } else if ((dialect == AsmDialect::AArch64Gas || dialect == AsmDialect::Arm32Gas) &&
             rawVal.size() > 1 && rawVal[0] == '#') {
    rawVal.erase(rawVal.begin());
    replacement = "#" + std::string(nameSv);
  }

  // Find clean header insertion offset above nearest section/routine preceding selection.
  std::uint64_t insertPos = 0;
  for (const AsmDirective& d : prog.directives) {
    if (d.span.start >= ts) break;
    if (d.kind == AsmDirectiveKind::Section) {
      insertPos = prog.stream.lines[d.lineIndex].start;
    }
  }
  if (insertPos == 0 && dialect != AsmDialect::X86NasmMasm) {
    for (const AsmLabelDef& lbl : prog.labels) {
      if (lbl.span.start >= ts) break;
      if (lbl.kind == AsmLabelKind::Global) insertPos = prog.stream.lines[lbl.lineIndex].start;
    }
  }

  const std::string_view eol = ast::detectLineEnding(source);
  const std::string defLine =
      (dialect == AsmDialect::X86NasmMasm)
          ? (std::string(nameSv) + " equ " + rawVal + std::string(eol))
          : (".equ " + std::string(nameSv) + ", " + rawVal + std::string(eol));

  std::vector<ast::SpanEdit> edits;
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{insertPos, insertPos, 0, 0}, defLine});
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{ts, te, 0, 0}, replacement});

  if (replaceAllDuplicates) {
    for (const AsmInstruction& ins : prog.instructions) {
      if (ins.isOpaque) continue;
      for (const AsmOperand& op : ins.operands) {
        if (op.kind == AsmOperandKind::Immediate && op.rawText == rawSel &&
            !(op.span.start == ts && op.span.end == te)) {
          edits.push_back(ast::SpanEdit{op.span, replacement});
        }
      }
    }
  }

  ast::PatchSet patch;
  patch.title = QStringLiteral("Extract Constant '%1'")
                    .arg(QString::fromUtf8(nameSv.data(), static_cast<qsizetype>(nameSv.size())));
  patch.actionKind = ast::ActionKind::Extract;
  patch.requiresPreview = false;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmInlineEquate(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot inline equate."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);

  std::string symName;
  for (const AsmSymbolOccurrence& occ : prog.occurrences) {
    if (spanHits(selection, occ.span)) {
      symName = occ.name;
      break;
    }
  }
  if (symName.empty()) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Place cursor on an equate constant."));
  }

  std::vector<const AsmDirective*> defs;
  for (const AsmDirective& d : prog.directives) {
    if ((d.kind == AsmDirectiveKind::Equ || d.kind == AsmDirectiveKind::Set ||
         d.kind == AsmDirectiveKind::Define || d.kind == AsmDirectiveKind::Assign) &&
        d.symbolName == symName) {
      defs.push_back(&d);
    }
  }
  if (defs.empty()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("'%1' is not a file-local equate or constant definition.")
                   .arg(QString::fromStdString(symName)));
  }
  if (defs.size() > 1) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused to inline '%1': redefined multiple times (e.g. via .set or %%assign).")
                   .arg(QString::fromStdString(symName)));
  }
  const AsmDirective& def = *defs.front();
  if (def.isOpaque || def.valueText.empty()) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused to inline '%1': definition is inside an Opaque region or empty.")
                   .arg(QString::fromStdString(symName)));
  }

  std::vector<ast::SpanEdit> edits;
  for (const AsmSymbolOccurrence& occ : prog.occurrences) {
    if (occ.name != symName || occ.role == AsmSymbolRole::EquateDef) continue;
    if (occ.isOpaque) {
      return err(RefactorErrorCode::SemanticConflict,
                 QStringLiteral("Refused to inline '%1': referenced inside an Opaque region.")
                     .arg(QString::fromStdString(symName)));
    }
    edits.push_back(ast::SpanEdit{occ.span, def.valueText});
  }
  if (edits.empty()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("No references found to inline for '%1'.").arg(QString::fromStdString(symName)));
  }

  // Remove the equate definition line itself since all uses are replaced.
  const AsmLineRecord& defLine = prog.stream.lines[def.lineIndex];
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{defLine.start, defLine.eolEnd, def.lineIndex, 0}, ""});

  ast::PatchSet patch;
  patch.title = QStringLiteral("Inline Equate '%1'").arg(QString::fromStdString(symName));
  patch.actionKind = ast::ActionKind::Inline;
  patch.requiresPreview = false;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
  return patch;
}

}  // namespace gridlock::core::refactor::asm_engine
