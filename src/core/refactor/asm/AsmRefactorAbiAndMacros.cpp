/**
 * @file AsmRefactorAbiAndMacros.cpp
 * @brief Assembly ABI callee-saved prologue/epilogue generation (SysV AMD64, AAPCS64,
 *        AAPCS32), stack-frame slot aliasing, and Extract/Inline Macro planners.
 */

#include "AsmRefactorEngine.hpp"

#include <algorithm>
#include <unordered_map>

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

std::expected<ast::PatchSet, RefactorError> planAsmGeneratePrologueEpilogue(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot generate prologue/epilogue."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const auto [selLine, selCol] = prog.stream.lineColAt(selection.start);
  (void)selCol;
  const auto routIdx = prog.routineAtLine(selLine);
  if (!routIdx.has_value()) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Place cursor inside a routine to generate callee-saved prologue/epilogue."));
  }

  const AsmRoutine& rout = prog.routines[*routIdx];
  const AsmRoutineCfg cfg = buildRoutineCfg(prog, *routIdx);
  const AsmAbiProfile abi = abiProfileFor(dialect);

  RegBitSet toSave = cfg.clobberedRegs & abi.calleeSaved;
  if (abi.stackPointer != kInvalidReg) toSave.clear(abi.stackPointer);
  if (abi.linkRegister != kInvalidReg) toSave.clear(abi.linkRegister);
  if (dialect == AsmDialect::AArch64Gas) toSave.clear(29);

  const std::vector<std::string> saveRegs = formatRegisterSet(toSave, dialect);
  if (saveRegs.empty() && !cfg.hasCall) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("Routine '%1' does not clobber any callee-saved registers.")
                   .arg(QString::fromStdString(rout.name)));
  }

  std::vector<const AsmInstruction*> retInsns;
  for (std::size_t si = rout.stmtBegin; si < rout.stmtEnd; ++si) {
    const AsmStatement& st = prog.statements[si];
    if (st.kind != AsmStatementKind::Instruction) continue;
    const AsmInstruction& ins = prog.instructions[st.detailIndex];
    if (analyzeInstructionEffect(ins, dialect).isReturn) retInsns.push_back(&ins);
  }
  if (retInsns.empty()) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Routine '%1' has no explicit return instruction for epilogue placement.")
                   .arg(QString::fromStdString(rout.name)));
  }

  const std::string_view eol = ast::detectLineEnding(source);
  const bool isAtt = (dialect == AsmDialect::X86Gas &&
                      prog.stream.lines[rout.startLine].syntaxMode == AsmSyntaxMode::GasAtt);

  std::string prologue;
  std::string epilogue;
  bool replaceRetWithPopPc = false;
  ast::PatchSet patch;

  if (dialect == AsmDialect::X86NasmMasm || dialect == AsmDialect::X86Gas) {
    const bool needsAlignPad = cfg.hasCall && ((saveRegs.size() % 2u) == 0u);
    for (const std::string& reg : saveRegs) {
      prologue += isAtt ? ("    pushq %" + reg) : ("    push " + reg);
      prologue += std::string(eol);
    }
    if (needsAlignPad) {
      prologue += isAtt ? "    subq $8, %rsp" : "    sub rsp, 8";
      prologue += std::string(eol);
      epilogue += isAtt ? "    addq $8, %rsp" : "    add rsp, 8";
      epilogue += std::string(eol);
      patch.warnings.push_back(
          QStringLiteral("Added 8-byte rsp alignment padding for System V AMD64 16-byte call alignment."));
    }
    for (auto it = saveRegs.rbegin(); it != saveRegs.rend(); ++it) {
      epilogue += isAtt ? ("    popq %" + *it) : ("    pop " + *it);
      epilogue += std::string(eol);
    }
  } else if (dialect == AsmDialect::AArch64Gas) {
    std::vector<std::pair<std::string, std::string>> pairs;
    if (cfg.hasCall) pairs.push_back({"x29", "x30"});
    for (std::size_t i = 0; i < saveRegs.size(); i += 2) {
      if (i + 1 < saveRegs.size()) pairs.push_back({saveRegs[i], saveRegs[i + 1]});
      else pairs.push_back({saveRegs[i], "xzr"});
    }
    const std::size_t totalBytes = pairs.size() * 16u;
    if (!pairs.empty()) {
      prologue += "    stp " + pairs[0].first + ", " + pairs[0].second + ", [sp, #-" +
                  std::to_string(totalBytes) + "]!" + std::string(eol);
      for (std::size_t i = 1; i < pairs.size(); ++i) {
        prologue += "    stp " + pairs[i].first + ", " + pairs[i].second + ", [sp, #" +
                    std::to_string(i * 16u) + "]" + std::string(eol);
      }
      if (cfg.hasCall) prologue += "    mov x29, sp" + std::string(eol);
      for (std::size_t i = pairs.size(); i > 1; --i) {
        const std::size_t k = i - 1;
        epilogue += "    ldp " + pairs[k].first + ", " + pairs[k].second + ", [sp, #" +
                    std::to_string(k * 16u) + "]" + std::string(eol);
      }
      epilogue += "    ldp " + pairs[0].first + ", " + pairs[0].second + ", [sp], #" +
                  std::to_string(totalBytes) + std::string(eol);
    }
    if ((cfg.clobberedRegs & abi.platformReserved).any()) {
      patch.warnings.push_back(QStringLiteral("Routine modifies AAPCS64 platform register x18 (not saved automatically)."));
    }
  } else if (dialect == AsmDialect::Arm32Gas) {
    std::vector<std::string> pushList = saveRegs;
    if (cfg.hasCall) pushList.push_back("lr");
    if ((pushList.size() % 2u) != 0u) {
      patch.warnings.push_back(
          QStringLiteral("AAPCS32 stack requires 8-byte alignment across public calls (odd register count pushed)."));
    }
    prologue = "    push {" + joinVec(pushList, ", ") + "}" + std::string(eol);
    if (cfg.hasCall) {
      std::vector<std::string> popList = saveRegs;
      popList.push_back("pc");
      epilogue = "    pop {" + joinVec(popList, ", ") + "}" + std::string(eol);
      replaceRetWithPopPc = true;
    } else {
      epilogue = "    pop {" + joinVec(saveRegs, ", ") + "}" + std::string(eol);
    }
    if ((cfg.clobberedRegs & abi.platformReserved).any()) {
      patch.warnings.push_back(QStringLiteral("Routine modifies AAPCS32 platform register r9 (not saved automatically)."));
    }
  }

  std::vector<ast::SpanEdit> edits;
  const std::uint64_t proPos = prog.stream.lines[rout.startLine].eolEnd;
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{proPos, proPos, rout.startLine, 0}, prologue});
  for (const AsmInstruction* retIns : retInsns) {
    const AsmLineRecord& rl = prog.stream.lines[retIns->lineIndex];
    if (replaceRetWithPopPc) {
      edits.push_back(ast::SpanEdit{ast::SyntaxSpan{rl.start, rl.eolEnd, retIns->lineIndex, 0}, epilogue});
    } else {
      edits.push_back(ast::SpanEdit{ast::SyntaxSpan{rl.start, rl.start, retIns->lineIndex, 0}, epilogue});
    }
  }

  patch.title = QStringLiteral("Generate %1 Prologue/Epilogue for '%2'")
                    .arg(QString::fromStdString(abi.name), QString::fromStdString(rout.name));
  patch.actionKind = ast::ActionKind::Generate;
  patch.requiresPreview = true;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmExtractStackSlotAlias(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view aliasName) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot extract stack slot alias."));
  }
  const std::string_view nameSv = trimSv(aliasName);
  if (nameSv.empty() || isAsmReservedIdentifier(nameSv, dialect)) {
    return err(RefactorErrorCode::InvalidArguments, QStringLiteral("Invalid or reserved stack-slot alias name."));
  }

  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const auto [selLine, selCol] = prog.stream.lineColAt(selection.start);
  (void)selCol;
  const auto routIdx = prog.routineAtLine(selLine);
  if (!routIdx.has_value()) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Place cursor on a stack-frame memory operand."));
  }

  const AsmOperand* targetMem = nullptr;
  for (const AsmInstruction& ins : prog.instructions) {
    if (ins.lineIndex != selLine) continue;
    for (const AsmOperand& op : ins.operands) {
      const std::string baseLow = asciiLower(op.memBaseReg);
      if (op.kind == AsmOperandKind::Memory && !op.memDisp.empty() &&
          (baseLow == "rbp" || baseLow == "rsp" || baseLow == "sp" || baseLow == "fp" || baseLow == "x29")) {
        targetMem = &op;
        break;
      }
    }
  }
  if (!targetMem) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("No stack-frame operand ([rbp - N], -N(%rbp), or [sp, #N]) found on line."));
  }

  const std::string baseLow = asciiLower(targetMem->memBaseReg);
  const std::string rawDisp = targetMem->memDisp;
  const bool negDisp = !rawDisp.empty() && rawDisp[0] == '-';
  const std::string absDisp = negDisp ? rawDisp.substr(1) : rawDisp;
  const AsmRoutine& rout = prog.routines[*routIdx];
  const bool isNasm = (dialect == AsmDialect::X86NasmMasm);
  const std::string_view eol = ast::detectLineEnding(source);

  std::vector<ast::SpanEdit> edits;
  const std::uint64_t defPos = prog.stream.lines[rout.startLine].start;
  const std::string defLine =
      isNasm ? (std::string(nameSv) + " equ " + absDisp + std::string(eol))
             : (".equ " + std::string(nameSv) + ", " + absDisp + std::string(eol));
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{defPos, defPos, rout.startLine, 0}, defLine});

  for (std::size_t si = rout.stmtBegin; si < rout.stmtEnd; ++si) {
    const AsmStatement& st = prog.statements[si];
    if (st.kind != AsmStatementKind::Instruction) continue;
    const AsmInstruction& ins = prog.instructions[st.detailIndex];
    for (const AsmOperand& op : ins.operands) {
      if (op.kind == AsmOperandKind::Memory && asciiLower(op.memBaseReg) == baseLow && op.memDisp == rawDisp) {
        std::string repl = op.rawText;
        const std::size_t dPos = repl.find(absDisp);
        if (dPos != std::string::npos) {
          repl.replace(dPos, absDisp.size(), std::string(nameSv));
          edits.push_back(ast::SpanEdit{op.span, repl});
        }
      }
    }
  }

  ast::PatchSet patch;
  patch.title = QStringLiteral("Extract Stack-Frame Slot Alias '%1'")
                    .arg(QString::fromUtf8(nameSv.data(), static_cast<qsizetype>(nameSv.size())));
  patch.actionKind = ast::ActionKind::Extract;
  patch.requiresPreview = false;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmExtractMacro(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    std::string_view macroName) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot extract macro."));
  }
  if (selection.isEmpty() || selection.end > source.size()) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Select instruction lines to extract into a macro."));
  }
  const std::string_view nameSv = trimSv(macroName);
  if (nameSv.empty() || isAsmReservedIdentifier(nameSv, dialect)) {
    return err(RefactorErrorCode::InvalidArguments, QStringLiteral("Invalid or reserved macro name."));
  }

  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const auto [startLine, endLine] = selectedLineRange(prog, selection);
  if (prog.hasOpaqueInLines(startLine, endLine)) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Extract Macro: selection crosses an Opaque region."));
  }

  const std::uint64_t selStartByte = prog.stream.lines[startLine].start;
  const std::uint64_t selEndByte = prog.stream.lines[endLine].eolEnd;
  std::string body(source.substr(selStartByte, selEndByte - selStartByte));
  const bool isNasm = (dialect == AsmDialect::X86NasmMasm);
  const std::string_view eol = ast::detectLineEnding(source);

  std::unordered_map<std::string, std::string> localRemap;
  for (const AsmLabelDef& lbl : prog.labels) {
    if (lbl.lineIndex < startLine || lbl.lineIndex > endLine) continue;
    if (isNasm && lbl.kind == AsmLabelKind::NasmLocal) {
      localRemap[lbl.name] = "%%" + lbl.name.substr(1);
    } else if (!isNasm && lbl.kind == AsmLabelKind::GasDotL) {
      localRemap[lbl.name] = lbl.name + "_\\@";
    }
  }
  if (!localRemap.empty()) {
    std::vector<std::pair<std::uint64_t, std::pair<std::uint64_t, std::string>>> repls;
    for (const AsmSymbolOccurrence& occ : prog.occurrences) {
      if (occ.span.start < selStartByte || occ.span.end > selEndByte) continue;
      if (const auto it = localRemap.find(occ.name); it != localRemap.end()) {
        repls.push_back({occ.span.start - selStartByte, {occ.span.end - selStartByte, it->second}});
      }
    }
    std::sort(repls.begin(), repls.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [s, er] : repls) {
      body.replace(static_cast<std::size_t>(s), static_cast<std::size_t>(er.first - s), er.second);
    }
  }

  std::string macroDef;
  if (isNasm) {
    macroDef = "%macro " + std::string(nameSv) + " 0" + std::string(eol) + body + "%endmacro" +
               std::string(eol) + std::string(eol);
  } else {
    macroDef = ".macro " + std::string(nameSv) + std::string(eol) + body + ".endm" +
               std::string(eol) + std::string(eol);
  }
  const std::string invokeLine = "    " + std::string(nameSv) + std::string(eol);

  std::vector<ast::SpanEdit> edits;
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{0, 0, 0, 0}, macroDef});
  edits.push_back(ast::SpanEdit{ast::SyntaxSpan{selStartByte, selEndByte, startLine, 0}, invokeLine});

  ast::PatchSet patch;
  patch.title = QStringLiteral("Extract Macro '%1'")
                    .arg(QString::fromUtf8(nameSv.data(), static_cast<qsizetype>(nameSv.size())));
  patch.actionKind = ast::ActionKind::Extract;
  patch.requiresPreview = true;
  patch.fileEdits.push_back(makeModifyFileEdit(docId, rev, std::move(edits)));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmInlineMacro(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection) {
  if (dialect == AsmDialect::Unknown) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot inline macro."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  const auto [selLine, selCol] = prog.stream.lineColAt(selection.start);
  (void)selCol;

  const AsmInstruction* invIns = nullptr;
  for (const AsmInstruction& ins : prog.instructions) {
    if (ins.lineIndex == selLine) {
      invIns = &ins;
      break;
    }
  }
  if (!invIns) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Place cursor on a macro invocation line."));
  }

  const AsmMacroDef* def = nullptr;
  for (const AsmMacroDef& m : prog.macros) {
    if (m.name == invIns->mnemonic) {
      def = &m;
      break;
    }
  }
  if (!def) {
    return err(RefactorErrorCode::InvalidSelection,
               QStringLiteral("No file-local macro definition found for '%1'.")
                   .arg(QString::fromStdString(invIns->mnemonic)));
  }
  if (!def->isClosed || def->hasControlFlow || def->hasDynamicPaste) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Refused Inline Macro: '%1' is unclosed or uses conditional/dynamic macro control flow.")
                   .arg(QString::fromStdString(def->name)));
  }

  if (def->startLine + 1 >= def->endLine) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Macro body is empty."));
  }
  const std::uint64_t bStart = prog.stream.lines[def->startLine + 1].start;
  const std::uint64_t bEnd = prog.stream.lines[def->endLine].start;
  std::string expanded(source.substr(bStart, bEnd - bStart));

  auto replaceAll = [](std::string& s, std::string_view from, std::string_view to) {
    if (from.empty()) return;
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
      s.replace(pos, from.size(), to);
      pos += to.size();
    }
  };

  if (def->isNasm) {
    for (std::size_t i = 0; i < invIns->operands.size(); ++i) {
      replaceAll(expanded, "%" + std::to_string(i + 1), invIns->operands[i].rawText);
    }
  } else {
    for (std::size_t i = 0; i < def->paramNames.size() && i < invIns->operands.size(); ++i) {
      replaceAll(expanded, "\\" + def->paramNames[i], invIns->operands[i].rawText);
    }
  }

  const AsmLineRecord& invLn = prog.stream.lines[selLine];
  ast::PatchSet patch;
  patch.title = QStringLiteral("Inline Macro '%1'").arg(QString::fromStdString(def->name));
  patch.actionKind = ast::ActionKind::Inline;
  patch.requiresPreview = true;
  patch.fileEdits.push_back(makeModifyFileEdit(
      docId, rev, {ast::SpanEdit{ast::SyntaxSpan{invLn.start, invLn.eolEnd, selLine, 0}, expanded}}));
  return patch;
}

}  // namespace gridlock::core::refactor::asm_engine
