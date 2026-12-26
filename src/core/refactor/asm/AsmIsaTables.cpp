/**
 * @file AsmIsaTables.cpp
 * @brief Register alias equivalence tables, conservative instruction side effects,
 *        branch inversion mappings, and SysV AMD64 / AAPCS64 / AAPCS32 ABI profiles.
 */

#include "AsmIsaTables.hpp"

#include <algorithm>
#include <array>
#include <charconv>

namespace gridlock::core::refactor::asm_engine {

namespace {

[[nodiscard]] std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

[[nodiscard]] bool isX86Dialect(AsmDialect d) noexcept {
  return d == AsmDialect::X86NasmMasm || d == AsmDialect::X86Gas;
}

// Canonical x86-64 register IDs:
// 0..15: rax, rbx, rcx, rdx, rsi, rdi, rbp, rsp, r8..r15
// 16: rip, 17..48: xmm0..xmm31, 49..56: st0..st7
constexpr CanonRegId kX86Rax = 0, kX86Rbx = 1, kX86Rcx = 2, kX86Rdx = 3;
constexpr CanonRegId kX86Rsi = 4, kX86Rdi = 5, kX86Rbp = 6, kX86Rsp = 7;
constexpr CanonRegId kX86R8 = 8, kX86R9 = 9, kX86R10 = 10, kX86R11 = 11;
constexpr CanonRegId kX86R12 = 12, kX86R13 = 13, kX86R14 = 14, kX86R15 = 15;
constexpr CanonRegId kX86Rip = 16;
constexpr CanonRegId kX86XmmBase = 17;

// Canonical AArch64 register IDs:
// 0..30: x0..x30, 31: sp, 32: xzr, 33..64: v0..v31
constexpr CanonRegId kA64Sp = 31, kA64Xzr = 32, kA64VBase = 33;

// Canonical ARM32 register IDs:
// 0..15: r0..r15 (sp=13, lr=14, pc=15), 16..47: s0..s31
constexpr CanonRegId kArmSp = 13, kArmLr = 14, kArmPc = 15;

[[nodiscard]] bool isX86CondJump(std::string_view low) noexcept {
  static constexpr std::array<std::string_view, 30> kJcc = {
      "ja",  "jae", "jb",  "jbe", "jc",  "je",  "jg",  "jge", "jl",  "jle",
      "jna", "jnae", "jnb", "jnbe", "jnc", "jne", "jng", "jnge", "jnl", "jnle",
      "jno", "jnp", "jns", "jnz", "jo",  "jp",  "jpe", "jpo", "js",  "jz",
  };
  return std::binary_search(kJcc.begin(), kJcc.end(), low);
}

[[nodiscard]] bool isKnownX86Alu(std::string_view base) noexcept {
  static constexpr std::array<std::string_view, 25> kAlu = {
      "adc", "add", "and", "bsf", "bsr", "bt",  "btc", "btr", "bts",
      "dec", "imul", "inc", "neg", "or",  "rcl", "rcr", "rol", "ror",
      "sal", "sar", "sbb", "shl", "shr", "sub", "xor",
  };
  return std::binary_search(kAlu.begin(), kAlu.end(), base);
}

[[nodiscard]] bool isKnownX86PureMove(std::string_view base) noexcept {
  return base == "mov" || base == "movabs" || base == "movzx" || base == "movsx" ||
         base == "movsxd" || base == "movzb" || base == "movzw" || base == "movsb" ||
         base == "movsw" || base == "movsl" || base == "lea" || base == "not" ||
         base == "bswap" || base == "movaps" || base == "movups" || base == "movapd" ||
         base == "movupd" || base == "movdqa" || base == "movdqu" || base == "movss" ||
         base == "movsd" || base == "movd" || base == "movq" || base == "vmovaps" ||
         base == "vmovups" || base == "vmovdqa" || base == "vmovdqu";
}

[[nodiscard]] bool isArm32CondBranch(std::string_view low) noexcept {
  static constexpr std::array<std::string_view, 18> kArmB = {
      "bcc", "bcs", "beq", "bge", "bgt", "bhi", "bhs", "ble", "blo",
      "bls", "blt", "bmi", "bne", "bpl", "bvc", "bvs", "cbnz", "cbz",
  };
  return std::binary_search(kArmB.begin(), kArmB.end(), low);
}

void addOperandReadRegs(const AsmOperand& op, AsmDialect dialect, InstrEffect& eff, CanonRegId spId) {
  if (op.kind == AsmOperandKind::Register) {
    if (const auto r = lookupRegister(op.regName, dialect)) {
      if (!(dialect == AsmDialect::AArch64Gas && r->canonId == kA64Xzr)) eff.readRegs.set(r->canonId);
      if (r->canonId == spId) eff.touchesStackPointer = true;
    }
  } else if (op.kind == AsmOperandKind::Memory) {
    if (!op.memBaseReg.empty()) {
      if (const auto r = lookupRegister(op.memBaseReg, dialect)) {
        eff.readRegs.set(r->canonId);
        if (r->canonId == spId) {
          eff.usesStackRelativeMem = true;
          eff.touchesStackPointer = true;
        }
        if (op.hasPreIndexWriteback || op.hasPostIndexWriteback) {
          eff.writeRegs.set(r->canonId);
          if (r->canonId == spId) eff.touchesStackPointer = true;
        }
      }
    }
    if (!op.memIndexReg.empty()) {
      if (const auto r = lookupRegister(op.memIndexReg, dialect)) {
        eff.readRegs.set(r->canonId);
        if (r->canonId == spId) eff.usesStackRelativeMem = true;
      }
    }
  } else if (op.kind == AsmOperandKind::RegList) {
    for (const std::string& rn : op.regListRegs) {
      if (const auto r = lookupRegister(rn, dialect)) {
        eff.readRegs.set(r->canonId);
        if (r->canonId == spId) eff.touchesStackPointer = true;
      }
    }
  }
}

void addOperandWriteReg(const AsmOperand& op,
                        AsmDialect dialect,
                        bool alsoReadsDst,
                        InstrEffect& eff,
                        CanonRegId spId) {
  if (op.kind == AsmOperandKind::Register) {
    if (const auto r = lookupRegister(op.regName, dialect)) {
      if (dialect == AsmDialect::AArch64Gas && r->canonId == kA64Xzr) return;
      eff.writeRegs.set(r->canonId);
      // Partial x86 sub-register write (8-bit or 16-bit) preserves upper bits -> also reads canonical reg.
      const bool partialPreserve =
          isX86Dialect(dialect) &&
          (r->width == RegWidth::Bits8Low || r->width == RegWidth::Bits8High || r->width == RegWidth::Bits16);
      if (alsoReadsDst || partialPreserve) eff.readRegs.set(r->canonId);
      if (r->canonId == spId) eff.touchesStackPointer = true;
    }
  } else if (op.kind == AsmOperandKind::Memory) {
    // Writing to memory reads its address registers!
    addOperandReadRegs(op, dialect, eff, spId);
  }
}

}  // namespace

std::optional<RegInfo> lookupRegister(std::string_view name, AsmDialect dialect) {
  if (!name.empty() && name.front() == '%') name.remove_prefix(1);
  const std::string low = asciiLower(name);
  if (low.empty()) return std::nullopt;

  if (isX86Dialect(dialect)) {
    struct X86Entry { std::string_view n; CanonRegId id; RegWidth w; bool spec; };
    static constexpr std::array<X86Entry, 44> kTable = {{
        {"rax", kX86Rax, RegWidth::Bits64, false}, {"eax", kX86Rax, RegWidth::Bits32, false},
        {"ax", kX86Rax, RegWidth::Bits16, false},  {"al", kX86Rax, RegWidth::Bits8Low, false},
        {"ah", kX86Rax, RegWidth::Bits8High, false},
        {"rbx", kX86Rbx, RegWidth::Bits64, false}, {"ebx", kX86Rbx, RegWidth::Bits32, false},
        {"bx", kX86Rbx, RegWidth::Bits16, false},  {"bl", kX86Rbx, RegWidth::Bits8Low, false},
        {"bh", kX86Rbx, RegWidth::Bits8High, false},
        {"rcx", kX86Rcx, RegWidth::Bits64, false}, {"ecx", kX86Rcx, RegWidth::Bits32, false},
        {"cx", kX86Rcx, RegWidth::Bits16, false},  {"cl", kX86Rcx, RegWidth::Bits8Low, false},
        {"ch", kX86Rcx, RegWidth::Bits8High, false},
        {"rdx", kX86Rdx, RegWidth::Bits64, false}, {"edx", kX86Rdx, RegWidth::Bits32, false},
        {"dx", kX86Rdx, RegWidth::Bits16, false},  {"dl", kX86Rdx, RegWidth::Bits8Low, false},
        {"dh", kX86Rdx, RegWidth::Bits8High, false},
        {"rsi", kX86Rsi, RegWidth::Bits64, false}, {"esi", kX86Rsi, RegWidth::Bits32, false},
        {"si", kX86Rsi, RegWidth::Bits16, false},  {"sil", kX86Rsi, RegWidth::Bits8Low, false},
        {"rdi", kX86Rdi, RegWidth::Bits64, false}, {"edi", kX86Rdi, RegWidth::Bits32, false},
        {"di", kX86Rdi, RegWidth::Bits16, false},  {"dil", kX86Rdi, RegWidth::Bits8Low, false},
        {"rbp", kX86Rbp, RegWidth::Bits64, false}, {"ebp", kX86Rbp, RegWidth::Bits32, false},
        {"bp", kX86Rbp, RegWidth::Bits16, false},  {"bpl", kX86Rbp, RegWidth::Bits8Low, false},
        {"rsp", kX86Rsp, RegWidth::Bits64, true},  {"esp", kX86Rsp, RegWidth::Bits32, true},
        {"sp", kX86Rsp, RegWidth::Bits16, true},   {"spl", kX86Rsp, RegWidth::Bits8Low, true},
        {"rip", kX86Rip, RegWidth::Bits64, true},  {"eip", kX86Rip, RegWidth::Bits32, true},
        {"cs", 57, RegWidth::Special, true},       {"ds", 58, RegWidth::Special, true},
        {"es", 59, RegWidth::Special, true},       {"fs", 60, RegWidth::Special, true},
        {"gs", 61, RegWidth::Special, true},       {"ss", 62, RegWidth::Special, true},
    }};
    for (const auto& e : kTable) {
      if (e.n == low) {
        return RegInfo{e.id, e.w, false, e.spec, canonicalRegisterName(e.id, dialect)};
      }
    }
    if (low.size() >= 2 && low.size() <= 4 && low[0] == 'r') {
      RegWidth w = RegWidth::Bits64;
      std::string_view num = std::string_view(low).substr(1);
      if (!num.empty() && num.back() == 'd') { w = RegWidth::Bits32; num.remove_suffix(1); }
      else if (!num.empty() && num.back() == 'w') { w = RegWidth::Bits16; num.remove_suffix(1); }
      else if (!num.empty() && num.back() == 'b') { w = RegWidth::Bits8Low; num.remove_suffix(1); }
      int v = -1;
      const auto res = std::from_chars(num.data(), num.data() + num.size(), v);
      if (res.ec == std::errc{} && res.ptr == num.data() + num.size() && v >= 8 && v <= 15) {
        const auto id = static_cast<CanonRegId>(v);
        return RegInfo{id, w, false, false, canonicalRegisterName(id, dialect)};
      }
    }
    if (low.size() >= 4 && (low[0] == 'x' || low[0] == 'y' || low[0] == 'z') &&
        low[1] == 'm' && low[2] == 'm') {
      int v = -1;
      const auto res = std::from_chars(low.data() + 3, low.data() + low.size(), v);
      if (res.ec == std::errc{} && res.ptr == low.data() + low.size() && v >= 0 && v <= 31) {
        const RegWidth w = (low[0] == 'x') ? RegWidth::Bits128
                           : (low[0] == 'y') ? RegWidth::Bits256
                                             : RegWidth::Bits512;
        const auto id = static_cast<CanonRegId>(kX86XmmBase + v);
        return RegInfo{id, w, true, false, canonicalRegisterName(id, dialect)};
      }
    }
    return std::nullopt;
  }

  if (dialect == AsmDialect::AArch64Gas) {
    if (low == "sp") return RegInfo{kA64Sp, RegWidth::Bits64, false, true, "sp"};
    if (low == "wsp") return RegInfo{kA64Sp, RegWidth::Bits32, false, true, "sp"};
    if (low == "xzr") return RegInfo{kA64Xzr, RegWidth::Bits64, false, true, "xzr"};
    if (low == "wzr") return RegInfo{kA64Xzr, RegWidth::Bits32, false, true, "xzr"};
    if (low == "fp") return RegInfo{29, RegWidth::Bits64, false, false, "x29"};
    if (low == "lr") return RegInfo{30, RegWidth::Bits64, false, true, "x30"};
    if ((low.size() == 2 || low.size() == 3) && (low[0] == 'x' || low[0] == 'w')) {
      int v = -1;
      const auto res = std::from_chars(low.data() + 1, low.data() + low.size(), v);
      if (res.ec == std::errc{} && res.ptr == low.data() + low.size() && v >= 0 && v <= 30) {
        const auto id = static_cast<CanonRegId>(v);
        return RegInfo{id, low[0] == 'x' ? RegWidth::Bits64 : RegWidth::Bits32,
                       false, id == 30, canonicalRegisterName(id, dialect)};
      }
    }
    if ((low.size() == 2 || low.size() == 3) &&
        (low[0] == 'v' || low[0] == 'q' || low[0] == 'd' || low[0] == 's' ||
         low[0] == 'h' || low[0] == 'b')) {
      int v = -1;
      const auto res = std::from_chars(low.data() + 1, low.data() + low.size(), v);
      if (res.ec == std::errc{} && res.ptr == low.data() + low.size() && v >= 0 && v <= 31) {
        const auto id = static_cast<CanonRegId>(kA64VBase + v);
        const RegWidth w = (low[0] == 'q' || low[0] == 'v') ? RegWidth::Bits128
                           : (low[0] == 'd') ? RegWidth::Bits64
                           : (low[0] == 's') ? RegWidth::Bits32
                           : (low[0] == 'h') ? RegWidth::Bits16
                                             : RegWidth::Bits8Low;
        return RegInfo{id, w, true, false, canonicalRegisterName(id, dialect)};
      }
    }
    return std::nullopt;
  }

  if (dialect == AsmDialect::Arm32Gas) {
    if (low == "sb") return RegInfo{9, RegWidth::Bits32, false, false, "r9"};
    if (low == "sl") return RegInfo{10, RegWidth::Bits32, false, false, "r10"};
    if (low == "fp") return RegInfo{11, RegWidth::Bits32, false, false, "r11"};
    if (low == "ip") return RegInfo{12, RegWidth::Bits32, false, false, "r12"};
    if (low == "sp") return RegInfo{kArmSp, RegWidth::Bits32, false, true, "sp"};
    if (low == "lr") return RegInfo{kArmLr, RegWidth::Bits32, false, true, "lr"};
    if (low == "pc") return RegInfo{kArmPc, RegWidth::Bits32, false, true, "pc"};
    if ((low.size() == 2 || low.size() == 3) && low[0] == 'r') {
      int v = -1;
      const auto res = std::from_chars(low.data() + 1, low.data() + low.size(), v);
      if (res.ec == std::errc{} && res.ptr == low.data() + low.size() && v >= 0 && v <= 15) {
        const auto id = static_cast<CanonRegId>(v);
        return RegInfo{id, RegWidth::Bits32, false, v >= 13, canonicalRegisterName(id, dialect)};
      }
    }
    return std::nullopt;
  }

  return std::nullopt;
}

std::string canonicalRegisterName(CanonRegId id, AsmDialect dialect) {
  if (isX86Dialect(dialect)) {
    static constexpr std::array<std::string_view, 17> kGpr = {
        "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp",
        "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15", "rip",
    };
    if (id < kGpr.size()) return std::string(kGpr[id]);
    if (id >= kX86XmmBase && id < kX86XmmBase + 32) {
      return "xmm" + std::to_string(id - kX86XmmBase);
    }
    return "reg" + std::to_string(id);
  }
  if (dialect == AsmDialect::AArch64Gas) {
    if (id <= 30) return "x" + std::to_string(id);
    if (id == kA64Sp) return "sp";
    if (id == kA64Xzr) return "xzr";
    if (id >= kA64VBase && id < kA64VBase + 32) return "v" + std::to_string(id - kA64VBase);
    return "reg" + std::to_string(id);
  }
  if (dialect == AsmDialect::Arm32Gas) {
    if (id == kArmSp) return "sp";
    if (id == kArmLr) return "lr";
    if (id == kArmPc) return "pc";
    if (id <= 15) return "r" + std::to_string(id);
    return "reg" + std::to_string(id);
  }
  return "reg" + std::to_string(id);
}

std::optional<std::string> registerNameForWidth(CanonRegId id, RegWidth width, AsmDialect dialect) {
  if (isX86Dialect(dialect)) {
    if (id <= 7) {
      static constexpr std::array<std::string_view, 8> k64 = {"rax","rbx","rcx","rdx","rsi","rdi","rbp","rsp"};
      static constexpr std::array<std::string_view, 8> k32 = {"eax","ebx","ecx","edx","esi","edi","ebp","esp"};
      static constexpr std::array<std::string_view, 8> k16 = {"ax","bx","cx","dx","si","di","bp","sp"};
      static constexpr std::array<std::string_view, 8> k8l = {"al","bl","cl","dl","sil","dil","bpl","spl"};
      static constexpr std::array<std::string_view, 4> k8h = {"ah","bh","ch","dh"};
      if (width == RegWidth::Bits64) return std::string(k64[id]);
      if (width == RegWidth::Bits32) return std::string(k32[id]);
      if (width == RegWidth::Bits16) return std::string(k16[id]);
      if (width == RegWidth::Bits8Low) return std::string(k8l[id]);
      if (width == RegWidth::Bits8High && id < 4) return std::string(k8h[id]);
      return std::nullopt;
    }
    if (id >= 8 && id <= 15) {
      const std::string base = "r" + std::to_string(id);
      if (width == RegWidth::Bits64) return base;
      if (width == RegWidth::Bits32) return base + "d";
      if (width == RegWidth::Bits16) return base + "w";
      if (width == RegWidth::Bits8Low) return base + "b";
      return std::nullopt;  // r8..r15 have no high-8-bit sub-register!
    }
    if (id >= kX86XmmBase && id < kX86XmmBase + 32) {
      const std::string idx = std::to_string(id - kX86XmmBase);
      if (width == RegWidth::Bits128) return "xmm" + idx;
      if (width == RegWidth::Bits256) return "ymm" + idx;
      if (width == RegWidth::Bits512) return "zmm" + idx;
      return std::nullopt;
    }
    return std::nullopt;
  }
  if (dialect == AsmDialect::AArch64Gas) {
    if (id <= 30) {
      if (width == RegWidth::Bits64) return "x" + std::to_string(id);
      if (width == RegWidth::Bits32) return "w" + std::to_string(id);
      return std::nullopt;
    }
    if (id >= kA64VBase && id < kA64VBase + 32) {
      const std::string idx = std::to_string(id - kA64VBase);
      if (width == RegWidth::Bits128) return "q" + idx;
      if (width == RegWidth::Bits64) return "d" + idx;
      if (width == RegWidth::Bits32) return "s" + idx;
      if (width == RegWidth::Bits16) return "h" + idx;
      if (width == RegWidth::Bits8Low) return "b" + idx;
    }
    return std::nullopt;
  }
  if (dialect == AsmDialect::Arm32Gas) {
    if (id <= 12 && width == RegWidth::Bits32) return "r" + std::to_string(id);
    return std::nullopt;
  }
  return std::nullopt;
}

std::vector<std::string> formatRegisterSet(const RegBitSet& set, AsmDialect dialect) {
  std::vector<std::string> out;
  for (CanonRegId id = 0; id < 128u; ++id) {
    if (set.test(id)) out.push_back(canonicalRegisterName(id, dialect));
  }
  return out;
}

AsmAbiProfile abiProfileFor(AsmDialect dialect) {
  AsmAbiProfile p;
  if (isX86Dialect(dialect)) {
    p.name = "System V AMD64";
    for (CanonRegId r : {kX86Rbx, kX86Rbp, kX86Rsp, kX86R12, kX86R13, kX86R14, kX86R15}) {
      p.calleeSaved.set(r);
    }
    for (CanonRegId r : {kX86Rax, kX86Rcx, kX86Rdx, kX86Rsi, kX86Rdi, kX86R8, kX86R9, kX86R10, kX86R11}) {
      p.callerSaved.set(r);
    }
    for (CanonRegId r : {kX86Rdi, kX86Rsi, kX86Rdx, kX86Rcx, kX86R8, kX86R9}) p.argRegs.set(r);
    p.returnRegs.set(kX86Rax);
    p.returnRegs.set(kX86Rdx);
    p.stackPointer = kX86Rsp;
    p.framePointer = kX86Rbp;
    p.stackAlignBytes = 16;
    p.redZoneBytes = 128;
    return p;
  }
  if (dialect == AsmDialect::AArch64Gas) {
    p.name = "AAPCS64";
    for (CanonRegId r = 19; r <= 30; ++r) p.calleeSaved.set(r);
    p.calleeSaved.set(kA64Sp);
    for (CanonRegId r = 0; r <= 17; ++r) p.callerSaved.set(r);
    for (CanonRegId r = 0; r <= 7; ++r) p.argRegs.set(r);
    p.returnRegs.set(0);
    p.returnRegs.set(1);
    p.platformReserved.set(18);
    p.stackPointer = kA64Sp;
    p.framePointer = 29;
    p.linkRegister = 30;
    p.stackAlignBytes = 16;
    p.redZoneBytes = 0;
    return p;
  }
  if (dialect == AsmDialect::Arm32Gas) {
    p.name = "AAPCS32";
    for (CanonRegId r : {CanonRegId{4}, CanonRegId{5}, CanonRegId{6}, CanonRegId{7},
                         CanonRegId{8}, CanonRegId{10}, CanonRegId{11}, kArmSp}) {
      p.calleeSaved.set(r);
    }
    for (CanonRegId r : {CanonRegId{0}, CanonRegId{1}, CanonRegId{2}, CanonRegId{3},
                         CanonRegId{12}, kArmLr}) {
      p.callerSaved.set(r);
    }
    for (CanonRegId r = 0; r <= 3; ++r) p.argRegs.set(r);
    p.returnRegs.set(0);
    p.returnRegs.set(1);
    p.platformReserved.set(9);
    p.stackPointer = kArmSp;
    p.framePointer = 11;
    p.linkRegister = kArmLr;
    p.stackAlignBytes = 8;
    p.redZoneBytes = 0;
    return p;
  }
  return p;
}

std::optional<std::string> invertBranchMnemonic(std::string_view mnemonic, AsmDialect dialect) {
  const std::string low = asciiLower(mnemonic);
  struct Pair { std::string_view a; std::string_view b; };

  if (isX86Dialect(dialect)) {
    static constexpr std::array<Pair, 16> kX86Pairs = {{
        {"je", "jne"}, {"jz", "jnz"}, {"jl", "jge"}, {"jle", "jg"},
        {"jb", "jae"}, {"jbe", "ja"}, {"js", "jns"}, {"jo", "jno"},
        {"jc", "jnc"}, {"jp", "jnp"}, {"jpe", "jpo"}, {"jna", "ja"},
        {"jnae", "jae"}, {"jnb", "jb"}, {"jnbe", "jbe"}, {"jng", "jg"},
    }};
    for (const auto& p : kX86Pairs) {
      if (low == p.a) return std::string(p.b);
      if (low == p.b) return std::string(p.a);
    }
    if (low == "jnge") return std::string("jge");
    if (low == "jnl") return std::string("jl");
    if (low == "jnle") return std::string("jle");
    return std::nullopt;
  }

  if (dialect == AsmDialect::AArch64Gas) {
    static constexpr std::array<Pair, 10> kA64Pairs = {{
        {"b.eq", "b.ne"}, {"b.lt", "b.ge"}, {"b.le", "b.gt"}, {"b.lo", "b.hs"},
        {"b.cc", "b.cs"}, {"b.ls", "b.hi"}, {"b.mi", "b.pl"}, {"b.vs", "b.vc"},
        {"cbz", "cbnz"}, {"tbz", "tbnz"},
    }};
    for (const auto& p : kA64Pairs) {
      if (low == p.a) return std::string(p.b);
      if (low == p.b) return std::string(p.a);
    }
    return std::nullopt;
  }

  if (dialect == AsmDialect::Arm32Gas) {
    static constexpr std::array<Pair, 9> kArmPairs = {{
        {"beq", "bne"}, {"blt", "bge"}, {"ble", "bgt"}, {"blo", "bhs"},
        {"bcc", "bcs"}, {"bls", "bhi"}, {"bmi", "bpl"}, {"bvs", "bvc"},
        {"cbz", "cbnz"},
    }};
    for (const auto& p : kArmPairs) {
      if (low == p.a) return std::string(p.b);
      if (low == p.b) return std::string(p.a);
    }
    return std::nullopt;
  }
  return std::nullopt;
}

InstrEffect analyzeInstructionEffect(const AsmInstruction& ins, AsmDialect dialect) {
  InstrEffect eff;
  const AsmAbiProfile abi = abiProfileFor(dialect);
  const std::string low = asciiLower(ins.mnemonic);
  const std::string base = ins.baseMnemonic.empty() ? low : asciiLower(ins.baseMnemonic);

  auto recordBranchTarget = [&](const AsmOperand& op) {
    if (op.isNumericBranchTarget) {
      eff.hasNumericBranchTarget = true;
      eff.numericTargetId = op.numericTargetId;
      eff.numericTargetForward = op.numericForward;
    } else if (!op.symbolName.empty()) {
      eff.directBranchTarget = op.symbolName;
    } else if (op.kind == AsmOperandKind::Register || op.kind == AsmOperandKind::Memory) {
      eff.isIndirectBranch = true;
    }
  };

  if (isX86Dialect(dialect)) {
    const bool isAtt = (ins.syntaxMode == AsmSyntaxMode::GasAtt);

    if (base == "nop" || base == "endbr64" || base == "endbr32" || base == "pause" || base == "ud2") {
      return eff;
    }
    if (base == "ret" || low == "retq" || low == "retl" || low == "iretq") {
      eff.isReturn = true;
      eff.readRegs.set(kX86Rsp);
      eff.writeRegs.set(kX86Rsp);
      eff.fixedRegs.set(kX86Rsp);
      eff.touchesStackPointer = true;
      return eff;
    }
    if (base == "call") {
      eff.isCall = true;
      eff.readRegs = eff.readRegs | abi.argRegs;
      eff.readRegs.set(kX86Rsp);
      eff.writeRegs = eff.writeRegs | abi.callerSaved;
      eff.writeRegs.set(kX86Rsp);
      eff.fixedRegs = abi.argRegs | abi.returnRegs;
      eff.fixedRegs.set(kX86Rsp);
      eff.flagEffects = FlagEffectBits::WritesFlags | FlagEffectBits::HasFixedRegs;
      eff.touchesStackPointer = true;
      if (!ins.operands.empty()) addOperandReadRegs(ins.operands[0], dialect, eff, kX86Rsp);
      return eff;
    }
    if (base == "jmp") {
      eff.isUncondBranch = true;
      if (!ins.operands.empty()) {
        recordBranchTarget(ins.operands[0]);
        addOperandReadRegs(ins.operands[0], dialect, eff, kX86Rsp);
      }
      return eff;
    }
    if (isX86CondJump(low)) {
      eff.isCondBranch = true;
      eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (!ins.operands.empty()) recordBranchTarget(ins.operands[0]);
      return eff;
    }
    if (low == "syscall" || low == "sysenter") {
      for (CanonRegId r : {kX86Rax, kX86Rdi, kX86Rsi, kX86Rdx, kX86R10, kX86R8, kX86R9}) {
        eff.readRegs.set(r);
        eff.fixedRegs.set(r);
      }
      for (CanonRegId r : {kX86Rax, kX86Rcx, kX86R11}) {
        eff.writeRegs.set(r);
        eff.fixedRegs.set(r);
      }
      eff.flagEffects = FlagEffectBits::WritesFlags | FlagEffectBits::HasFixedRegs;
      return eff;
    }
    if (low == "cpuid") {
      for (CanonRegId r : {kX86Rax, kX86Rbx, kX86Rcx, kX86Rdx}) {
        eff.readRegs.set(r);
        eff.writeRegs.set(r);
        eff.fixedRegs.set(r);
      }
      eff.flagEffects = FlagEffectBits::HasFixedRegs;
      return eff;
    }
    if (low.starts_with("rep") || low.starts_with("movs") || low.starts_with("stos") ||
        low.starts_with("scas") || low.starts_with("cmps") || low.starts_with("lods")) {
      for (CanonRegId r : {kX86Rax, kX86Rcx, kX86Rsi, kX86Rdi}) {
        eff.readRegs.set(r);
        eff.writeRegs.set(r);
        eff.fixedRegs.set(r);
      }
      eff.flagEffects = FlagEffectBits::MayReadWriteFlags | FlagEffectBits::HasFixedRegs;
      return eff;
    }
    if (base == "div" || base == "idiv" || (base == "mul" && ins.operands.size() == 1)) {
      eff.readRegs.set(kX86Rax);
      eff.readRegs.set(kX86Rdx);
      eff.writeRegs.set(kX86Rax);
      eff.writeRegs.set(kX86Rdx);
      eff.fixedRegs.set(kX86Rax);
      eff.fixedRegs.set(kX86Rdx);
      eff.flagEffects = FlagEffectBits::WritesFlags | FlagEffectBits::HasFixedRegs;
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kX86Rsp);
      return eff;
    }
    if (low == "cdq" || low == "cqo" || low == "cqto" || low == "cltd" || low == "cdqe" || low == "cltq") {
      eff.readRegs.set(kX86Rax);
      eff.writeRegs.set(kX86Rax);
      eff.writeRegs.set(kX86Rdx);
      eff.fixedRegs.set(kX86Rax);
      eff.fixedRegs.set(kX86Rdx);
      eff.flagEffects = FlagEffectBits::HasFixedRegs;
      return eff;
    }
    if (base == "push") {
      eff.readRegs.set(kX86Rsp);
      eff.writeRegs.set(kX86Rsp);
      eff.fixedRegs.set(kX86Rsp);
      eff.touchesStackPointer = true;
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kX86Rsp);
      return eff;
    }
    if (base == "pop") {
      eff.readRegs.set(kX86Rsp);
      eff.writeRegs.set(kX86Rsp);
      eff.fixedRegs.set(kX86Rsp);
      eff.touchesStackPointer = true;
      if (!ins.operands.empty()) addOperandWriteReg(ins.operands[0], dialect, false, eff, kX86Rsp);
      return eff;
    }
    if (low == "leave") {
      eff.readRegs.set(kX86Rbp);
      eff.writeRegs.set(kX86Rsp);
      eff.writeRegs.set(kX86Rbp);
      eff.fixedRegs.set(kX86Rsp);
      eff.fixedRegs.set(kX86Rbp);
      eff.touchesStackPointer = true;
      return eff;
    }
    if (base == "cmp" || base == "test") {
      eff.flagEffects = FlagEffectBits::WritesFlags;
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kX86Rsp);
      return eff;
    }
    if (low.starts_with("cmov") || low.starts_with("set")) {
      eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (ins.operands.size() == 1) {
        addOperandWriteReg(ins.operands[0], dialect, false, eff, kX86Rsp);
      } else if (ins.operands.size() >= 2) {
        const std::size_t dstIdx = isAtt ? (ins.operands.size() - 1) : 0;
        const std::size_t srcIdx = isAtt ? 0 : 1;
        addOperandReadRegs(ins.operands[srcIdx], dialect, eff, kX86Rsp);
        addOperandWriteReg(ins.operands[dstIdx], dialect, true, eff, kX86Rsp);
      }
      return eff;
    }
    if (base == "xchg" && ins.operands.size() == 2) {
      addOperandWriteReg(ins.operands[0], dialect, true, eff, kX86Rsp);
      addOperandWriteReg(ins.operands[1], dialect, true, eff, kX86Rsp);
      return eff;
    }
    if (isKnownX86PureMove(base)) {
      if (ins.operands.size() == 1) {
        addOperandWriteReg(ins.operands[0], dialect, true, eff, kX86Rsp);
      } else if (ins.operands.size() >= 2) {
        const std::size_t dstIdx = isAtt ? (ins.operands.size() - 1) : 0;
        for (std::size_t i = 0; i < ins.operands.size(); ++i) {
          if (i != dstIdx) addOperandReadRegs(ins.operands[i], dialect, eff, kX86Rsp);
        }
        addOperandWriteReg(ins.operands[dstIdx], dialect, false, eff, kX86Rsp);
      }
      return eff;
    }
    if (isKnownX86Alu(base)) {
      eff.flagEffects = FlagEffectBits::WritesFlags;
      if (base == "adc" || base == "sbb" || base == "rcl" || base == "rcr") {
        eff.flagEffects |= FlagEffectBits::ReadsFlags;
      }
      if (ins.operands.size() == 1) {
        addOperandWriteReg(ins.operands[0], dialect, true, eff, kX86Rsp);
      } else if (ins.operands.size() >= 2) {
        const std::size_t dstIdx = isAtt ? (ins.operands.size() - 1) : 0;
        const std::size_t srcIdx = isAtt ? 0 : 1;
        // Shift by `%cl`/`cl` constrains `rcx` as a fixed register!
        if ((base == "shl" || base == "shr" || base == "sal" || base == "sar" ||
             base == "rol" || base == "ror") &&
            ins.operands[srcIdx].kind == AsmOperandKind::Register &&
            asciiLower(ins.operands[srcIdx].regName) == "cl") {
          eff.fixedRegs.set(kX86Rcx);
          eff.flagEffects |= FlagEffectBits::HasFixedRegs;
        }
        // Self-zeroing idiom `xor eax, eax` / `sub rax, rax` does not read previous value.
        bool isSelfZero = false;
        if ((base == "xor" || base == "sub") && ins.operands.size() == 2 &&
            ins.operands[0].kind == AsmOperandKind::Register &&
            ins.operands[1].kind == AsmOperandKind::Register &&
            asciiLower(ins.operands[0].regName) == asciiLower(ins.operands[1].regName)) {
          if (const auto r = lookupRegister(ins.operands[0].regName, dialect)) {
            if (r->width == RegWidth::Bits32 || r->width == RegWidth::Bits64) isSelfZero = true;
          }
        }
        if (isSelfZero) {
          addOperandWriteReg(ins.operands[dstIdx], dialect, false, eff, kX86Rsp);
        } else {
          for (std::size_t i = 0; i < ins.operands.size(); ++i) {
            if (i != dstIdx) addOperandReadRegs(ins.operands[i], dialect, eff, kX86Rsp);
          }
          addOperandWriteReg(ins.operands[dstIdx], dialect, ins.operands.size() == 2, eff, kX86Rsp);
        }
      }
      return eff;
    }

    // Unknown/exotic x86 opcode: conservative!
    eff.isUnknownOpcode = true;
    eff.flagEffects = FlagEffectBits::MayReadWriteFlags | FlagEffectBits::MayClobberUnknown;
    for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kX86Rsp);
    return eff;
  }

  if (dialect == AsmDialect::AArch64Gas) {
    if (low == "nop" || low == "hint" || low == "dmb" || low == "dsb" || low == "isb") return eff;
    if (low == "ret") {
      eff.isReturn = true;
      eff.readRegs.set(30);
      eff.fixedRegs.set(30);
      eff.touchesLinkRegister = true;
      return eff;
    }
    if (low == "bl" || low == "blr") {
      eff.isCall = true;
      eff.readRegs = eff.readRegs | abi.argRegs;
      eff.writeRegs = eff.writeRegs | abi.callerSaved;
      eff.writeRegs.set(30);
      eff.fixedRegs = abi.argRegs | abi.returnRegs;
      eff.fixedRegs.set(30);
      eff.flagEffects = FlagEffectBits::WritesFlags | FlagEffectBits::HasFixedRegs;
      eff.touchesLinkRegister = true;
      if (!ins.operands.empty()) addOperandReadRegs(ins.operands[0], dialect, eff, kA64Sp);
      return eff;
    }
    if (low == "svc") {
      for (CanonRegId r = 0; r <= 8; ++r) {
        eff.readRegs.set(r);
        eff.writeRegs.set(r);
        eff.fixedRegs.set(r);
      }
      eff.flagEffects = FlagEffectBits::HasFixedRegs;
      return eff;
    }
    if (low == "b" || low == "br") {
      eff.isUncondBranch = true;
      if (!ins.operands.empty()) {
        recordBranchTarget(ins.operands[0]);
        addOperandReadRegs(ins.operands[0], dialect, eff, kA64Sp);
      }
      return eff;
    }
    if (low.starts_with("b.") || low == "cbz" || low == "cbnz" || low == "tbz" || low == "tbnz") {
      eff.isCondBranch = true;
      if (low.starts_with("b.")) eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (!ins.operands.empty()) {
        recordBranchTarget(ins.operands.back());
        for (std::size_t i = 0; i + 1 < ins.operands.size(); ++i) {
          addOperandReadRegs(ins.operands[i], dialect, eff, kA64Sp);
        }
      }
      return eff;
    }
    if (low == "cmp" || low == "cmn" || low == "tst") {
      eff.flagEffects = FlagEffectBits::WritesFlags;
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kA64Sp);
      return eff;
    }
    if (low == "str" || low == "strb" || low == "strh" || low == "strw" || low == "stp" || low == "stur") {
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kA64Sp);
      return eff;
    }
    if (low == "ldp" && ins.operands.size() >= 3) {
      addOperandWriteReg(ins.operands[0], dialect, false, eff, kA64Sp);
      addOperandWriteReg(ins.operands[1], dialect, false, eff, kA64Sp);
      for (std::size_t i = 2; i < ins.operands.size(); ++i) addOperandReadRegs(ins.operands[i], dialect, eff, kA64Sp);
      return eff;
    }
    if (low == "csel" || low == "cset" || low == "csinc" || low == "csinv" || low == "csneg" ||
        low == "cinc" || low == "cinv" || low == "cneg" || low == "ccmp") {
      eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (!ins.operands.empty()) {
        addOperandWriteReg(ins.operands[0], dialect, false, eff, kA64Sp);
        for (std::size_t i = 1; i < ins.operands.size(); ++i) addOperandReadRegs(ins.operands[i], dialect, eff, kA64Sp);
      }
      return eff;
    }
    static constexpr std::array<std::string_view, 28> kA64Ops = {
        "add",  "adds", "adr",  "adrp", "and",  "ands", "asr",  "bic",  "bics", "eor",
        "ldr",  "ldrb", "ldrh", "ldrsb", "ldrsh", "ldrsw", "ldur", "lsl",  "lsr",  "madd",
        "mov",  "movk", "movn", "movz", "mul",  "orr",  "sub",  "subs",
    };
    if (std::binary_search(kA64Ops.begin(), kA64Ops.end(), std::string_view(low))) {
      if (ins.setsFlags) eff.flagEffects = FlagEffectBits::WritesFlags;
      if (!ins.operands.empty()) {
        addOperandWriteReg(ins.operands[0], dialect, low == "movk", eff, kA64Sp);
        for (std::size_t i = 1; i < ins.operands.size(); ++i) addOperandReadRegs(ins.operands[i], dialect, eff, kA64Sp);
      }
      return eff;
    }
    eff.isUnknownOpcode = true;
    eff.flagEffects = FlagEffectBits::MayReadWriteFlags | FlagEffectBits::MayClobberUnknown;
    for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kA64Sp);
    return eff;
  }

  if (dialect == AsmDialect::Arm32Gas) {
    if (low == "nop") return eff;
    if (low == "bx" && !ins.operands.empty() && asciiLower(ins.operands[0].regName) == "lr") {
      eff.isReturn = true;
      eff.readRegs.set(kArmLr);
      eff.fixedRegs.set(kArmLr);
      eff.touchesLinkRegister = true;
      return eff;
    }
    if (low == "bl" || low == "blx") {
      eff.isCall = true;
      eff.readRegs = eff.readRegs | abi.argRegs;
      eff.writeRegs = eff.writeRegs | abi.callerSaved;
      eff.writeRegs.set(kArmLr);
      eff.fixedRegs = abi.argRegs | abi.returnRegs;
      eff.fixedRegs.set(kArmLr);
      eff.flagEffects = FlagEffectBits::WritesFlags | FlagEffectBits::HasFixedRegs;
      eff.touchesLinkRegister = true;
      return eff;
    }
    if (low == "svc" || low == "swi") {
      for (CanonRegId r = 0; r <= 7; ++r) {
        eff.readRegs.set(r);
        eff.writeRegs.set(r);
        eff.fixedRegs.set(r);
      }
      eff.flagEffects = FlagEffectBits::HasFixedRegs;
      return eff;
    }
    if (low == "b" || low == "bx") {
      eff.isUncondBranch = true;
      if (!ins.operands.empty()) {
        recordBranchTarget(ins.operands[0]);
        addOperandReadRegs(ins.operands[0], dialect, eff, kArmSp);
      }
      return eff;
    }
    if (isArm32CondBranch(low)) {
      eff.isCondBranch = true;
      if (low != "cbz" && low != "cbnz") eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (!ins.operands.empty()) {
        recordBranchTarget(ins.operands.back());
        for (std::size_t i = 0; i + 1 < ins.operands.size(); ++i) {
          addOperandReadRegs(ins.operands[i], dialect, eff, kArmSp);
        }
      }
      return eff;
    }
    if (low == "push" || low == "stmfd") {
      eff.readRegs.set(kArmSp);
      eff.writeRegs.set(kArmSp);
      eff.fixedRegs.set(kArmSp);
      eff.touchesStackPointer = true;
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kArmSp);
      return eff;
    }
    if (low == "pop" || low == "ldmfd") {
      eff.readRegs.set(kArmSp);
      eff.writeRegs.set(kArmSp);
      eff.fixedRegs.set(kArmSp);
      eff.touchesStackPointer = true;
      for (const AsmOperand& op : ins.operands) {
        if (op.kind == AsmOperandKind::RegList) {
          for (const std::string& rn : op.regListRegs) {
            if (const auto r = lookupRegister(rn, dialect)) {
              eff.writeRegs.set(r->canonId);
              if (r->canonId == kArmPc) eff.isReturn = true;
            }
          }
        }
      }
      return eff;
    }
    if (low == "cmp" || low == "cmn" || low == "tst" || low == "teq") {
      eff.flagEffects = FlagEffectBits::WritesFlags;
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kArmSp);
      return eff;
    }
    if (low == "str" || low == "strb" || low == "strh") {
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kArmSp);
      return eff;
    }
    static constexpr std::array<std::string_view, 22> kArmOps = {
        "add",  "adds", "and",  "ands", "asr",  "bic",  "bics", "eor",  "eors", "ldr",  "ldrb",
        "ldrh", "lsl",  "lsr",  "mov",  "movs", "mul",  "mvn",  "orr",  "orrs", "sub",  "subs",
    };
    if (std::binary_search(kArmOps.begin(), kArmOps.end(), std::string_view(low))) {
      if (ins.setsFlags) eff.flagEffects = FlagEffectBits::WritesFlags;
      if (!ins.operands.empty()) {
        addOperandWriteReg(ins.operands[0], dialect, false, eff, kArmSp);
        for (std::size_t i = 1; i < ins.operands.size(); ++i) addOperandReadRegs(ins.operands[i], dialect, eff, kArmSp);
      }
      return eff;
    }
    eff.isUnknownOpcode = true;
    eff.flagEffects = FlagEffectBits::MayReadWriteFlags | FlagEffectBits::MayClobberUnknown;
    for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, dialect, eff, kArmSp);
    return eff;
  }

  eff.isUnknownOpcode = true;
  eff.flagEffects = FlagEffectBits::MayReadWriteFlags | FlagEffectBits::MayClobberUnknown;
  return eff;
}

bool isAsmReservedIdentifier(std::string_view word, AsmDialect dialect) {
  if (lookupRegister(word, dialect).has_value()) return true;
  const std::string low = asciiLower(word);
  if (invertBranchMnemonic(low, dialect).has_value()) return true;
  static constexpr std::array<std::string_view, 92> kReserved = {
      ".align",  ".arm",    ".asciz",  ".att_syntax", ".balign", ".bss",    ".byte",   ".data",
      ".endm",   ".equ",    ".extern", ".global",     ".globl",  ".hword",  ".include", ".intel_syntax",
      ".long",   ".macro",  ".p2align", ".quad",      ".rodata", ".section", ".set",   ".short",
      ".size",   ".space",  ".string", ".syntax",     ".text",   ".thumb",  ".type",   ".word",
      ".zero",   "add",     "addl",    "addq",        "adr",     "adrp",    "align",   "and",
      "b",       "bits",    "bl",      "blr",         "blx",     "br",      "bx",      "byte",
      "call",    "callq",   "cmp",     "cmpl",        "cmpq",    "cpuid",   "db",      "dd",
      "dec",     "default", "div",     "dq",          "dw",      "dword",   "equ",     "extern",
      "global",  "imul",    "inc",     "jmp",         "ldp",     "ldr",     "lea",     "leaq",
      "leave",   "mov",     "movl",    "movq",        "mul",     "nop",     "or",      "pop",
      "popq",    "push",    "pushq",   "qword",       "ret",     "retq",    "section", "stp",
      "str",     "sub",     "syscall", "xor",
  };
  return std::binary_search(kReserved.begin(), kReserved.end(), std::string_view(low)) ||
         low == "subq" || low == "subl" || low == "test" || low == "testq" || low == "xorq" ||
         low == "xorl" || low == "shl" || low == "shr" || low == "svc" || low == "resb" ||
         low == "resw" || low == "resd" || low == "resq" || low == "times" || low == "word" ||
         low == "segment";
}

}  // namespace gridlock::core::refactor::asm_engine
