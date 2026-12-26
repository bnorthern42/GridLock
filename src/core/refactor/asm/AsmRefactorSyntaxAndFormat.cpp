/**
 * @file AsmRefactorSyntaxAndFormat.cpp
 * @brief GAS x86-64 bidirectional AT&T <-> `.intel_syntax noprefix` converter and
 *        dialect-safe Assembly column formatter preserving `.S` `#` directives at col 0.
 */

#include "AsmDialectProfile.hpp"
#include "AsmRefactorEngine.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string>
#include <vector>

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

[[nodiscard]] std::expected<ast::PatchSet, RefactorError> err(RefactorErrorCode code, QString msg) {
  return std::unexpected(RefactorError{code, std::move(msg)});
}

[[nodiscard]] std::string ptrSizeForAttSuffix(char suffix) {
  switch (suffix) {
    case 'b': return "byte ptr ";
    case 'w': return "word ptr ";
    case 'l': return "dword ptr ";
    case 'q': return "qword ptr ";
    default: return {};
  }
}

[[nodiscard]] char attSuffixForIntelHint(std::string_view hint) noexcept {
  const std::string low = asciiLower(hint);
  if (low.find("qword") != std::string::npos) return 'q';
  if (low.find("dword") != std::string::npos) return 'l';
  if (low.find("word") != std::string::npos) return 'w';
  if (low.find("byte") != std::string::npos) return 'b';
  return '\0';
}

[[nodiscard]] char attSuffixForRegWidth(RegWidth w) noexcept {
  switch (w) {
    case RegWidth::Bits64: return 'q';
    case RegWidth::Bits32: return 'l';
    case RegWidth::Bits16: return 'w';
    case RegWidth::Bits8Low:
    case RegWidth::Bits8High: return 'b';
    default: return '\0';
  }
}

[[nodiscard]] bool mnemonicTakesAttSizeSuffix(std::string_view low) noexcept {
  static constexpr std::array<std::string_view, 27> kOps = {
      "adc", "add", "and", "cmp", "dec", "div", "idiv", "imul", "inc",
      "lea", "mov", "mul", "neg", "not", "or",  "pop",  "push", "sal",
      "sar", "sbb", "shl", "shr", "sub", "test", "xadd", "xchg", "xor",
  };
  return std::binary_search(kOps.begin(), kOps.end(), low);
}

[[nodiscard]] std::string convertAttMemToIntel(const AsmOperand& op,
                                               char attSuffix,
                                               bool suppressSizeHint) {
  std::string inside;
  auto appendTerm = [&](const std::string& term) {
    if (term.empty()) return;
    if (inside.empty()) {
      inside = term;
    } else if (term[0] == '-') {
      inside += " - " + term.substr(1);
    } else {
      inside += " + " + term;
    }
  };
  if (!op.memBaseReg.empty()) appendTerm(op.memBaseReg);
  if (!op.memIndexReg.empty()) {
    std::string idx = op.memIndexReg;
    if (op.memScale > 1) idx += "*" + std::to_string(op.memScale);
    appendTerm(idx);
  }
  if (!op.memDisp.empty()) appendTerm(op.memDisp);
  const std::string prefix = suppressSizeHint ? std::string() : ptrSizeForAttSuffix(attSuffix);
  return prefix + "[" + inside + "]";
}

[[nodiscard]] std::string convertIntelMemToAtt(const AsmOperand& op) {
  std::string out;
  if (!op.memDisp.empty()) out += op.memDisp;
  else if (!op.symbolName.empty()) out += op.symbolName;

  if (!op.memBaseReg.empty() || !op.memIndexReg.empty()) {
    out += "(";
    if (!op.memBaseReg.empty()) out += "%" + op.memBaseReg;
    if (!op.memIndexReg.empty()) {
      out += ",%" + op.memIndexReg;
      if (op.memScale > 1) out += "," + std::to_string(op.memScale);
    }
    out += ")";
  }
  return out;
}

[[nodiscard]] std::optional<std::string> convertInstructionAttToIntel(
    const AsmInstruction& ins, const IAsmDialectProfile& profile, std::string& warningOut) {
  const std::string low = asciiLower(ins.mnemonic);
  if (low == "retq") return std::string("ret");
  if (low == "cltq") return std::string("cdqe");
  if (low == "cqto") return std::string("cqo");
  if (low == "cltd") return std::string("cdq");

  const InstrEffect eff = profile.analyzeInstructionEffect(ins);
  if (eff.isUnknownOpcode) {
    warningOut = "Skipped unrecognized AT&T opcode '" + ins.mnemonic + "' on line " +
                 std::to_string(ins.lineIndex + 1) + ".";
    return std::nullopt;
  }

  std::string intelMn = ins.baseMnemonic.empty() ? low : ins.baseMnemonic;
  if (low == "callq") intelMn = "call";
  else if (low == "movabsq") intelMn = "mov";
  else if (low == "movzbq" || low == "movzbl" || low == "movzwq" || low == "movzwl") intelMn = "movzx";
  else if (low == "movslq") intelMn = "movsxd";
  else if (low == "movsbq" || low == "movsbl" || low == "movswq" || low == "movswl") intelMn = "movsx";

  if (ins.operands.empty()) return intelMn;

  const bool suppressPtrHint = (intelMn == "lea" || intelMn == "call" || intelMn == "jmp");
  std::vector<std::string> convOps;
  convOps.reserve(ins.operands.size());
  for (const AsmOperand& op : ins.operands) {
    if (op.kind == AsmOperandKind::Register) {
      convOps.push_back(op.regName);
    } else if (op.kind == AsmOperandKind::Immediate) {
      std::string s = op.rawText;
      if (!s.empty() && s[0] == '$') s.erase(s.begin());
      convOps.push_back(s);
    } else if (op.kind == AsmOperandKind::Memory) {
      convOps.push_back(convertAttMemToIntel(op, ins.attSuffix, suppressPtrHint));
    } else {
      convOps.push_back(op.rawText);
    }
  }

  // Reverse operand order for Intel syntax (`dst, src`; also reverses `cmp` operands cleanly!).
  std::reverse(convOps.begin(), convOps.end());
  std::string out = intelMn + " ";
  for (std::size_t i = 0; i < convOps.size(); ++i) {
    if (i > 0) out += ", ";
    out += convOps[i];
  }
  return out;
}

[[nodiscard]] std::optional<std::string> convertInstructionIntelToAtt(
    const AsmInstruction& ins, const IAsmDialectProfile& profile, std::string& warningOut) {
  const std::string low = asciiLower(ins.mnemonic);
  if (low == "ret") return std::string("retq");
  if (low == "cdqe") return std::string("cltq");
  if (low == "cqo") return std::string("cqto");
  if (low == "cdq") return std::string("cltd");

  const InstrEffect eff = profile.analyzeInstructionEffect(ins);
  if (eff.isUnknownOpcode) {
    warningOut = "Skipped unrecognized Intel opcode '" + ins.mnemonic + "' on line " +
                 std::to_string(ins.lineIndex + 1) + ".";
    return std::nullopt;
  }

  // Infer AT&T size suffix from memory size hint or register width.
  char suffix = '\0';
  for (const AsmOperand& op : ins.operands) {
    if (op.kind == AsmOperandKind::Memory && !op.memSizeHint.empty()) {
      suffix = attSuffixForIntelHint(op.memSizeHint);
      if (suffix != '\0') break;
    }
  }
  if (suffix == '\0') {
    for (const AsmOperand& op : ins.operands) {
      if (op.kind == AsmOperandKind::Register) {
        if (const auto r = profile.lookupRegister(op.regName)) {
          suffix = attSuffixForRegWidth(r->width);
          if (suffix != '\0') break;
        }
      }
    }
  }

  std::string attMn = low;
  if (low == "call") attMn = "callq";
  else if (low == "movsxd") attMn = "movslq";
  else if (suffix != '\0' && mnemonicTakesAttSizeSuffix(low)) attMn.push_back(suffix);

  if (ins.operands.empty()) return attMn;

  std::vector<std::string> convOps;
  convOps.reserve(ins.operands.size());
  for (const AsmOperand& op : ins.operands) {
    if (op.kind == AsmOperandKind::Register) {
      convOps.push_back("%" + op.regName);
    } else if (op.kind == AsmOperandKind::Immediate) {
      convOps.push_back("$" + op.rawText);
    } else if (op.kind == AsmOperandKind::Memory) {
      convOps.push_back(convertIntelMemToAtt(op));
    } else {
      convOps.push_back(op.rawText);
    }
  }

  std::reverse(convOps.begin(), convOps.end());
  std::string out = attMn + " ";
  for (std::size_t i = 0; i < convOps.size(); ++i) {
    if (i > 0) out += ", ";
    out += convOps[i];
  }
  return out;
}

}  // namespace

std::expected<ast::PatchSet, RefactorError> planAsmConvertAttIntel(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed,
    ast::SyntaxSpan selection,
    bool toIntel) {
  const IAsmDialectProfile* profile = IAsmDialectProfile::forDialect(dialect);
  if (!profile || !profile->supportsAttIntelConversion()) {
    return err(RefactorErrorCode::Unsupported,
               QStringLiteral("AT&T <-> Intel syntax conversion applies only to GAS x86-64 files."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  if (prog.stream.lines.empty()) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Document is empty."));
  }

  std::uint32_t startLine = 0;
  std::uint32_t endLine = prog.stream.lines.back().lineIndex;
  bool scopedRoutine = false;
  if (!selection.isEmpty()) {
    const auto [sL, sC] = prog.stream.lineColAt(selection.start);
    (void)sC;
    if (const auto rIdx = prog.routineAtLine(sL)) {
      startLine = prog.routines[*rIdx].startLine;
      endLine = prog.routines[*rIdx].endLine;
      scopedRoutine = true;
    }
  }

  const std::string_view eol = ast::detectLineEnding(source);
  ast::PatchSet patch;
  patch.title = toIntel ? QStringLiteral("Convert GAS x86-64 AT&T -> Intel noprefix")
                        : QStringLiteral("Convert GAS x86-64 Intel noprefix -> AT&T");
  patch.actionKind = ast::ActionKind::Convert;
  patch.requiresPreview = true;

  std::vector<ast::SpanEdit> edits;
  bool sawSyntaxDirective = false;
  for (const AsmDirective& d : prog.directives) {
    if (d.kind != AsmDirectiveKind::Syntax) continue;
    if (d.lineIndex < startLine || d.lineIndex > endLine) continue;
    const std::string low = asciiLower(d.keyword);
    if (low == ".intel_syntax" || low == ".att_syntax") {
      sawSyntaxDirective = true;
      const AsmLineRecord& lr = prog.stream.lines[d.lineIndex];
      const std::string repl = toIntel ? (".intel_syntax noprefix" + std::string(eol))
                                       : (".att_syntax prefix" + std::string(eol));
      edits.push_back(ast::SpanEdit{ast::SyntaxSpan{lr.start, lr.eolEnd, d.lineIndex, 0}, repl});
    }
  }
  if (!sawSyntaxDirective) {
    const std::uint64_t insPos = prog.stream.lines[startLine].start;
    const std::string hdr = toIntel ? (".intel_syntax noprefix" + std::string(eol))
                                    : (".att_syntax prefix" + std::string(eol));
    edits.push_back(ast::SpanEdit{ast::SyntaxSpan{insPos, insPos, startLine, 0}, hdr});
    if (scopedRoutine) {
      const std::uint64_t endPos = prog.stream.lines[endLine].eolEnd;
      const std::string restore = toIntel ? (".att_syntax prefix" + std::string(eol))
                                          : (".intel_syntax noprefix" + std::string(eol));
      edits.push_back(ast::SpanEdit{ast::SyntaxSpan{endPos, endPos, endLine, 0}, restore});
    }
  }

  for (const AsmInstruction& ins : prog.instructions) {
    if (ins.lineIndex < startLine || ins.lineIndex > endLine) continue;
    if (ins.isOpaque) {
      patch.warnings.push_back(
          QStringLiteral("Skipped Opaque line %1 during AT&T <-> Intel conversion.").arg(ins.lineIndex + 1));
      continue;
    }
    if (toIntel && ins.syntaxMode != AsmSyntaxMode::GasAtt) continue;
    if (!toIntel && ins.syntaxMode != AsmSyntaxMode::GasIntelNoprefix) continue;

    std::string warn;
    const auto converted = toIntel ? convertInstructionAttToIntel(ins, *profile, warn)
                                   : convertInstructionIntelToAtt(ins, *profile, warn);
    if (!warn.empty()) patch.warnings.push_back(QString::fromStdString(warn));
    if (converted.has_value()) {
      edits.push_back(ast::SpanEdit{ins.span, *converted});
    }
  }

  ast::FileEdit fe;
  fe.kind = ast::FileEditKind::Modify;
  fe.document = docId;
  fe.expectedRevision = rev;
  fe.edits = std::move(edits);
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

std::expected<ast::PatchSet, RefactorError> planAsmFormatAlign(
    std::string_view source,
    const DocumentId& docId,
    const DocumentRevision& rev,
    AsmDialect dialect,
    bool isPreprocessed) {
  if (!IAsmDialectProfile::forDialect(dialect)) {
    return err(RefactorErrorCode::SemanticConflict,
               QStringLiteral("Assembly dialect is ambiguous; cannot format file."));
  }
  const AsmProgram prog = parseAsm(source, dialect, isPreprocessed);
  if (prog.stream.lines.empty()) {
    return err(RefactorErrorCode::InvalidSelection, QStringLiteral("Document is empty."));
  }

  const std::string_view eol = ast::detectLineEnding(source);
  constexpr std::size_t kIndentCols = 4;
  constexpr std::size_t kMnemonicField = 8;
  constexpr std::size_t kCommentCol = 40;

  // Map lines to their primary statements (preserving multi-statement `;` lines verbatim).
  std::vector<std::vector<std::size_t>> lineStmts(prog.stream.lines.size());
  for (std::size_t si = 0; si < prog.statements.size(); ++si) {
    const std::uint32_t ln = prog.statements[si].lineIndex;
    if (ln < lineStmts.size()) lineStmts[ln].push_back(si);
  }

  std::string out;
  out.reserve(source.size() + 128);

  for (const AsmLineRecord& lr : prog.stream.lines) {
    const std::string_view rawLine = source.substr(lr.start, lr.end - lr.start);
    const bool hasEol = (lr.eolEnd > lr.end);
    const std::string lineEol = hasEol ? std::string(eol) : std::string();

    // 1. Preserve `.S` `#` C-preprocessor directives strictly at column 0!
    if (lr.isPreprocessor) {
      out += std::string(trimSv(rawLine)) + lineEol;
      continue;
    }

    const auto& stList = lineStmts[lr.lineIndex];
    // 2. Preserve blank lines, pure comment lines, and multi-statement `;` lines cleanly.
    if (stList.empty() || stList.size() > 1) {
      out += std::string(rawLine) + lineEol;
      continue;
    }

    const AsmStatement& st = prog.statements[stList[0]];
    const std::string trailingCmt =
        lr.trailingCommentSpan.has_value()
            ? std::string(lr.trailingCommentSpan->slice(source))
            : std::string();

    auto appendComment = [&](std::string& lineBuf) {
      if (trailingCmt.empty()) return;
      if (lineBuf.size() + 2 < kCommentCol) {
        lineBuf.append(kCommentCol - lineBuf.size(), ' ');
      } else {
        lineBuf += "  ";
      }
      lineBuf += trailingCmt;
    };

    if (st.kind == AsmStatementKind::Label) {
      std::string formatted = std::string(trimSv(st.span.slice(source)));
      appendComment(formatted);
      out += formatted + lineEol;
      continue;
    }

    if (st.kind == AsmStatementKind::Directive) {
      const AsmDirective& d = prog.directives[st.detailIndex];
      const bool col0Dir =
          d.kind == AsmDirectiveKind::Section || d.kind == AsmDirectiveKind::Global ||
          d.kind == AsmDirectiveKind::Extern || d.kind == AsmDirectiveKind::Type ||
          d.kind == AsmDirectiveKind::Size || d.kind == AsmDirectiveKind::Equ ||
          d.kind == AsmDirectiveKind::Set || d.kind == AsmDirectiveKind::Define ||
          d.kind == AsmDirectiveKind::Assign || d.kind == AsmDirectiveKind::Include ||
          d.kind == AsmDirectiveKind::Syntax || d.kind == AsmDirectiveKind::MacroBegin ||
          d.kind == AsmDirectiveKind::MacroEnd;
      std::string formatted = (col0Dir ? std::string() : std::string(kIndentCols, ' ')) +
                              std::string(trimSv(st.span.slice(source)));
      appendComment(formatted);
      out += formatted + lineEol;
      continue;
    }

    if (st.kind == AsmStatementKind::Data) {
      const AsmDataDef& d = prog.dataDefs[st.detailIndex];
      // Preserve literal strings and data payloads verbatim!
      std::string formatted = (d.labelName.empty() ? std::string(kIndentCols, ' ') : std::string()) +
                              std::string(trimSv(rawLine.substr(
                                  0, lr.trailingCommentSpan.has_value()
                                         ? static_cast<std::size_t>(lr.trailingCommentSpan->start - lr.start)
                                         : rawLine.size())));
      appendComment(formatted);
      out += formatted + lineEol;
      continue;
    }

    if (st.kind == AsmStatementKind::Instruction) {
      const AsmInstruction& ins = prog.instructions[st.detailIndex];
      std::string formatted(kIndentCols, ' ');
      formatted += ins.mnemonic;
      if (!ins.operands.empty()) {
        const std::size_t pad =
            (ins.mnemonic.size() < kMnemonicField) ? (kMnemonicField - ins.mnemonic.size()) : 1u;
        formatted.append(pad, ' ');
        for (std::size_t oi = 0; oi < ins.operands.size(); ++oi) {
          if (oi > 0) formatted += ", ";
          formatted += ins.operands[oi].rawText;
        }
      }
      appendComment(formatted);
      out += formatted + lineEol;
      continue;
    }

    out += std::string(rawLine) + lineEol;
  }

  ast::PatchSet patch;
  patch.title = QStringLiteral("Format / Column Align Assembly");
  patch.actionKind = ast::ActionKind::Organize;
  patch.requiresPreview = false;

  ast::FileEdit fe;
  fe.kind = ast::FileEditKind::Modify;
  fe.document = docId;
  fe.expectedRevision = rev;
  fe.edits.push_back(ast::SpanEdit{
      ast::SyntaxSpan{0, static_cast<std::uint64_t>(source.size()), 0, 0}, std::move(out)});
  patch.fileEdits.push_back(std::move(fe));
  return patch;
}

}  // namespace gridlock::core::refactor::asm_engine
