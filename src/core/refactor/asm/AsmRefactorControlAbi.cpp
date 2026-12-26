/**
 * @file AsmRefactorControlAbi.cpp
 * @brief CFG- and liveness-safe Assembly refactoring planners: Extract/Inline Subroutine,
 *        Invert Branch & Swap Block, Local Register Rename, Callee-Saved Prologue/Epilogue
 *        (SysV AMD64 / AAPCS64 / AAPCS32), Stack-Frame Slot Alias, and Extract/Inline Macro.
 */

#include "AsmRefactorEngine.hpp"

#include "../ast/CodeFormatHelpers.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::refactor::asm_engine {

namespace {

[[nodiscard]] std::string_view trimSv(std::string_view sv) noexcept {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
  return sv;
}

[[nodiscard]] std::string commentPrefix(AsmDialect d) {
  switch (d) {
    case AsmDialect::X86NasmMasm: return ";";
    case AsmDialect::X86Gas: return "#";
    case AsmDialect::AArch64Gas: return "//";
    case AsmDialect::Arm32Gas: return "@";
    case AsmDialect::Unknown: return "#";
  }
  return "#";
}

[[nodiscard]] std::string joinVec(const std::vector<std::string>& v, std::string_view sep) {
  if (v.empty()) return "none";
  std::string out;
  for (std::size_t i = 0; i < v.size(); ++i) {
    if (i > 0) out += sep;
    out += v[i];
  }
  return out;
}

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> err(RefactorErrorCode code, QString msg) {
  return std::unexpected(RefactorError{code, std::move(msg)});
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

[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> selectedLineRange(
    const AsmProgram& prog, ast::SyntaxSpan sel) noexcept {
  const auto [sLine, sCol] = prog.stream.lineColAt(sel.start);
  (void)sCol;
  std::uint64_t endByte = sel.end;
  if (endByte > sel.start && endByte > 0 && endByte <= prog.arena.source().size() &&
      prog.arena.source()[endByte - 1] == '\n') {
    --endByte;
  }
  const auto [eLine, eCol] = prog.stream.lineColAt(endByte);
  (void)eCol;
  return {sLine, eLine};
}

}  // namespace

std::expected<ast::PatchSet, RefactorError> planAsmExtractSubroutine(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view subroutineName) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot extract subroutine."));
  }
  if (selection.isEmpty() || selection.end > source.size()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Select one or more instruction lines to extract."));
  }
  const std::string_view subName = trimSv(subroutineName);
  if (subName.empty() || isAsmReservedIdentifier(subName, dialect)) {
    return err(RefactorErrorCode::InvalidArguments,
               QStringLiteral("Invalid or reserved subroutine name '%1'.")
                   .arg(QString::fromUtf8(subName.data(), static_cast<qsizetype>(subName.size()))));
  }

  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  for (const AsmSymbolOccurrence& occ : prog.occurrences) {
    if (occ.name == subName) {
      return err(RefactorErrorCode::SemanticConflict,
                 QStringLiteral("Symbol '%1' already exists in file.")
                     .arg(QString::fromUtf8(subName.data(), static_cast<qsizetype>(subName.size()))));
    }
  }

  const auto [startLine, endLine] = selectedLineRange(prog, selection);
  const auto routIdx = prog.routineAtLine(startLine);
  if (!routIdx.has_value() || endLine > prog.routines[*routIdx].endLine ||
      startLine <= prog.routines[*routIdx].startLine) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Selection must lie inside a single routine body (excluding its entry label)."));
  }

  const AsmRoutine& rout = prog.routines[*routIdx];
  const AsmRoutineCfg cfg = buildRoutineCfg(prog, *routIdx);
  const AsmRangeLiveness liveness = analyzeRange(prog, cfg, startLine, endLine);

  if (liveness.hasOpaqueRegion) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Extract Subroutine: selection crosses an Opaque preprocessor or macro block."));
  }
  if (liveness.hasMultipleExits || !liveness.externalBranchTargets.empty() || liveness.hasReturn) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Extract Subroutine: selection has external branch exits or return statements."));
  }
  if (liveness.hasIndirectControlFlow) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Extract Subroutine: selection contains an indirect jump."));
  }

  const std::string_view eol = ast::detectLineEnding(source);
  const std::string cmt = commentPrefix(dialect);
  const AsmAbiProfile abi = abiProfileFor(dialect);

  // Build structured header comment with exact live-in, live-out, and clobbered sets.
  std::string subBlock;
  subBlock += std::string(eol);
  subBlock += cmt + " live-in: " + joinVec(formatRegisterSet(liveness.liveInRegs, dialect), ", ") + std::string(eol);
  subBlock += cmt + " live-out: " + joinVec(formatRegisterSet(liveness.liveOutRegs, dialect), ", ") + std::string(eol);
  subBlock += cmt + " clobbered: " + joinVec(formatRegisterSet(liveness.clobberedRegs, dialect), ", ") + std::string(eol);
  subBlock += std::string(subName) + ":" + std::string(eol);

  const std::uint64_t selStartByte = prog.stream.lines[startLine].start;
  const std::uint64_t selEndByte = prog.stream.lines[endLine].eolEnd;
  subBlock += std::string(source.substr(selStartByte, selEndByte - selStartByte));

  const bool isAtt = (dialect == AsmDialect::X86Gas &&
                      prog.stream.lines[startLine].syntaxMode == AsmSyntaxMode::GasAtt);
  const std::string retInstr =
      (dialect == AsmDialect::Arm32Gas) ? "    bx lr"
      : isAtt                           ? "    retq"
                                        : "    ret";
  subBlock += retInstr + std::string(eol);

  const std::string callInstr =
      (dialect == AsmDialect::AArch64Gas || dialect == AsmDialect::Arm32Gas)
          ? ("    bl " + std::string(subName) + std::string(eol))
          : ("    call " + std::string(subName) + std::string(eol));

  const std::uint64_t insertAfterByte = prog.stream.lines[rout.endLine].eolEnd;
  std::vector<ast::SpanEdit> edits;
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{selStartByte, selEndByte, startLine, 0}, callInstr});
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{insertAfterByte, insertAfterByte, rout.endLine, 0}, subBlock});

  ast::PatchSet patch;
  patch.title = QStringLiteral("Extract Subroutine '%1'")
                    .arg(QString::fromUtf8(subName.data(), static_cast<qsizetype>(subName.size())));
  patch.actionKind = ast::ActionKind::Extract;
  patch.requiresPreview = true;

  if (liveness.flagsLiveIn || liveness.flagsLiveOut) {
    patch.warnings.push_back(QStringLiteral("Condition flags are live across the extracted subroutine boundary."));
  }
  if (abi.redZoneBytes > 0) {
    if (!cfg.hasCall) {
      patch.warnings.push_back(
          QStringLiteral("Inserting 'call' turns leaf routine '%1' into non-leaf: System V AMD64 128-byte red zone "
                         "and 16-byte rsp alignment must be verified.")
              .arg(QString::fromStdString(rout.name)));
    }
    if (liveness.usesStackRelative) {
      patch.warnings.push_back(
          QStringLiteral("Extracted block uses rsp-relative addressing; pushing the 8-byte return address shifts "
                         "rsp offsets inside '%1' by +8.")
              .arg(QString::fromUtf8(subName.data(), static_cast<qsizetype>(subName.size()))));
    }
  } else if (dialect == AsmDialect::AArch64Gas) {
    patch.warnings.push_back(QStringLiteral("Inserting 'bl' clobbers x30 (lr); save/restore x29, x30 in caller."));
    if (liveness.touchesPlatformRegister) {
      patch.warnings.push_back(QStringLiteral("Selection references AAPCS64 platform-reserved register x18."));
    }
  } else if (dialect == AsmDialect::Arm32Gas) {
    patch.warnings.push_back(QStringLiteral("Inserting 'bl' clobbers lr (r14); save/restore lr in caller."));
    if (liveness.touchesPlatformRegister) {
      patch.warnings.push_back(QStringLiteral("Selection references AAPCS32 platform register r9."));
    }
  }
  if (liveness.hasUnknownOpcode) {
    patch.warnings.push_back(QStringLiteral("Selection contains unrecognized opcode(s); liveness is conservative."));
  }

  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmInlineSubroutine(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot inline subroutine."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const auto [selLine, selCol] = prog.stream.lineColAt(selection.start);
  (void)selCol;

  const AsmInstruction* callIns = nullptr;
  for (const AsmInstruction& ins : prog.instructions) {
    if (ins.lineIndex == selLine &&
        (ins.baseMnemonic == "call" || ins.baseMnemonic == "bl" || ins.baseMnemonic == "blx")) {
      callIns = &ins;
      break;
    }
  }
  if (!callIns || callIns->operands.empty() || callIns->operands[0].symbolName.empty()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Place cursor on a direct 'call' / 'bl' instruction to inline."));
  }

  const std::string calleeName = callIns->operands[0].symbolName;
  const auto callerIdx = prog.routineAtLine(selLine);
  std::optional<std::size_t> calleeIdx;
  for (std::size_t i = 0; i < prog.routines.size(); ++i) {
    if (prog.routines[i].name == calleeName) {
      calleeIdx = i;
      break;
    }
  }
  if (!calleeIdx.has_value()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Callee '%1' is not defined in this file.").arg(QString::fromStdString(calleeName)));
  }
  if (callerIdx.has_value() && *callerIdx == *calleeIdx) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Inline Subroutine: cannot inline recursive call to '%1'.")
                   .arg(QString::fromStdString(calleeName)));
  }

  const AsmRoutine& callee = prog.routines[*calleeIdx];
  if (callee.hasOpaqueRegion) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Inline Subroutine: callee contains an Opaque preprocessor/macro block."));
  }

  // Verify single trailing return and non-recursive body.
  std::size_t retCount = 0;
  std::uint32_t retLine = callee.endLine;
  bool calleeTouchesSp = false;
  bool calleeTouchesLr = false;
  for (std::size_t si = callee.stmtBegin; si < callee.stmtEnd; ++si) {
    const AsmStatement& st = prog.statements[si];
    if (st.kind != AsmStatementKind::Instruction) continue;
    const AsmInstruction& ins = prog.instructions[st.detailIndex];
    const InstrEffect eff = analyzeInstructionEffect(ins, dialect);
    if (eff.isCall && !ins.operands.empty() && ins.operands[0].symbolName == calleeName) {
      return err(RefactorErrorCode::SemanticConflict, QStringLiteral("Refused Inline Subroutine: callee is recursive."));
    }
    if (eff.isReturn) {
      ++retCount;
      retLine = ins.lineIndex;
    } else if (eff.touchesStackPointer) {
      calleeTouchesSp = true;
    }
    if (!eff.isReturn && eff.touchesLinkRegister) calleeTouchesLr = true;
  }
  if (retCount != 1) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Inline Subroutine: callee must have exactly one trailing return (found %1).")
                   .arg(retCount));
  }

  // Collect colliding local labels in caller/file.
  std::unordered_set<std::string> callerLocals;
  for (const AsmLabelDef& lbl : prog.labels) {
    if (callerIdx.has_value() && lbl.lineIndex >= prog.routines[*callerIdx].startLine &&
        lbl.lineIndex <= prog.routines[*callerIdx].endLine) {
      callerLocals.insert(lbl.name);
    }
    if (lbl.kind == AsmLabelKind::GasDotL) callerLocals.insert(lbl.name);
  }

  // Build inlined body `[callee.startLine + 1, retLine - 1]` with colliding local labels renamed.
  const std::uint32_t bodyStartLine = callee.startLine + 1;
  if (bodyStartLine >= retLine) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Callee body is empty."));
  }
  const std::uint64_t bodyStartByte = prog.stream.lines[bodyStartLine].start;
  const std::uint64_t bodyEndByte = prog.stream.lines[retLine].start;
  std::string body(source.substr(bodyStartByte, bodyEndByte - bodyStartByte));

  std::unordered_map<std::string, std::string> localRemap;
  for (const AsmLabelDef& lbl : prog.labels) {
    if (lbl.lineIndex < bodyStartLine || lbl.lineIndex >= retLine) continue;
    if ((lbl.kind == AsmLabelKind::NasmLocal || lbl.kind == AsmLabelKind::GasDotL) &&
        callerLocals.contains(lbl.name)) {
      std::string fresh = lbl.name + "_inlined";
      int suffix = 1;
      while (callerLocals.contains(fresh)) fresh = lbl.name + "_inlined_" + std::to_string(suffix++);
      localRemap[lbl.name] = fresh;
      callerLocals.insert(fresh);
    }
  }

  if (!localRemap.empty()) {
    std::vector<std::pair<std::uint64_t, std::pair<std::uint64_t, std::string>>> repls;
    for (const AsmSymbolOccurrence& occ : prog.occurrences) {
      if (occ.span.start < bodyStartByte || occ.span.end > bodyEndByte) continue;
      if (const auto it = localRemap.find(occ.name); it != localRemap.end()) {
        repls.push_back({occ.span.start - bodyStartByte, {occ.span.end - bodyStartByte, it->second}});
      }
    }
    std::sort(repls.begin(), repls.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [s, er] : repls) {
      body.replace(static_cast<std::size_t>(s), static_cast<std::size_t>(er.first - s), er.second);
    }
  }

  const AsmLineRecord& callLn = prog.stream.lines[selLine];
  ast::PatchSet patch;
  patch.title = QStringLiteral("Inline Subroutine '%1'").arg(QString::fromStdString(calleeName));
  patch.actionKind = ast::ActionKind::Inline;
  patch.requiresPreview = true;
  if (calleeTouchesSp) {
    patch.warnings.push_back(QStringLiteral("Inlined callee accesses or modifies stack pointer (rsp/sp)."));
  }
  if (calleeTouchesLr) {
    patch.warnings.push_back(QStringLiteral("Inlined callee references link register (lr/x30)."));
  }
  patch.fileEdits.push_back(makeModifyFileEdit(
      docId, rev, {ast::SpanEdit{ast::SyntaxSpan{callLn.start, callLn.eolEnd, selLine, 0}, body}}));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmInvertBranch(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot invert branch."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const auto [selLine, selCol] = prog.stream.lineColAt(selection.start);
  (void)selCol;

  const AsmInstruction* brIns = nullptr;
  for (const AsmInstruction& ins : prog.instructions) {
    if (ins.lineIndex == selLine) {
      brIns = &ins;
      break;
    }
  }
  if (!brIns) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Place cursor on a conditional branch instruction."));
  }
  const auto inverted = invertBranchMnemonic(brIns->mnemonic, dialect);
  if (!inverted.has_value()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Instruction '%1' is not an invertible conditional branch.")
                   .arg(QString::fromStdString(brIns->mnemonic)));
  }

  std::vector<ast::SpanEdit> edits;
  edits.push_back(ast::SpanEdit{brIns->mnemonicSpan, *inverted});

  // Detect classic if-else block pattern:
  //   jcc <elseLbl>
  //   <thenBody...>
  //   jmp/b <endLbl>
  // <elseLbl>:
  //   <elseBody...>
  // <endLbl>:
  const InstrEffect brEff = analyzeInstructionEffect(*brIns, dialect);
  const auto routIdx = prog.routineAtLine(selLine);
  if (routIdx.has_value() && !brEff.directBranchTarget.empty()) {
    const AsmRoutine& rout = prog.routines[*routIdx];
    std::optional<std::uint32_t> elseLblLine;
    for (const AsmLabelDef& lbl : prog.labels) {
      if (lbl.lineIndex > selLine && lbl.lineIndex <= rout.endLine &&
          lbl.name == brEff.directBranchTarget) {
        elseLblLine = lbl.lineIndex;
        break;
      }
    }
    if (elseLblLine.has_value() && *elseLblLine > selLine + 1) {
      // Find unconditional branch right before `elseLblLine`.
      const AsmInstruction* jmpEnd = nullptr;
      for (const AsmInstruction& ins : prog.instructions) {
        if (ins.lineIndex == *elseLblLine - 1) {
          const InstrEffect je = analyzeInstructionEffect(ins, dialect);
          if (je.isUncondBranch && !je.directBranchTarget.empty()) jmpEnd = &ins;
        }
      }
      if (jmpEnd != nullptr) {
        const std::string endLblName = analyzeInstructionEffect(*jmpEnd, dialect).directBranchTarget;
        std::optional<std::uint32_t> endLblLine;
        for (const AsmLabelDef& lbl : prog.labels) {
          if (lbl.lineIndex > *elseLblLine && lbl.lineIndex <= rout.endLine && lbl.name == endLblName) {
            endLblLine = lbl.lineIndex;
            break;
          }
        }
        if (endLblLine.has_value() && *endLblLine > *elseLblLine + 1 &&
            !prog.hasOpaqueInLines(selLine, *endLblLine)) {
          const std::uint64_t thenStart = prog.stream.lines[selLine + 1].start;
          const std::uint64_t thenEnd = prog.stream.lines[jmpEnd->lineIndex].start;
          const std::uint64_t elseStart = prog.stream.lines[*elseLblLine + 1].start;
          const std::uint64_t elseEnd = prog.stream.lines[*endLblLine].start;
          const std::string thenText(source.substr(thenStart, thenEnd - thenStart));
          const std::string elseText(source.substr(elseStart, elseEnd - elseStart));
          edits.push_back(ast::SpanEdit{ast::SyntaxSpan{thenStart, thenEnd, selLine + 1, 0}, elseText});
          edits.push_back(ast::SpanEdit{ast::SyntaxSpan{elseStart, elseEnd, *elseLblLine + 1, 0}, thenText});
        }
      }
    }
  }

  ast::PatchSet patch;
  patch.title = QStringLiteral("Invert Branch '%1' -> '%2'")
                    .arg(QString::fromStdString(brIns->mnemonic), QString::fromStdString(*inverted));
  patch.actionKind = ast::ActionKind::Convert;
  patch.requiresPreview = false;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmRenameRegister(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view targetRegName) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot rename register."));
  }
  const auto dstInfo = lookupRegister(trimSv(targetRegName), dialect);
  if (!dstInfo.has_value()) {
    return err(RefactorErrorCode::InvalidArguments,
               QStringLiteral("'%1' is not a valid register for this dialect.")
                   .arg(QString::fromUtf8(targetRegName.data(), static_cast<qsizetype>(targetRegName.size()))));
  }
  if (dstInfo->isSpecial) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Register Rename: cannot rename into special register '%1'.")
                   .arg(QString::fromStdString(dstInfo->canonicalName)));
  }

  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const auto [selLine, selCol] = prog.stream.lineColAt(selection.start);
  (void)selCol;
  const auto routIdx = prog.routineAtLine(selLine);
  if (!routIdx.has_value()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Place cursor on a register inside a routine."));
  }

  // Locate source register at selection.
  std::optional<RegInfo> srcInfo;
  for (const AsmToken& tok : prog.stream.tokens) {
    if (tok.kind != AsmTokenKind::Identifier) continue;
    const bool hit = selection.isEmpty()
                         ? (selection.start >= tok.span.start && selection.start <= tok.span.end)
                         : (selection.start >= tok.span.start && selection.end <= tok.span.end);
    if (hit) {
      srcInfo = lookupRegister(tok.text(source), dialect);
      if (srcInfo.has_value()) break;
    }
  }
  if (!srcInfo.has_value()) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("No valid register under cursor."));
  }
  if (srcInfo->isSpecial) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Register Rename: special register '%1' cannot be renamed.")
                   .arg(QString::fromStdString(srcInfo->canonicalName)));
  }
  if (srcInfo->canonId == dstInfo->canonId) {
    return err(RefactorErrorCode::InvalidArguments, QStringLiteral("Target register matches source register."));
  }

  const AsmRoutine& rout = prog.routines[*routIdx];
  const AsmRoutineCfg cfg = buildRoutineCfg(prog, *routIdx);
  if (cfg.hasOpaqueRegion) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Register Rename: routine contains an Opaque preprocessor/macro block."));
  }
  if (cfg.fixedRegTouches.test(srcInfo->canonId) || cfg.fixedRegTouches.test(dstInfo->canonId)) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Register Rename: '%1' or '%2' is constrained by a fixed-register "
                              "instruction (syscall/cpuid/div/mul/rep/call/ret).")
                   .arg(QString::fromStdString(srcInfo->canonicalName),
                        QString::fromStdString(dstInfo->canonicalName)));
  }

  // Verify target register is NEVER live or clobbered across any point where source register is live/touched!
  const std::vector<AsmStmtLiveness> perStmt = computePerStmtLiveness(prog, cfg);
  for (const AsmStmtLiveness& sl : perStmt) {
    const bool srcActive =
        sl.liveBefore.test(srcInfo->canonId) || sl.liveAfter.test(srcInfo->canonId) ||
        sl.effect.readRegs.test(srcInfo->canonId) || sl.effect.writeRegs.test(srcInfo->canonId);
    const bool dstActive =
        sl.liveBefore.test(dstInfo->canonId) || sl.liveAfter.test(dstInfo->canonId) ||
        sl.effect.readRegs.test(dstInfo->canonId) || sl.effect.writeRegs.test(dstInfo->canonId);
    if (srcActive && dstActive) {
      return err(RefactorErrorCode::SemanticConflict,
                 QStringLiteral("Refused Register Rename: target register '%1' is live or written in overlapping range.")
                     .arg(QString::fromStdString(dstInfo->canonicalName)));
    }
  }

  // Collect every register token in the routine aliasing `srcInfo->canonId` and remap preserving sub-width!
  std::vector<ast::SpanEdit> edits;
  for (const AsmToken& tok : prog.stream.tokens) {
    if (tok.kind != AsmTokenKind::Identifier) continue;
    if (tok.span.line < rout.startLine || tok.span.line > rout.endLine) continue;
    const auto r = lookupRegister(tok.text(source), dialect);
    if (!r.has_value() || r->canonId != srcInfo->canonId) continue;
    const auto mapped = registerNameForWidth(dstInfo->canonId, r->width, dialect);
    if (!mapped.has_value()) {
      return err(RefactorErrorCode::SemanticConflict,
                 QStringLiteral("Refused Register Rename: sub-register '%1' has no equivalent width on '%2'.")
                     .arg(QString::fromUtf8(tok.text(source).data(), static_cast<qsizetype>(tok.text(source).size())),
                          QString::fromStdString(dstInfo->canonicalName)));
    }
    edits.push_back(ast::SpanEdit{tok.span, *mapped});
  }
  if (edits.empty()) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("No occurrences of register found in routine."));
  }

  ast::PatchSet patch;
  patch.title = QStringLiteral("Rename Register '%1' -> '%2'")
                    .arg(QString::fromStdString(srcInfo->canonicalName),
                         QString::fromStdString(dstInfo->canonicalName));
  patch.actionKind = ast::ActionKind::Rename;
  patch.requiresPreview = true;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
  return patch;
}

}  // namespace gridlock::core::refactor::asm_engine
