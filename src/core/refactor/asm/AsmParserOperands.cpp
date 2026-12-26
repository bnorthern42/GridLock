/**
 * @file AsmParserOperands.cpp
 * @brief Structured Assembly operand parser, AT&T suffix splitter, data-directive
 *        classifier, and integer literal parser shared with `AsmParser.cpp`.
 */

#include "AsmParserInternal.hpp"

#include <algorithm>
#include <array>
#include <charconv>

namespace gridlock::core::refactor::asm_engine {

namespace {

[[nodiscard]] bool isKnownRegNameQuick(std::string_view raw, AsmDialect dialect) noexcept {
  const std::string low = detail::asciiLower(raw);
  if (dialect == AsmDialect::AArch64Gas) {
    if (low == "sp" || low == "wsp" || low == "xzr" || low == "wzr" || low == "fp" || low == "lr") return true;
    if ((low.size() == 2 || low.size() == 3) &&
        (low[0] == 'x' || low[0] == 'w' || low[0] == 'v' || low[0] == 'q' ||
         low[0] == 'd' || low[0] == 's' || low[0] == 'h' || low[0] == 'b')) {
      int v = 0;
      const auto res = std::from_chars(low.data() + 1, low.data() + low.size(), v);
      return res.ec == std::errc{} && res.ptr == low.data() + low.size() && v >= 0 && v <= 31;
    }
    return false;
  }
  if (dialect == AsmDialect::Arm32Gas) {
    if (low == "sb" || low == "sl" || low == "fp" || low == "ip" ||
        low == "sp" || low == "lr" || low == "pc") return true;
    if ((low.size() == 2 || low.size() == 3) &&
        (low[0] == 'r' || low[0] == 's' || low[0] == 'd' || low[0] == 'q')) {
      int v = 0;
      const auto res = std::from_chars(low.data() + 1, low.data() + low.size(), v);
      return res.ec == std::errc{} && res.ptr == low.data() + low.size() && v >= 0 && v <= 31;
    }
    return false;
  }
  static constexpr std::array<std::string_view, 48> kX86 = {
      "ah",  "al",  "ax",  "bh",  "bl",  "bp",  "bpl", "bx",  "ch",  "cl",  "cs",  "cx",
      "dh",  "di",  "dil", "dl",  "ds",  "dx",  "eax", "ebp", "ebx", "ecx", "edi", "edx",
      "eip", "es",  "esi", "esp", "fs",  "gs",  "rax", "rbp", "rbx", "rcx", "rdi", "rdx",
      "rip", "rsi", "rsp", "si",  "sil", "sp",  "spl", "ss",  "st0", "st1", "st2", "st3",
  };
  if (std::binary_search(kX86.begin(), kX86.end(), std::string_view(low))) return true;
  if (low.size() >= 2 && low.size() <= 4 && low[0] == 'r') {
    std::string_view num = std::string_view(low).substr(1);
    if (!num.empty() && (num.back() == 'd' || num.back() == 'w' || num.back() == 'b')) num.remove_suffix(1);
    int v = 0;
    const auto res = std::from_chars(num.data(), num.data() + num.size(), v);
    if (res.ec == std::errc{} && res.ptr == num.data() + num.size() && v >= 8 && v <= 15) return true;
  }
  if (low.size() >= 4 && (low[0] == 'x' || low[0] == 'y' || low[0] == 'z') &&
      low[1] == 'm' && low[2] == 'm') {
    int v = 0;
    const auto res = std::from_chars(low.data() + 3, low.data() + low.size(), v);
    if (res.ec == std::errc{} && res.ptr == low.data() + low.size() && v >= 0 && v <= 31) return true;
  }
  return false;
}

[[nodiscard]] bool isSizeHintWord(std::string_view low) noexcept {
  return low == "byte" || low == "word" || low == "dword" || low == "qword" ||
         low == "oword" || low == "xmmword" || low == "ymmword" || low == "zmmword" ||
         low == "tbyte" || low == "ptr" || low == "rel" || low == "abs" || low == "short" ||
         low == "near" || low == "far";
}

[[nodiscard]] int armRegNumber(std::string_view raw) noexcept {
  const std::string low = detail::asciiLower(raw);
  if (low == "sb") return 9;
  if (low == "sl") return 10;
  if (low == "fp") return 11;
  if (low == "ip") return 12;
  if (low == "sp") return 13;
  if (low == "lr") return 14;
  if (low == "pc") return 15;
  if (low.size() >= 2 && low[0] == 'r') {
    int v = -1;
    const auto r = std::from_chars(low.data() + 1, low.data() + low.size(), v);
    if (r.ec == std::errc{} && r.ptr == low.data() + low.size() && v >= 0 && v <= 15) return v;
  }
  return -1;
}

}  // namespace

namespace detail {

std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

std::string_view trimSv(std::string_view sv) noexcept {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
  return sv;
}

bool isDataKeyword(std::string_view low,
                   bool isNasm,
                   std::uint32_t& widthOut,
                   bool& isStrOut,
                   bool& isReserveOut) noexcept {
  widthOut = 0;
  isStrOut = false;
  isReserveOut = false;
  if (isNasm) {
    if (low == "db") { widthOut = 1; return true; }
    if (low == "dw") { widthOut = 2; return true; }
    if (low == "dd") { widthOut = 4; return true; }
    if (low == "dq") { widthOut = 8; return true; }
    if (low == "dt") { widthOut = 10; return true; }
    if (low == "do" || low == "dy" || low == "dz") { widthOut = 16; return true; }
    if (low == "resb") { widthOut = 1; isReserveOut = true; return true; }
    if (low == "resw") { widthOut = 2; isReserveOut = true; return true; }
    if (low == "resd") { widthOut = 4; isReserveOut = true; return true; }
    if (low == "resq") { widthOut = 8; isReserveOut = true; return true; }
    if (low == "times") { widthOut = 1; isReserveOut = true; return true; }
    return false;
  }
  if (low == ".byte") { widthOut = 1; return true; }
  if (low == ".hword" || low == ".short" || low == ".2byte") { widthOut = 2; return true; }
  if (low == ".word" || low == ".long" || low == ".int" || low == ".4byte") { widthOut = 4; return true; }
  if (low == ".quad" || low == ".8byte" || low == ".xword") { widthOut = 8; return true; }
  if (low == ".ascii" || low == ".asciz" || low == ".string") { isStrOut = true; return true; }
  if (low == ".zero" || low == ".space" || low == ".skip" || low == ".fill") { isReserveOut = true; return true; }
  return false;
}

bool isSectionCodeByName(std::string_view name) noexcept {
  const std::string low = asciiLower(name);
  if (low.find(".rodata") != std::string::npos || low.find(".data") != std::string::npos ||
      low.find(".bss") != std::string::npos || low.find(".note") != std::string::npos ||
      low.find(".comment") != std::string::npos) {
    return false;
  }
  return true;
}

void splitAttMnemonicSuffix(std::string_view low, std::string& baseOut, char& suffixOut) {
  baseOut = std::string(low);
  suffixOut = '\0';
  if (low.size() < 3) return;
  static constexpr std::array<std::string_view, 27> kNoStrip = {
      "call", "cbw",  "cdq",  "cltd", "cqo",  "cwde", "imul", "ja",   "jae",
      "jb",   "jbe",  "jg",   "jge",  "jl",   "jle",  "jnb",  "jnbe", "jnl",
      "jnle", "mul",  "rcl",  "rol",  "sal",  "shl",  "sub",  "syscall", "xchg",
  };
  if (std::binary_search(kNoStrip.begin(), kNoStrip.end(), low)) return;
  const char last = low.back();
  if (last == 'q' || last == 'l' || last == 'w' || last == 'b') {
    const std::string_view stem = low.substr(0, low.size() - 1);
    static constexpr std::array<std::string_view, 34> kAttStems = {
        "adc",  "add",   "and",   "bsf",  "bsr",  "bt",   "btc",  "btr",  "bts",
        "call", "cmp",   "cmpxchg", "dec", "div", "idiv", "imul", "inc",  "lea",
        "mov",  "movabs", "mul",  "neg",  "not",  "or",   "pop",  "push", "ret",
        "sal",  "sar",   "sbb",   "shl",  "shr",  "sub",  "test",
    };
    if (std::binary_search(kAttStems.begin(), kAttStems.end(), stem) || stem == "xor" ||
        stem == "xchg" || stem == "xadd" || stem == "movz" || stem == "movs" ||
        stem == "movzb" || stem == "movzw" || stem == "movsb" || stem == "movsw" ||
        stem == "movsl") {
      baseOut = std::string(stem);
      suffixOut = last;
    }
  }
}

AsmOperand parseSingleOperand(std::string_view src,
                              const std::vector<AsmToken>& toks,
                              std::size_t begin,
                              std::size_t end,
                              AsmDialect dialect,
                              AsmSyntaxMode mode) {
  AsmOperand op;
  if (begin >= end) return op;
  op.span = ast::SyntaxSpan{toks[begin].span.start, toks[end - 1].span.end,
                            toks[begin].span.line, toks[begin].span.col};
  op.rawText = std::string(trimSv(op.span.slice(src)));

  auto recordSym = [&](const AsmToken& t) {
    const std::string_view txt = t.text(src);
    if (txt.empty()) return;
    if (isKnownRegNameQuick(txt, dialect) || isSizeHintWord(asciiLower(txt))) return;
    const bool isQualNasm =
        (dialect == AsmDialect::X86NasmMasm && txt.find('.') != std::string_view::npos && txt[0] != '.');
    op.extraSymbols.push_back(AsmSymbolRefSpan{std::string(txt), t.span, isQualNasm});
  };

  if (toks[begin].kind == AsmTokenKind::LBrace && toks[end - 1].kind == AsmTokenKind::RBrace) {
    op.kind = AsmOperandKind::RegList;
    for (std::size_t i = begin + 1; i + 1 < end; ++i) {
      if (toks[i].kind != AsmTokenKind::Identifier) continue;
      if (i + 2 < end - 1 && toks[i + 1].kind == AsmTokenKind::Minus &&
          toks[i + 2].kind == AsmTokenKind::Identifier) {
        const int a = armRegNumber(toks[i].text(src));
        const int b = armRegNumber(toks[i + 2].text(src));
        if (a >= 0 && b >= a) {
          for (int r = a; r <= b; ++r) {
            if (r == 13) op.regListRegs.push_back("sp");
            else if (r == 14) op.regListRegs.push_back("lr");
            else if (r == 15) op.regListRegs.push_back("pc");
            else op.regListRegs.push_back("r" + std::to_string(r));
          }
          i += 2;
          continue;
        }
      }
      op.regListRegs.push_back(asciiLower(toks[i].text(src)));
    }
    return op;
  }

  if (dialect == AsmDialect::Arm32Gas && toks[begin].kind == AsmTokenKind::Equals && begin + 1 < end) {
    op.kind = AsmOperandKind::LiteralPool;
    op.symbolName = std::string(toks[begin + 1].text(src));
    op.symbolSpan = toks[begin + 1].span;
    recordSym(toks[begin + 1]);
    return op;
  }

  if (mode == AsmSyntaxMode::GasAtt && toks[begin].kind == AsmTokenKind::Percent &&
      begin + 2 == end && toks[begin + 1].kind == AsmTokenKind::Identifier) {
    op.kind = AsmOperandKind::Register;
    op.hasPercentPrefix = true;
    op.regName = std::string(toks[begin + 1].text(src));
    op.regSpan = toks[begin + 1].span;
    return op;
  }

  if (toks[begin].kind == AsmTokenKind::ImmediatePrefix) {
    op.hasImmPrefix = true;
    op.kind = AsmOperandKind::Immediate;
    if (begin + 1 < end) {
      const std::string_view valSv = trimSv(src.substr(
          toks[begin + 1].span.start, toks[end - 1].span.end - toks[begin + 1].span.start));
      op.immValue = parseAsmIntLiteral(valSv);
      if (!op.immValue.has_value()) {
        for (std::size_t i = begin + 1; i < end; ++i) {
          if (toks[i].kind == AsmTokenKind::Identifier || toks[i].kind == AsmTokenKind::LocalLabel) {
            if (op.symbolName.empty()) {
              op.symbolName = std::string(toks[i].text(src));
              op.symbolSpan = toks[i].span;
            }
            recordSym(toks[i]);
          }
        }
      }
    }
    return op;
  }

  std::size_t lbr = end;
  std::size_t rbr = end;
  for (std::size_t i = begin; i < end; ++i) {
    if (toks[i].kind == AsmTokenKind::LBracket && lbr == end) lbr = i;
    if (toks[i].kind == AsmTokenKind::RBracket) rbr = i;
  }
  if (lbr < rbr && rbr < end) {
    op.kind = AsmOperandKind::Memory;
    if (lbr > begin) {
      op.memSizeHint = std::string(trimSv(
          src.substr(toks[begin].span.start, toks[lbr - 1].span.end - toks[begin].span.start)));
    }
    if (rbr + 1 < end && toks[rbr + 1].kind == AsmTokenKind::Bang) op.hasPreIndexWriteback = true;
    for (std::size_t i = lbr + 1; i < rbr; ++i) {
      const AsmToken& t = toks[i];
      if (t.kind == AsmTokenKind::Identifier && isKnownRegNameQuick(t.text(src), dialect)) {
        const std::string low = asciiLower(t.text(src));
        if (low == "rip" || low == "pc") op.isRipOrPcRelative = true;
        const bool hasScaleAfter = (i + 2 < rbr && toks[i + 1].kind == AsmTokenKind::Star &&
                                    toks[i + 2].kind == AsmTokenKind::Number);
        if (hasScaleAfter) {
          op.memIndexReg = std::string(t.text(src));
          op.memIndexSpan = t.span;
          if (const auto sc = parseAsmIntLiteral(toks[i + 2].text(src))) op.memScale = static_cast<int>(*sc);
          i += 2;
        } else if (op.memBaseReg.empty()) {
          op.memBaseReg = std::string(t.text(src));
          op.memBaseSpan = t.span;
        } else if (op.memIndexReg.empty()) {
          op.memIndexReg = std::string(t.text(src));
          op.memIndexSpan = t.span;
        }
      } else if (t.kind == AsmTokenKind::Number) {
        std::string numStr(t.text(src));
        if (i > lbr + 1 && toks[i - 1].kind == AsmTokenKind::Minus) numStr = "-" + numStr;
        if (op.memDisp.empty()) op.memDisp = numStr;
      } else if (t.kind == AsmTokenKind::Identifier || t.kind == AsmTokenKind::LocalLabel) {
        if (!isSizeHintWord(asciiLower(t.text(src)))) {
          if (op.symbolName.empty()) {
            op.symbolName = std::string(t.text(src));
            op.symbolSpan = t.span;
          }
          recordSym(t);
        }
      }
    }
    return op;
  }

  if (mode == AsmSyntaxMode::GasAtt) {
    std::size_t lp = end;
    std::size_t rp = end;
    for (std::size_t i = begin; i < end; ++i) {
      if (toks[i].kind == AsmTokenKind::LParen && lp == end) lp = i;
      if (toks[i].kind == AsmTokenKind::RParen) rp = i;
    }
    if (lp < rp && rp < end) {
      op.kind = AsmOperandKind::Memory;
      if (lp > begin) {
        op.memDisp = std::string(trimSv(
            src.substr(toks[begin].span.start, toks[lp - 1].span.end - toks[begin].span.start)));
        for (std::size_t i = begin; i < lp; ++i) {
          if (toks[i].kind == AsmTokenKind::Identifier || toks[i].kind == AsmTokenKind::LocalLabel) {
            if (op.symbolName.empty()) {
              op.symbolName = std::string(toks[i].text(src));
              op.symbolSpan = toks[i].span;
            }
            recordSym(toks[i]);
          } else if (toks[i].kind == AsmTokenKind::Relocation) {
            op.relocSuffix = std::string(toks[i].text(src));
          }
        }
      }
      int slot = 0;
      for (std::size_t i = lp + 1; i < rp; ++i) {
        if (toks[i].kind == AsmTokenKind::Comma) { ++slot; continue; }
        if (toks[i].kind == AsmTokenKind::Percent && i + 1 < rp &&
            toks[i + 1].kind == AsmTokenKind::Identifier) {
          const std::string reg(toks[i + 1].text(src));
          if (asciiLower(reg) == "rip") op.isRipOrPcRelative = true;
          if (slot == 0) { op.memBaseReg = reg; op.memBaseSpan = toks[i + 1].span; }
          else if (slot == 1) { op.memIndexReg = reg; op.memIndexSpan = toks[i + 1].span; }
          ++i;
        } else if (slot == 2 && toks[i].kind == AsmTokenKind::Number) {
          if (const auto sc = parseAsmIntLiteral(toks[i].text(src))) op.memScale = static_cast<int>(*sc);
        }
      }
      return op;
    }
  }

  if (toks[begin].kind == AsmTokenKind::Relocation && begin + 1 < end) {
    op.kind = AsmOperandKind::SymbolRef;
    op.relocPrefix = std::string(toks[begin].text(src));
    op.symbolName = std::string(toks[begin + 1].text(src));
    op.symbolSpan = toks[begin + 1].span;
    recordSym(toks[begin + 1]);
    return op;
  }

  if (begin + 1 == end) {
    const AsmToken& t = toks[begin];
    if (t.kind == AsmTokenKind::NumericLabelRef) {
      op.kind = AsmOperandKind::SymbolRef;
      op.isNumericBranchTarget = true;
      const std::string_view sv = t.text(src);
      op.numericTargetId = sv[0] - '0';
      op.numericForward = (sv[1] == 'f' || sv[1] == 'F');
      op.symbolName = std::string(sv);
      op.symbolSpan = t.span;
      return op;
    }
    if (t.kind == AsmTokenKind::Number) {
      op.kind = AsmOperandKind::Immediate;
      op.immValue = parseAsmIntLiteral(t.text(src));
      return op;
    }
    if (t.kind == AsmTokenKind::Identifier && isKnownRegNameQuick(t.text(src), dialect)) {
      op.kind = AsmOperandKind::Register;
      op.regName = std::string(t.text(src));
      op.regSpan = t.span;
      return op;
    }
    if (t.kind == AsmTokenKind::Identifier || t.kind == AsmTokenKind::LocalLabel ||
        t.kind == AsmTokenKind::MacroLocal) {
      op.kind = AsmOperandKind::SymbolRef;
      op.symbolName = std::string(t.text(src));
      op.symbolSpan = t.span;
      recordSym(t);
      return op;
    }
  }

  if (begin + 2 == end && toks[begin].kind == AsmTokenKind::Minus &&
      toks[begin + 1].kind == AsmTokenKind::Number) {
    op.kind = AsmOperandKind::Immediate;
    op.immValue = parseAsmIntLiteral(op.rawText);
    return op;
  }
  if (begin + 2 == end &&
      (toks[begin].kind == AsmTokenKind::Identifier || toks[begin].kind == AsmTokenKind::LocalLabel) &&
      toks[begin + 1].kind == AsmTokenKind::Relocation) {
    op.kind = AsmOperandKind::SymbolRef;
    op.symbolName = std::string(toks[begin].text(src));
    op.symbolSpan = toks[begin].span;
    op.relocSuffix = std::string(toks[begin + 1].text(src));
    recordSym(toks[begin]);
    return op;
  }

  op.kind = AsmOperandKind::Expression;
  for (std::size_t i = begin; i < end; ++i) {
    if (toks[i].kind == AsmTokenKind::Percent && i + 1 < end &&
        toks[i + 1].kind == AsmTokenKind::Identifier) {
      op.regName = std::string(toks[i + 1].text(src));
      op.regSpan = toks[i + 1].span;
      op.hasPercentPrefix = true;
      ++i;
      continue;
    }
    if (toks[i].kind == AsmTokenKind::Relocation) {
      if (op.relocPrefix.empty() && i == begin) op.relocPrefix = std::string(toks[i].text(src));
      else op.relocSuffix = std::string(toks[i].text(src));
      continue;
    }
    if (toks[i].kind == AsmTokenKind::Identifier || toks[i].kind == AsmTokenKind::LocalLabel ||
        toks[i].kind == AsmTokenKind::MacroLocal) {
      if (op.symbolName.empty() && !isKnownRegNameQuick(toks[i].text(src), dialect) &&
          !isSizeHintWord(asciiLower(toks[i].text(src)))) {
        op.symbolName = std::string(toks[i].text(src));
        op.symbolSpan = toks[i].span;
      }
      recordSym(toks[i]);
    }
  }
  return op;
}

}  // namespace detail

std::optional<std::int64_t> parseAsmIntLiteral(std::string_view text) noexcept {
  text = detail::trimSv(text);
  if (text.empty()) return std::nullopt;
  bool neg = false;
  if (text.front() == '-') {
    neg = true;
    text.remove_prefix(1);
    text = detail::trimSv(text);
  } else if (text.front() == '+') {
    text.remove_prefix(1);
    text = detail::trimSv(text);
  }
  if (text.empty()) return std::nullopt;

  int base = 10;
  std::string cleaned;
  cleaned.reserve(text.size());
  if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    base = 16;
    text.remove_prefix(2);
  } else if (text.size() > 2 && text[0] == '0' && (text[1] == 'b' || text[1] == 'B')) {
    base = 2;
    text.remove_prefix(2);
  } else if (text.size() > 2 && text[0] == '0' && (text[1] == 'o' || text[1] == 'O')) {
    base = 8;
    text.remove_prefix(2);
  } else if (text.size() > 1 && (text.back() == 'h' || text.back() == 'H')) {
    base = 16;
    text.remove_suffix(1);
  }
  for (char c : text) {
    if (c != '_') cleaned.push_back(c);
  }
  if (cleaned.empty()) return std::nullopt;
  std::int64_t val = 0;
  const auto res = std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), val, base);
  if (res.ec != std::errc{} || res.ptr != cleaned.data() + cleaned.size()) return std::nullopt;
  return neg ? -val : val;
}

}  // namespace gridlock::core::refactor::asm_engine
