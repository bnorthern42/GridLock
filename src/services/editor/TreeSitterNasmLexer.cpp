/**
 * @file TreeSitterNasmLexer.cpp
 * @brief Native lexical syntax highlighter for NASM assembly (`.nasm`) working under both
 *        `GRIDLOCK_HAS_TREESITTER=0` and `GRIDLOCK_HAS_TREESITTER=1` builds.
 */

#include "TreeSitterService.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::services::editor::detail {

namespace {

[[nodiscard]] constexpr char ascii_lower_char(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] std::string to_ascii_lower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) c = ascii_lower_char(c);
  return out;
}

[[nodiscard]] bool is_nasm_ident_start(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalpha(u) != 0 || c == '_' || c == '?' || c == '@';
}

[[nodiscard]] bool is_nasm_ident_char(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalnum(u) != 0 || c == '_' || c == '$' || c == '#' || c == '@' || c == '~' || c == '?' || c == '.';
}

[[nodiscard]] bool is_hex_digit(char c) noexcept {
  return std::isxdigit(static_cast<unsigned char>(c)) != 0;
}

[[nodiscard]] bool is_oct_digit(char c) noexcept {
  return c >= '0' && c <= '7';
}

template <size_t N>
[[nodiscard]] constexpr bool is_strictly_sorted(const std::array<std::string_view, N>& a) noexcept {
  for (size_t i = 1; i < N; ++i) {
    if (!(a[i - 1] < a[i])) return false;
  }
  return true;
}

template <size_t N>
[[nodiscard]] bool in_sorted(const std::array<std::string_view, N>& a, std::string_view w) noexcept {
  return std::binary_search(a.begin(), a.end(), w);
}

constexpr std::array<std::string_view, 54> kNasmPreprocDirectives = {
    "%arg",       "%assign",    "%clear",     "%define",    "%defstr",    "%deftok",
    "%depend",    "%elif",      "%elifctx",   "%elifdef",   "%elifempty", "%elifenv",
    "%elifid",    "%elifidn",   "%elifidni",  "%elifnctx",  "%elifndef",  "%elifnum",
    "%elifstr",   "%else",      "%endif",     "%endmacro",  "%endrep",    "%error",
    "%exitmacro", "%exitrep",   "%fatal",     "%iassign",   "%idefine",   "%if",
    "%ifctx",     "%ifdef",     "%ifempty",   "%ifenv",     "%ifid",      "%ifidn",
    "%ifidni",    "%ifnctx",    "%ifndef",    "%ifnum",     "%ifstr",     "%imacro",
    "%include",   "%irmacro",   "%ixdefine",  "%line",      "%local",     "%macro",
    "%pathsearch","%pop",       "%pragma",    "%push",      "%rep",       "%rmacro",
};
static_assert(is_strictly_sorted(kNasmPreprocDirectives), "kNasmPreprocDirectives must be sorted");

constexpr std::array<std::string_view, 10> kNasmPreprocTail = {
    "%rotate", "%stacksize", "%strcat", "%strlen", "%substr",
    "%undef",  "%use",       "%warning","%xdefine","%xlocal",
};
static_assert(is_strictly_sorted(kNasmPreprocTail), "kNasmPreprocTail must be sorted");

[[nodiscard]] bool is_nasm_preproc_directive(std::string_view low) noexcept {
  return in_sorted(kNasmPreprocDirectives, low) || in_sorted(kNasmPreprocTail, low);
}

constexpr std::array<std::string_view, 29> kNasmDirectives = {
    "abs",      "absolute", "align",    "alignb",   "at",       "bits",     "common",
    "cpu",      "default",  "endstruc", "equ",      "extern",   "global",   "iend",
    "incbin",   "istruc",   "map",      "org",      "rel",      "sectalign","section",
    "segment",  "struc",    "times",    "use16",    "use32",    "use64",    "warning",
    "wrt",
};
static_assert(is_strictly_sorted(kNasmDirectives), "kNasmDirectives must be sorted");

constexpr std::array<std::string_view, 31> kNasmTypesAndSizes = {
    "byte",   "db",     "dd",     "do",     "dq",     "dt",     "dw",     "dword",
    "dy",     "dz",     "far",    "near",   "nosplit","oword",  "ptr",    "qword",
    "resb",   "resd",   "reso",   "resq",   "rest",   "resw",   "resy",   "resz",
    "seg",    "short",  "strict", "tword",  "word",   "yword",  "zword",
};
static_assert(is_strictly_sorted(kNasmTypesAndSizes), "kNasmTypesAndSizes must be sorted");

constexpr std::array<std::string_view, 286> kNasmMnemonics = {
    "adc",         "add",         "addpd",       "addps",       "addsd",       "addss",
    "and",         "andn",        "andpd",       "andps",       "bextr",       "blsi",
    "blsmsk",      "blsr",        "bsf",         "bsr",         "bswap",       "bt",
    "btc",         "btr",         "bts",         "bzhi",        "call",        "cbw",
    "cdq",         "cdqe",        "clc",         "cld",         "clflush",     "clflushopt",
    "cli",         "cmc",         "cmova",       "cmovae",      "cmovb",       "cmovbe",
    "cmovc",       "cmove",       "cmovg",       "cmovge",      "cmovl",       "cmovle",
    "cmovna",      "cmovnae",     "cmovnb",      "cmovnbe",     "cmovnc",      "cmovne",
    "cmovng",      "cmovnge",     "cmovnl",      "cmovnle",     "cmovno",      "cmovnp",
    "cmovns",      "cmovnz",      "cmovo",       "cmovp",       "cmovpe",      "cmovpo",
    "cmovs",       "cmovz",       "cmp",         "cmpsb",       "cmpsd",       "cmpsq",
    "cmpsw",       "cmpxchg",     "cmpxchg16b",  "cmpxchg8b",   "comisd",      "comiss",
    "cpuid",       "cqo",         "cvtsd2ss",    "cvtsi2sd",    "cvtsi2ss",    "cvtss2sd",
    "cvttsd2si",   "cvttss2si",   "cwd",         "cwde",        "dec",         "div",
    "divpd",       "divps",       "divsd",       "divss",       "endbr32",     "endbr64",
    "enter",       "fabs",        "fadd",        "faddp",       "fchs",        "fcom",
    "fcomi",       "fcomip",      "fcomp",       "fcompp",      "fcos",        "fdiv",
    "fdivp",       "fild",        "finit",       "fist",        "fistp",       "fld",
    "fldcw",       "fmul",        "fmulp",       "fninit",      "fnstcw",      "fnstsw",
    "fsin",        "fsqrt",       "fst",         "fstcw",       "fstp",        "fstsw",
    "fsub",        "fsubp",       "fucomi",      "fucomip",     "fxch",        "hlt",
    "idiv",        "imul",        "in",          "inc",         "insb",        "insd",
    "insw",        "int",         "int3",        "into",        "invlpg",      "iret",
    "iretd",       "iretq",       "ja",          "jae",         "jb",          "jbe",
    "jc",          "jcxz",        "je",          "jecxz",       "jg",          "jge",
    "jl",          "jle",         "jmp",         "jna",         "jnae",        "jnb",
    "jnbe",        "jnc",         "jne",         "jng",         "jnge",        "jnl",
    "jnle",        "jno",         "jnp",         "jns",         "jnz",         "jo",
    "jp",          "jpe",         "jpo",         "jrcxz",       "js",          "jz",
    "lahf",        "lea",         "leave",       "lfence",      "lgdt",        "lidt",
    "lldt",        "lock",        "lodsb",       "lodsd",       "lodsq",       "lodsw",
    "loop",        "loope",       "loopne",      "loopnz",      "loopz",       "ltr",
    "lzcnt",       "maxpd",       "maxps",       "mfence",      "minpd",       "minps",
    "mov",         "movabs",      "movapd",      "movaps",      "movbe",       "movd",
    "movdqa",      "movdqu",      "movhlps",     "movlhps",     "movntdq",     "movntpd",
    "movntps",     "movq",        "movsb",       "movsd",       "movsq",       "movss",
    "movsw",       "movsx",       "movsxd",      "movupd",      "movups",      "movzx",
    "mul",         "mulpd",       "mulps",       "mulsd",       "mulss",       "mulx",
    "neg",         "nop",         "not",         "or",          "orpd",        "orps",
    "out",         "outsb",       "outsd",       "outsw",       "paddb",       "paddd",
    "paddq",       "paddw",       "pand",        "pause",       "pdep",        "pext",
    "pmulld",      "pmullw",      "pop",         "popa",        "popcnt",      "popf",
    "popfq",       "por",         "prefetchnta", "prefetcht0",  "prefetcht1",  "prefetcht2",
    "pshufb",      "pshufd",      "psubb",       "psubd",       "psubq",       "psubw",
    "push",        "pusha",       "pushf",       "pushfq",      "pxor",        "rcl",
    "rcr",         "rdpmc",       "rdtsc",       "rdtscp",      "rep",         "repe",
    "repne",       "repnz",       "repz",        "ret",         "retf",        "retn",
    "rol",         "ror",         "rorx",        "sahf",
};
static_assert(is_strictly_sorted(kNasmMnemonics), "kNasmMnemonics must be sorted");

constexpr std::array<std::string_view, 128> kNasmMnemonicsExt = {
    "sal",         "sar",         "sarx",        "sbb",         "scasb",       "scasd",
    "scasq",       "scasw",       "seta",        "setae",       "setb",        "setbe",
    "setc",        "sete",        "setg",        "setge",       "setl",        "setle",
    "setna",       "setnae",      "setnb",       "setnbe",      "setnc",       "setne",
    "setng",       "setnge",      "setnl",       "setnle",      "setno",       "setnp",
    "setns",       "setnz",       "seto",        "setp",        "setpe",       "setpo",
    "sets",        "setz",        "sfence",      "sgdt",        "shl",         "shld",
    "shlx",        "shr",         "shrd",        "shrx",        "shufpd",      "shufps",
    "sidt",        "sldt",        "sqrtpd",      "sqrtps",      "sqrtsd",      "sqrtss",
    "stc",         "std",         "sti",         "stosb",       "stosd",       "stosq",
    "stosw",       "str",         "sub",         "subpd",       "subps",       "subsd",
    "subss",       "syscall",     "sysenter",    "sysexit",     "sysret",      "test",
    "tzcnt",       "ucomisd",     "ucomiss",     "ud2",         "unpckhpd",    "unpckhps",
    "unpcklpd",    "unpcklps",    "vaddpd",      "vaddps",      "vaddsd",      "vaddss",
    "vbroadcastsd","vbroadcastss","vdivpd",      "vdivps",      "vdivsd",      "vdivss",
    "vextractf128","vfmadd132pd", "vfmadd132ps", "vfmadd213pd", "vfmadd213ps", "vfmadd231pd",
    "vfmadd231ps", "vfmsub132pd", "vfmsub132ps", "vfmsub213pd", "vfmsub213ps", "vfmsub231pd",
    "vfmsub231ps", "vgatherdpd",  "vgatherdps",  "vinsertf128", "vmovapd",     "vmovaps",
    "vmovdqa",     "vmovdqa32",   "vmovdqa64",   "vmovdqu",     "vmovdqu32",   "vmovdqu64",
    "vmovsd",      "vmovss",      "vmovupd",     "vmovups",     "vmulpd",      "vmulps",
    "vmulsd",      "vmulss",      "vpaddb",      "vpaddd",      "vpaddq",      "vpaddw",
    "vpbroadcastd","vpbroadcastq",
};
static_assert(is_strictly_sorted(kNasmMnemonicsExt), "kNasmMnemonicsExt must be sorted");

constexpr std::array<std::string_view, 32> kNasmMnemonicsAvxTail = {
    "vperm2f128",  "vperm2i128",  "vpermd",      "vpermq",      "vpsubb",      "vpsubd",
    "vpsubq",      "vpsubw",      "vpxor",       "vpxord",      "vpxorq",      "vscatterdpd",
    "vscatterdps", "vshufpd",     "vshufps",     "vsqrtpd",     "vsqrtps",     "vsubpd",
    "vsubps",      "vsubsd",      "vsubss",      "vxorpd",      "vxorps",      "vzeroall",
    "vzeroupper",  "wbinvd",      "xadd",        "xchg",        "xgetbv",      "xor",
    "xorpd",       "xorps",
};
static_assert(is_strictly_sorted(kNasmMnemonicsAvxTail), "kNasmMnemonicsAvxTail must be sorted");

constexpr std::array<std::string_view, 48> kNasmNamedRegs = {
    "ah",     "al",     "ax",     "bh",     "bl",     "bp",     "bpl",    "bx",
    "ch",     "cl",     "cs",     "cx",     "dh",     "di",     "dil",    "dl",
    "ds",     "dx",     "eax",    "ebp",    "ebx",    "ecx",    "edi",    "edx",
    "eflags", "eip",    "es",     "esi",    "esp",    "flags",  "fs",     "gs",
    "ip",     "rax",    "rbp",    "rbx",    "rcx",    "rdi",    "rdx",    "rflags",
    "rip",    "rsi",    "rsp",    "si",     "sil",    "sp",     "spl",    "ss",
};
static_assert(is_strictly_sorted(kNasmNamedRegs), "kNasmNamedRegs must be sorted");

[[nodiscard]] bool parse_small_uint(std::string_view sv, unsigned maxVal) noexcept {
  if (sv.empty() || sv.size() > 2) return false;
  unsigned v = 0;
  for (char c : sv) {
    if (c < '0' || c > '9') return false;
    v = v * 10u + static_cast<unsigned>(c - '0');
  }
  return v <= maxVal;
}

[[nodiscard]] bool is_nasm_register(std::string_view low) noexcept {
  if (low.size() < 2 || low.size() > 6) return false;
  if (in_sorted(kNasmNamedRegs, low)) return true;

  // r8..r15 with optional d/w/b suffix
  if (low[0] == 'r') {
    std::string_view num = low.substr(1);
    if (!num.empty() && (num.back() == 'd' || num.back() == 'w' || num.back() == 'b')) {
      num.remove_suffix(1);
    }
    if (num.size() == 1 && (num[0] == '8' || num[0] == '9')) return true;
    if (num.size() == 2 && num[0] == '1' && num[1] >= '0' && num[1] <= '5') return true;
    return false;
  }
  // xmm0..31, ymm0..31, zmm0..31
  if (low.size() >= 4 && (low[0] == 'x' || low[0] == 'y' || low[0] == 'z') &&
      low[1] == 'm' && low[2] == 'm') {
    return parse_small_uint(low.substr(3), 31u);
  }
  // st0..st7, mm0..mm7, dr0..dr7
  if (low.size() == 3 &&
      ((low[0] == 's' && low[1] == 't') || (low[0] == 'm' && low[1] == 'm') ||
       (low[0] == 'd' && low[1] == 'r'))) {
    return low[2] >= '0' && low[2] <= '7';
  }
  // cr0..cr8 (and cr10..cr15)
  if (low.size() >= 3 && low[0] == 'c' && low[1] == 'r') {
    return parse_small_uint(low.substr(2), 15u);
  }
  // k0..k7 (AVX-512 opmask)
  if (low.size() == 2 && low[0] == 'k' && low[1] >= '0' && low[1] <= '7') {
    return true;
  }
  return false;
}

[[nodiscard]] bool is_nasm_mnemonic(std::string_view low) noexcept {
  return in_sorted(kNasmMnemonics, low) || in_sorted(kNasmMnemonicsExt, low) ||
         in_sorted(kNasmMnemonicsAvxTail, low);
}

[[nodiscard]] size_t scan_nasm_number(std::string_view line, size_t start) noexcept {
  const size_t n = line.size();
  size_t i = start;
  if (line[i] == '$' && i + 1 < n && is_hex_digit(line[i + 1])) {
    ++i;
    while (i < n && (is_hex_digit(line[i]) || line[i] == '_')) ++i;
    return i;
  }

  // Prefixed radix: 0x/0h hex, 0b/0y binary, 0o/0q octal.
  if (line[i] == '0' && i + 1 < n) {
    const char p = ascii_lower_char(line[i + 1]);
    if (p == 'x' || p == 'h') {
      size_t j = i + 2;
      while (j < n && (is_hex_digit(line[j]) || line[j] == '_')) ++j;
      if (j > i + 2) return j;
    } else if (p == 'b' || p == 'y') {
      size_t j = i + 2;
      while (j < n && (line[j] == '0' || line[j] == '1' || line[j] == '_')) ++j;
      if (j > i + 2) return j;
    } else if (p == 'o' || p == 'q') {
      size_t j = i + 2;
      while (j < n && (is_oct_digit(line[j]) || line[j] == '_')) ++j;
      if (j > i + 2) return j;
    }
  }

  // Suffixed radix: 10h, 0FFh, 1010b, 77q, 755o, 100d.
  size_t alnumEnd = i;
  while (alnumEnd < n && (std::isalnum(static_cast<unsigned char>(line[alnumEnd])) != 0 || line[alnumEnd] == '_')) {
    ++alnumEnd;
  }
  if (alnumEnd > i + 1) {
    const char tail = ascii_lower_char(line[alnumEnd - 1]);
    const std::string_view body = line.substr(i, alnumEnd - 1 - i);
    auto allMatch = [&](auto pred) {
      return std::all_of(body.begin(), body.end(), [&](char ch) { return ch == '_' || pred(ch); });
    };
    if ((tail == 'h' || tail == 'x') && allMatch(is_hex_digit)) return alnumEnd;
    if ((tail == 'b' || tail == 'y') && allMatch([](char ch) { return ch == '0' || ch == '1'; })) return alnumEnd;
    if ((tail == 'q' || tail == 'o') && allMatch(is_oct_digit)) return alnumEnd;
    if (tail == 'd' && allMatch([](char ch) { return std::isdigit(static_cast<unsigned char>(ch)) != 0; })) {
      return alnumEnd;
    }
  }

  // Decimal / floating-point literal.
  while (i < n && (std::isdigit(static_cast<unsigned char>(line[i])) != 0 || line[i] == '_')) ++i;
  if (i + 1 < n && line[i] == '.' && std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0) {
    ++i;
    while (i < n && (std::isdigit(static_cast<unsigned char>(line[i])) != 0 || line[i] == '_')) ++i;
  }
  if (i < n && (line[i] == 'e' || line[i] == 'E')) {
    size_t e = i + 1;
    if (e < n && (line[e] == '+' || line[e] == '-')) ++e;
    if (e < n && std::isdigit(static_cast<unsigned char>(line[e])) != 0) {
      i = e + 1;
      while (i < n && (std::isdigit(static_cast<unsigned char>(line[i])) != 0 || line[i] == '_')) ++i;
    }
  }
  return i;
}

}  // namespace

void lex_nasm_line(std::string_view line, std::vector<HighlightSpan>& out) {
  out.clear();
  const size_t n = line.size();
  if (n == 0) return;

  auto push = [&](size_t s, size_t len, TokenKind k) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k});
  };

  size_t i = 0;
  while (i < n) {
    const char c = line[i];
    if (c == ' ' || c == '\t' || c == '\r') {
      ++i;
      continue;
    }

    // NASM line comments start with ';' (never '#').
    if (c == ';') {
      push(i, n - i, TokenKind::Comment);
      return;
    }

    // String & character literals: "...", '...', `...` (unclosed stops safely at EOL).
    if (c == '"' || c == '\'' || c == '`') {
      const char q = c;
      const size_t s = i++;
      while (i < n) {
        if (line[i] == '\\' && i + 1 < n && (q == '`' || line[i + 1] == q || line[i + 1] == '\\')) {
          i += 2;
          continue;
        }
        if (line[i++] == q) break;
      }
      push(s, i - s, TokenKind::String);
      continue;
    }

    // NASM preprocessor directives (%define, %macro, %include, ...), macro locals (%%lbl), and params (%1, %$x).
    if (c == '%') {
      if (i + 1 < n && line[i + 1] == '%' && i + 2 < n && is_nasm_ident_start(line[i + 2])) {
        const size_t s = i;
        i += 2;
        while (i < n && is_nasm_ident_char(line[i])) ++i;
        push(s, i - s, (i < n && line[i] == ':') ? TokenKind::Function : TokenKind::Preprocessor);
        continue;
      }
      if (i + 1 < n && std::isalpha(static_cast<unsigned char>(line[i + 1])) != 0) {
        const size_t s = i++;
        while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == '_')) ++i;
        const std::string low = to_ascii_lower(line.substr(s, i - s));
        push(s, i - s, is_nasm_preproc_directive(low) ? TokenKind::Preprocessor : TokenKind::Operator);
        continue;
      }
      if (i + 1 < n && (std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0 || line[i + 1] == '$')) {
        const size_t s = i++;
        while (i < n && is_nasm_ident_char(line[i])) ++i;
        push(s, i - s, TokenKind::Preprocessor);
        continue;
      }
      push(i++, 1, TokenKind::Operator);
      continue;
    }

    // Local labels (.loop:, ..@lbl:) or dotted identifiers.
    if (c == '.' && i + 1 < n && is_nasm_ident_char(line[i + 1])) {
      const size_t s = i++;
      while (i < n && is_nasm_ident_char(line[i])) ++i;
      if (i < n && line[i] == ':') {
        push(s, i - s, TokenKind::Function);
      }
      continue;
    }

    // Numeric literals (0x..., 10h, 1010b, 77q, $0ff, decimals, floats).
    if (std::isdigit(static_cast<unsigned char>(c)) != 0 ||
        (c == '$' && i + 1 < n && is_hex_digit(line[i + 1]))) {
      const size_t s = i;
      i = scan_nasm_number(line, s);
      push(s, i - s, TokenKind::Number);
      continue;
    }

    // Identifiers: global labels (foo:), directives, size specifiers, mnemonics, registers.
    if (is_nasm_ident_start(c)) {
      const size_t s = i++;
      while (i < n && is_nasm_ident_char(line[i])) ++i;
      const std::string_view w = line.substr(s, i - s);
      if (i < n && line[i] == ':') {
        push(s, w.size(), TokenKind::Function);
        continue;
      }
      const std::string low = to_ascii_lower(w);
      if (is_nasm_mnemonic(low)) {
        push(s, w.size(), TokenKind::Keyword);
      } else if (is_nasm_register(low)) {
        push(s, w.size(), TokenKind::Register);
      } else if (in_sorted(kNasmDirectives, low)) {
        push(s, w.size(), TokenKind::Preprocessor);
      } else if (in_sorted(kNasmTypesAndSizes, low)) {
        push(s, w.size(), TokenKind::Type);
      }
      continue;
    }

    if (std::string_view("+-*/=<>!&|^~:?$[]").find(c) != std::string_view::npos) {
      push(i, 1, TokenKind::Operator);
    }
    ++i;
  }
}

}  // namespace gridlock::services::editor::detail
