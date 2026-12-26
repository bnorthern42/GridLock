/**
 * @file AsmRefactorDataAndMove.cpp
 * @brief Assembly data-width conversion, `.rodata` extraction, header directive organization,
 *        and Move Routine to Sibling File planners.
 */

#include "AsmRefactorEngine.hpp"

#include "../ast/CodeFormatHelpers.hpp"

#include <QFileInfo>

#include <algorithm>
#include <unordered_set>

namespace gridlock::core::refactor::asm_engine {

namespace {

[[nodiscard]] std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

[[nodiscard]] std::string_view trimSv(std::string_view sv) noexcept {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
  return sv;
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

[[nodiscard]] bool fitsInWidth(std::int64_t val, std::uint32_t widthBytes) noexcept {
  if (widthBytes == 1) return val >= -128 && val <= 255;
  if (widthBytes == 2) return val >= -32768 && val <= 65535;
  if (widthBytes == 4) return val >= -2147483648LL && val <= 4294967295LL;
  if (widthBytes == 8) return true;
  return false;
}

[[nodiscard]] std::uint32_t directiveWidthBytes(std::string_view low, bool isNasm) noexcept {
  if (isNasm) {
    if (low == "db") return 1;
    if (low == "dw") return 2;
    if (low == "dd") return 4;
    if (low == "dq") return 8;
    return 0;
  }
  if (low == ".byte") return 1;
  if (low == ".hword" || low == ".short" || low == ".2byte") return 2;
  if (low == ".word" || low == ".long" || low == ".4byte") return 4;
  if (low == ".quad" || low == ".8byte") return 8;
  return 0;
}

[[nodiscard]] std::string nextWidthDirective(std::uint32_t curWidth, bool isNasm) {
  if (isNasm) {
    if (curWidth == 1) return "dw";
    if (curWidth == 2) return "dd";
    if (curWidth == 4) return "dq";
    return "db";
  }
  if (curWidth == 1) return ".hword";
  if (curWidth == 2) return ".long";
  if (curWidth == 4) return ".quad";
  return ".byte";
}

}  // namespace

std::expected<ast::PatchSet, RefactorError> planAsmConvertDataWidth(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view targetDirective) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot convert data directive width."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const bool isNasm = (dialect == AsmDialect::X86NasmMasm);
  const auto [selLine, selCol] = prog.stream.lineColAt(selection.start);
  (void)selCol;

  const AsmDataDef* target = nullptr;
  for (const AsmDataDef& d : prog.dataDefs) {
    if (d.lineIndex == selLine) {
      target = &d;
      break;
    }
  }
  if (!target || target->isString || target->isSpaceReserve || target->widthBytes == 0) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Place cursor on a numeric data directive (db/dw/dd/dq or .byte/.hword/.long/.quad)."));
  }

  const std::string newDir =
      trimSv(targetDirective).empty() ? nextWidthDirective(target->widthBytes, isNasm)
                                      : asciiLower(trimSv(targetDirective));
  const std::uint32_t newWidth = directiveWidthBytes(newDir, isNasm);
  if (newWidth == 0) {
    return err(RefactorErrorCode::InvalidArguments,
               QStringLiteral("Unsupported target data directive '%1'.").arg(QString::fromStdString(newDir)));
  }

  for (const AsmDataItem& item : target->items) {
    if (item.intValue.has_value() && !fitsInWidth(*item.intValue, newWidth)) {
      return err(RefactorErrorCode::SemanticConflict,
                 QStringLiteral("Literal %1 overflows %2-byte target width '%3'.")
                     .arg(*item.intValue).arg(newWidth).arg(QString::fromStdString(newDir)));
    }
  }

  ast::PatchSet patch;
  patch.title = QStringLiteral("Convert Data Width '%1' -> '%2'")
                    .arg(QString::fromStdString(target->directive), QString::fromStdString(newDir));
  patch.actionKind = ast::ActionKind::Convert;
  patch.requiresPreview = true;
  if (newWidth != target->widthBytes) {
    patch.warnings.push_back(
        QStringLiteral("Changing data width from %1 to %2 bytes alters memory layout and downstream offsets.")
            .arg(target->widthBytes).arg(newWidth));
  }
  patch.fileEdits.push_back(makeModifyFileEdit(
      docId, rev, {ast::SpanEdit{target->directiveSpan, newDir}}));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmExtractToRodata(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view labelName) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot extract to .rodata."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const auto [selLine, selCol] = prog.stream.lineColAt(selection.start);
  (void)selCol;

  const AsmDataDef* target = nullptr;
  for (const AsmDataDef& d : prog.dataDefs) {
    if (d.lineIndex == selLine) {
      target = &d;
      break;
    }
  }
  if (!target) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Place cursor on an inline string or data definition to move to .rodata."));
  }
  if (target->sectionIndex < prog.sections.size() && prog.sections[target->sectionIndex].isReadOnlyData) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Data definition is already in .rodata."));
  }

  std::unordered_set<std::string> occupied;
  for (const AsmSymbolOccurrence& occ : prog.occurrences) occupied.insert(occ.name);
  const std::string chosenLabel =
      trimSv(labelName).empty()
          ? (target->labelName.empty() ? ast::generateFreshName("rodata_const", occupied) : target->labelName)
          : std::string(trimSv(labelName));

  const bool isNasm = (dialect == AsmDialect::X86NasmMasm);
  const std::string_view eol = ast::detectLineEnding(source);
  const AsmLineRecord& lnRec = prog.stream.lines[target->lineIndex];
  const std::string dataBody = std::string(trimSv(target->span.slice(source)));

  std::string roBlock;
  roBlock += std::string(eol);
  roBlock += isNasm ? "section .rodata" : ".section .rodata";
  roBlock += std::string(eol);
  roBlock += chosenLabel + ":" + std::string(eol);
  roBlock += "    " + dataBody + std::string(eol);
  roBlock += isNasm ? "section .text" : ".text";
  roBlock += std::string(eol);

  std::vector<ast::SpanEdit> edits;
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{lnRec.start, lnRec.eolEnd, target->lineIndex, 0}, ""});
  edits.push_back(ast::SpanEdit{
      ast::SyntaxSpan{static_cast<std::uint64_t>(source.size()),
                      static_cast<std::uint64_t>(source.size()), 0, 0},
      roBlock});

  ast::PatchSet patch;
  patch.title = QStringLiteral("Extract Data to .rodata as '%1'").arg(QString::fromStdString(chosenLabel));
  patch.actionKind = ast::ActionKind::Extract;
  patch.requiresPreview = true;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmOrganizeDirectives(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot organize directives."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  if (prog.stream.lines.empty()) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Document is empty."));
  }

  std::uint32_t headerEndLine = static_cast<std::uint32_t>(prog.stream.lines.size());
  for (const AsmStatement& st : prog.statements) {
    if (st.isOpaque || st.kind == AsmStatementKind::Instruction ||
        st.kind == AsmStatementKind::Label || st.kind == AsmStatementKind::Data) {
      headerEndLine = std::min(headerEndLine, st.lineIndex);
      break;
    }
    if (st.kind == AsmStatementKind::Directive) {
      const AsmDirective& d = prog.directives[st.detailIndex];
      if (d.kind == AsmDirectiveKind::Section || d.kind == AsmDirectiveKind::MacroBegin) {
        headerEndLine = std::min(headerEndLine, st.lineIndex);
        break;
      }
    }
  }

  std::vector<std::string> includes, externs, globals, others;
  std::uint32_t firstDirLine = headerEndLine;
  std::uint32_t lastDirLine = 0;
  bool foundAny = false;

  for (const AsmDirective& d : prog.directives) {
    if (d.lineIndex >= headerEndLine) continue;
    const AsmLineRecord& lr = prog.stream.lines[d.lineIndex];
    const std::string lineText(source.substr(lr.start, lr.end - lr.start));
    if (d.kind == AsmDirectiveKind::Include) includes.push_back(lineText);
    else if (d.kind == AsmDirectiveKind::Extern) externs.push_back(lineText);
    else if (d.kind == AsmDirectiveKind::Global) globals.push_back(lineText);
    else others.push_back(lineText);
    firstDirLine = std::min(firstDirLine, d.lineIndex);
    lastDirLine = std::max(lastDirLine, d.lineIndex);
    foundAny = true;
  }
  if (!foundAny) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("No header include/extern/global directives found to organize."));
  }

  auto sortDedup = [](std::vector<std::string>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
  };
  sortDedup(includes);
  sortDedup(externs);
  sortDedup(globals);

  const std::string_view eol = ast::detectLineEnding(source);
  std::string rebuilt;
  auto emitGroup = [&](const std::vector<std::string>& g) {
    for (const std::string& l : g) rebuilt += l + std::string(eol);
  };
  emitGroup(includes);
  emitGroup(externs);
  emitGroup(globals);
  emitGroup(others);

  const std::uint64_t replaceStart = prog.stream.lines[firstDirLine].start;
  const std::uint64_t replaceEnd = prog.stream.lines[lastDirLine].eolEnd;

  ast::PatchSet patch;
  patch.title = QStringLiteral("Organize Header Directives");
  patch.actionKind = ast::ActionKind::Organize;
  patch.requiresPreview = false;
  patch.fileEdits.push_back(makeModifyFileEdit(
      docId, rev, {ast::SpanEdit{ast::SyntaxSpan{replaceStart, replaceEnd, firstDirLine, 0}, rebuilt}}));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmMoveRoutineToFile(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    const QString& targetFileStem) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot move routine."));
  }
  const QString stem = targetFileStem.trimmed();
  if (stem.isEmpty()) {
    return err(RefactorErrorCode::InvalidArguments, QStringLiteral("Target sibling file stem is empty."));
  }

  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const auto [selLine, selCol] = prog.stream.lineColAt(selection.start);
  (void)selCol;
  const auto routIdx = prog.routineAtLine(selLine);
  if (!routIdx.has_value()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Place cursor inside a routine to move to a sibling file."));
  }
  const AsmRoutine& r = prog.routines[*routIdx];
  if (r.hasOpaqueRegion) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Move Routine: routine contains an Opaque preprocessor/macro block."));
  }

  for (std::size_t si = r.stmtBegin; si < r.stmtEnd; ++si) {
    const AsmStatement& st = prog.statements[si];
    if (st.kind != AsmStatementKind::Instruction) continue;
    const AsmInstruction& ins = prog.instructions[st.detailIndex];
    for (const AsmOperand& op : ins.operands) {
      if (op.isNumericBranchTarget) {
        const AsmRoutineCfg cfg = buildRoutineCfg(prog, *routIdx);
        const AsmRangeLiveness rl = analyzeRange(prog, cfg, r.startLine, r.endLine);
        if (!rl.externalBranchTargets.empty()) {
          return err(RefactorErrorCode::SemanticConflict,
                     QStringLiteral("Refused Move Routine: numeric label branch crosses routine boundary."));
        }
      }
      if (op.kind == AsmOperandKind::Expression && op.rawText.find('-') != std::string::npos &&
          op.extraSymbols.size() >= 2) {
        return err(RefactorErrorCode::SemanticConflict,
                   QStringLiteral("Refused Move Routine: PC-relative/symbol difference expression '%1' "
                                  "cannot safely cross object-file boundaries.")
                       .arg(QString::fromStdString(op.rawText)));
      }
    }
  }

  const bool isNasm = (dialect == AsmDialect::X86NasmMasm);
  const std::string_view eol = ast::detectLineEnding(source);
  const std::uint64_t rStart = prog.stream.lines[r.startLine].start;
  const std::uint64_t rEnd = prog.stream.lines[r.endLine].eolEnd;
  const std::string routineText(source.substr(rStart, rEnd - rStart));

  const QFileInfo fi(docId.filePath);
  const QString ext = fi.suffix().isEmpty() ? (isNasm ? QStringLiteral("nasm") : QStringLiteral("s"))
                                            : fi.suffix();
  const QString targetPath = fi.dir().filePath(stem.endsWith("." + ext) ? stem : (stem + "." + ext));

  std::vector<ast::SpanEdit> srcEdits;
  const std::string externLine =
      (isNasm ? ("extern " + r.name) : (".extern " + r.name)) + std::string(eol);
  srcEdits.push_back(ast::SpanEdit{ast::SyntaxSpan{0, 0, 0, 0}, externLine});
  srcEdits.push_back(ast::SpanEdit{ast::SyntaxSpan{rStart, rEnd, r.startLine, 0}, ""});

  for (const AsmDirective& d : prog.directives) {
    if (d.kind == AsmDirectiveKind::Global && d.symbolName == r.name) {
      const AsmLineRecord& lr = prog.stream.lines[d.lineIndex];
      srcEdits.push_back(ast::SpanEdit{ast::SyntaxSpan{lr.start, lr.eolEnd, d.lineIndex, 0}, ""});
    }
  }

  std::string targetContent;
  targetContent += isNasm ? "section .text" : ".text";
  targetContent += std::string(eol);
  targetContent += (isNasm ? ("global " + r.name) : (".global " + r.name)) + std::string(eol);
  targetContent += routineText;

  ast::FileEdit createTarget;
  createTarget.kind = ast::FileEditKind::CreateFile;
  createTarget.document = DocumentId::fromPath(targetPath);
  createTarget.newPath = targetPath;
  createTarget.initialContentUtf8 =
      QByteArray(targetContent.data(), static_cast<qsizetype>(targetContent.size()));

  ast::PatchSet patch;
  patch.title = QStringLiteral("Move Routine '%1' to '%2'")
                    .arg(QString::fromStdString(r.name), QFileInfo(targetPath).fileName());
  patch.description = QStringLiteral("Move routine to sibling file with global/extern linkage.");
  patch.actionKind = ast::ActionKind::Move;
  patch.requiresPreview = true;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(srcEdits)));
  patch.fileEdits.push_back(std::move(createTarget));
  return patch;
}

}  // namespace gridlock::core::refactor::asm_engine
