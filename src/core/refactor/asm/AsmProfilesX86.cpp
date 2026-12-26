/**
 * @file AsmProfilesX86.cpp
 * @brief Concrete x86-64 `IAsmDialectProfile` implementations (`NasmX86Profile`, `GasX86Profile`)
 *        sharing System V AMD64 register aliases, branch tables, instruction effects, and ABI rules.
 */

#include "AsmDialectProfile.hpp"

#include <algorithm>
#include <array>
#include <charconv>

namespace gridlock::core::refactor::asm_engine::detail {

namespace {

constexpr CanonRegId kX86Rax = 0, kX86Rbx = 1, kX86Rcx = 2, kX86Rdx = 3;
constexpr CanonRegId kX86Rsi = 4, kX86Rdi = 5, kX86Rbp = 6, kX86Rsp = 7;
constexpr CanonRegId kX86R8 = 8, kX86R9 = 9, kX86R10 = 10, kX86R11 = 11;
constexpr CanonRegId kX86R12 = 12, kX86R13 = 13, kX86R14 = 14, kX86R15 = 15;
constexpr CanonRegId kX86Rip = 16;
constexpr CanonRegId kX86XmmBase = 17;
constexpr CanonRegId kX86StBase = 49;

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

class X86AsmProfileBase : public IAsmDialectProfile {
 public:
  [[nodiscard]] std::optional<RegInfo> lookupRegister(std::string_view name) const override {
    if (!name.empty() && name.front() == '%') name.remove_prefix(1);
    const std::string low = profileAsciiLower(name);
    if (low.empty()) return std::nullopt;

    struct X86Entry {
      std::string_view n;
      CanonRegId id;
      RegWidth w;
      bool spec;
    };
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
        return RegInfo{e.id, e.w, false, e.spec, canonicalRegisterName(e.id)};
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
        return RegInfo{id, w, false, false, canonicalRegisterName(id)};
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
        return RegInfo{id, w, true, false, canonicalRegisterName(id)};
      }
    }
    return std::nullopt;
  }

  [[nodiscard]] bool isKnownRegisterToken(std::string_view name) const override {
    if (lookupRegister(name).has_value()) return true;
    const std::string low = profileAsciiLower(name);
    return low.size() == 3 && low[0] == 's' && low[1] == 't' && low[2] >= '0' && low[2] <= '7';
  }

  [[nodiscard]] std::string canonicalRegisterName(CanonRegId id) const override {
    static constexpr std::array<std::string_view, 17> kGpr = {
        "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp",
        "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15", "rip",
    };
    if (id < kGpr.size()) return std::string(kGpr[id]);
    if (id >= kX86XmmBase && id < kX86XmmBase + 32) {
      return "xmm" + std::to_string(id - kX86XmmBase);
    }
    if (id >= kX86StBase && id < kX86StBase + 8) {
      return "st" + std::to_string(id - kX86StBase);
    }
    return "reg" + std::to_string(id);
  }

  [[nodiscard]] std::optional<std::string> registerNameForWidth(CanonRegId id,
                                                                RegWidth width) const override {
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
      return std::nullopt;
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

  [[nodiscard]] AsmAbiProfile abiProfile() const override {
    AsmAbiProfile p;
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

  [[nodiscard]] std::optional<std::string> invertBranchMnemonic(
      std::string_view mnemonic) const override {
    const std::string low = profileAsciiLower(mnemonic);
    struct Pair { std::string_view a; std::string_view b; };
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

  [[nodiscard]] InstrEffect analyzeInstructionEffect(const AsmInstruction& ins) const override {
    InstrEffect eff;
    const AsmAbiProfile abi = abiProfile();
    const std::string low = profileAsciiLower(ins.mnemonic);
    const std::string base = ins.baseMnemonic.empty() ? low : profileAsciiLower(ins.baseMnemonic);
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
      if (!ins.operands.empty()) addOperandReadRegs(ins.operands[0], *this, eff, kX86Rsp);
      return eff;
    }
    if (base == "jmp") {
      eff.isUncondBranch = true;
      if (!ins.operands.empty()) {
        recordBranchTarget(ins.operands[0], eff);
        addOperandReadRegs(ins.operands[0], *this, eff, kX86Rsp);
      }
      return eff;
    }
    if (isX86CondJump(low)) {
      eff.isCondBranch = true;
      eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (!ins.operands.empty()) recordBranchTarget(ins.operands[0], eff);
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
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kX86Rsp);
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
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kX86Rsp);
      return eff;
    }
    if (base == "pop") {
      eff.readRegs.set(kX86Rsp);
      eff.writeRegs.set(kX86Rsp);
      eff.fixedRegs.set(kX86Rsp);
      eff.touchesStackPointer = true;
      if (!ins.operands.empty()) addOperandWriteReg(ins.operands[0], *this, false, true, eff, kX86Rsp);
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
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kX86Rsp);
      return eff;
    }
    if (low.starts_with("cmov") || low.starts_with("set")) {
      eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (ins.operands.size() == 1) {
        addOperandWriteReg(ins.operands[0], *this, false, true, eff, kX86Rsp);
      } else if (ins.operands.size() >= 2) {
        const std::size_t dstIdx = isAtt ? (ins.operands.size() - 1) : 0;
        const std::size_t srcIdx = isAtt ? 0 : 1;
        addOperandReadRegs(ins.operands[srcIdx], *this, eff, kX86Rsp);
        addOperandWriteReg(ins.operands[dstIdx], *this, true, true, eff, kX86Rsp);
      }
      return eff;
    }
    if (base == "xchg" && ins.operands.size() == 2) {
      addOperandWriteReg(ins.operands[0], *this, true, true, eff, kX86Rsp);
      addOperandWriteReg(ins.operands[1], *this, true, true, eff, kX86Rsp);
      return eff;
    }
    if (isKnownX86PureMove(base)) {
      if (ins.operands.size() == 1) {
        addOperandWriteReg(ins.operands[0], *this, true, true, eff, kX86Rsp);
      } else if (ins.operands.size() >= 2) {
        const std::size_t dstIdx = isAtt ? (ins.operands.size() - 1) : 0;
        for (std::size_t i = 0; i < ins.operands.size(); ++i) {
          if (i != dstIdx) addOperandReadRegs(ins.operands[i], *this, eff, kX86Rsp);
        }
        addOperandWriteReg(ins.operands[dstIdx], *this, false, true, eff, kX86Rsp);
      }
      return eff;
    }
    if (isKnownX86Alu(base)) {
      eff.flagEffects = FlagEffectBits::WritesFlags;
      if (base == "adc" || base == "sbb" || base == "rcl" || base == "rcr") {
        eff.flagEffects |= FlagEffectBits::ReadsFlags;
      }
      if (ins.operands.size() == 1) {
        addOperandWriteReg(ins.operands[0], *this, true, true, eff, kX86Rsp);
      } else if (ins.operands.size() >= 2) {
        const std::size_t dstIdx = isAtt ? (ins.operands.size() - 1) : 0;
        const std::size_t srcIdx = isAtt ? 0 : 1;
        if ((base == "shl" || base == "shr" || base == "sal" || base == "sar" ||
             base == "rol" || base == "ror") &&
            ins.operands[srcIdx].kind == AsmOperandKind::Register &&
            profileAsciiLower(ins.operands[srcIdx].regName) == "cl") {
          eff.fixedRegs.set(kX86Rcx);
          eff.flagEffects |= FlagEffectBits::HasFixedRegs;
        }
        bool isSelfZero = false;
        if ((base == "xor" || base == "sub") && ins.operands.size() == 2 &&
            ins.operands[0].kind == AsmOperandKind::Register &&
            ins.operands[1].kind == AsmOperandKind::Register &&
            profileAsciiLower(ins.operands[0].regName) == profileAsciiLower(ins.operands[1].regName)) {
          if (const auto r = lookupRegister(ins.operands[0].regName)) {
            if (r->width == RegWidth::Bits32 || r->width == RegWidth::Bits64) isSelfZero = true;
          }
        }
        if (isSelfZero) {
          addOperandWriteReg(ins.operands[dstIdx], *this, false, true, eff, kX86Rsp);
        } else {
          for (std::size_t i = 0; i < ins.operands.size(); ++i) {
            if (i != dstIdx) addOperandReadRegs(ins.operands[i], *this, eff, kX86Rsp);
          }
          addOperandWriteReg(ins.operands[dstIdx], *this, ins.operands.size() == 2, true, eff, kX86Rsp);
        }
      }
      return eff;
    }

    eff.isUnknownOpcode = true;
    eff.flagEffects = FlagEffectBits::MayReadWriteFlags | FlagEffectBits::MayClobberUnknown;
    for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kX86Rsp);
    return eff;
  }

  [[nodiscard]] std::string formatCallInstruction(std::string_view target) const override {
    return "    call " + std::string(target);
  }

  [[nodiscard]] std::string formatRetInstruction(AsmSyntaxMode mode) const override {
    return (mode == AsmSyntaxMode::GasAtt) ? "    retq" : "    ret";
  }

  void appendExtractSubroutineWarnings(const std::string& routineName,
                                       std::string_view subName,
                                       bool routineHasCall,
                                       bool usesStackRelative,
                                       bool,
                                       std::vector<QString>& outWarnings) const override {
    if (!routineHasCall) {
      outWarnings.push_back(
          QStringLiteral("Inserting 'call' turns leaf routine '%1' into non-leaf: System V AMD64 128-byte red zone "
                         "and 16-byte rsp alignment must be verified.")
              .arg(QString::fromStdString(routineName)));
    }
    if (usesStackRelative) {
      outWarnings.push_back(
          QStringLiteral("Extracted block uses rsp-relative addressing; pushing the 8-byte return address shifts "
                         "rsp offsets inside '%1' by +8.")
              .arg(QString::fromUtf8(subName.data(), static_cast<qsizetype>(subName.size()))));
    }
  }

  [[nodiscard]] RegBitSet filterCalleeSavedForPrologue(RegBitSet clobbered) const override {
    const AsmAbiProfile abi = abiProfile();
    RegBitSet toSave = clobbered & abi.calleeSaved;
    toSave.clear(abi.stackPointer);
    return toSave;
  }

  [[nodiscard]] AsmPrologueEpilogueResult emitPrologueEpilogue(
      const std::vector<std::string>& saveRegs,
      bool routineHasCall,
      bool,
      AsmSyntaxMode mode,
      std::string_view eol) const override {
    AsmPrologueEpilogueResult res;
    const bool isAtt = (mode == AsmSyntaxMode::GasAtt);
    const bool needsAlignPad = routineHasCall && ((saveRegs.size() % 2u) == 0u);
    for (const std::string& reg : saveRegs) {
      res.prologue += isAtt ? ("    pushq %" + reg) : ("    push " + reg);
      res.prologue += std::string(eol);
    }
    if (needsAlignPad) {
      res.prologue += isAtt ? "    subq $8, %rsp" : "    sub rsp, 8";
      res.prologue += std::string(eol);
      res.epilogue += isAtt ? "    addq $8, %rsp" : "    add rsp, 8";
      res.epilogue += std::string(eol);
      res.warnings.push_back(
          QStringLiteral("Added 8-byte rsp alignment padding for System V AMD64 16-byte call alignment."));
    }
    for (auto it = saveRegs.rbegin(); it != saveRegs.rend(); ++it) {
      res.epilogue += isAtt ? ("    popq %" + *it) : ("    pop " + *it);
      res.epilogue += std::string(eol);
    }
    return res;
  }
};

class NasmX86Profile final : public X86AsmProfileBase {
 public:
  [[nodiscard]] AsmDialect dialect() const noexcept override { return AsmDialect::X86NasmMasm; }
  [[nodiscard]] std::string_view commentPrefix() const noexcept override { return ";"; }
  [[nodiscard]] bool supportsBlockComments() const noexcept override { return false; }
  [[nodiscard]] AsmSyntaxMode defaultSyntaxMode() const noexcept override {
    return AsmSyntaxMode::IntelNasm;
  }
  [[nodiscard]] bool isNasmStyle() const noexcept override { return true; }

  [[nodiscard]] AsmLexerOptions lexerOptions() const noexcept override {
    AsmLexerOptions opt;
    opt.supportsBlockComments = false;
    opt.semicolonLineComment = true;
    opt.slashSlashLineComment = false;
    opt.backtickStrings = true;
    opt.nasmPercentForms = true;
    opt.dollarLocationCounter = true;
    opt.gasNumericLabels = false;
    opt.dotStartsLocalLabel = true;
    opt.allowInternalDotInIdent = true;
    opt.allowDollarInIdent = true;
    opt.supportsCppPreprocessor = false;
    opt.semicolonStmtSeparator = false;
    return opt;
  }

  [[nodiscard]] bool isDataKeyword(std::string_view low,
                                   std::uint32_t& widthOut,
                                   bool& isStrOut,
                                   bool& isReserveOut) const noexcept override {
    widthOut = 0;
    isStrOut = false;
    isReserveOut = false;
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

  [[nodiscard]] std::uint32_t numericDataWidthBytes(std::string_view low) const noexcept override {
    if (low == "db") return 1;
    if (low == "dw") return 2;
    if (low == "dd") return 4;
    if (low == "dq") return 8;
    return 0;
  }

  [[nodiscard]] std::string_view nextDataWidthDirective(std::uint32_t curWidth) const noexcept override {
    if (curWidth == 1) return "dw";
    if (curWidth == 2) return "dd";
    if (curWidth == 4) return "dq";
    return "db";
  }

  [[nodiscard]] std::string_view defaultFileExtension() const noexcept override { return "nasm"; }

  [[nodiscard]] std::string formatEquate(std::string_view name,
                                         std::string_view value) const override {
    return std::string(name) + " equ " + std::string(value);
  }

  [[nodiscard]] std::pair<std::string, std::string> normalizeEquateSelection(
      std::string_view rawSel, std::string_view constName) const override {
    return {std::string(rawSel), std::string(constName)};
  }

  [[nodiscard]] std::string_view sectionDirective(bool isRodata) const noexcept override {
    return isRodata ? "section .rodata" : "section .text";
  }

  [[nodiscard]] std::string formatGlobalDirective(std::string_view sym) const override {
    return "global " + std::string(sym);
  }

  [[nodiscard]] std::string formatExternDirective(std::string_view sym) const override {
    return "extern " + std::string(sym);
  }

  [[nodiscard]] std::string formatMacroWrapper(std::string_view macroName,
                                               std::string_view body,
                                               std::string_view eol) const override {
    return "%macro " + std::string(macroName) + " 0" + std::string(eol) + std::string(body) +
           "%endmacro" + std::string(eol) + std::string(eol);
  }

  [[nodiscard]] std::optional<std::string> remapMacroLocalLabel(
      const AsmLabelDef& lbl) const override {
    if (lbl.kind == AsmLabelKind::NasmLocal && lbl.name.size() > 1) {
      return "%%" + lbl.name.substr(1);
    }
    return std::nullopt;
  }
};

class GasX86Profile final : public X86AsmProfileBase {
 public:
  [[nodiscard]] AsmDialect dialect() const noexcept override { return AsmDialect::X86Gas; }
  [[nodiscard]] std::string_view commentPrefix() const noexcept override { return "#"; }
  [[nodiscard]] bool supportsBlockComments() const noexcept override { return true; }
  [[nodiscard]] AsmSyntaxMode defaultSyntaxMode() const noexcept override {
    return AsmSyntaxMode::GasAtt;
  }
  [[nodiscard]] bool supportsAttIntelConversion() const noexcept override { return true; }

  [[nodiscard]] AsmLexerOptions lexerOptions() const noexcept override {
    AsmLexerOptions opt;
    opt.supportsBlockComments = true;
    opt.slashSlashLineComment = true;
    opt.hashLineCommentAnywhere = true;
    opt.atRelocation = true;
    opt.attDollarImmediate = true;
    opt.gasNumericLabels = true;
    opt.supportsSyntaxSwitch = true;
    opt.supportsCppPreprocessor = true;
    opt.semicolonStmtSeparator = true;
    return opt;
  }

  [[nodiscard]] bool isDataKeyword(std::string_view low,
                                   std::uint32_t& widthOut,
                                   bool& isStrOut,
                                   bool& isReserveOut) const noexcept override {
    widthOut = 0;
    isStrOut = false;
    isReserveOut = false;
    if (low == ".byte") { widthOut = 1; return true; }
    if (low == ".hword" || low == ".short" || low == ".2byte") { widthOut = 2; return true; }
    if (low == ".word" || low == ".long" || low == ".int" || low == ".4byte") { widthOut = 4; return true; }
    if (low == ".quad" || low == ".8byte" || low == ".xword") { widthOut = 8; return true; }
    if (low == ".ascii" || low == ".asciz" || low == ".string") { isStrOut = true; return true; }
    if (low == ".zero" || low == ".space" || low == ".skip" || low == ".fill") { isReserveOut = true; return true; }
    return false;
  }

  [[nodiscard]] std::uint32_t numericDataWidthBytes(std::string_view low) const noexcept override {
    if (low == ".byte") return 1;
    if (low == ".hword" || low == ".short" || low == ".2byte") return 2;
    if (low == ".word" || low == ".long" || low == ".4byte") return 4;
    if (low == ".quad" || low == ".8byte") return 8;
    return 0;
  }

  [[nodiscard]] std::string_view nextDataWidthDirective(std::uint32_t curWidth) const noexcept override {
    if (curWidth == 1) return ".hword";
    if (curWidth == 2) return ".long";
    if (curWidth == 4) return ".quad";
    return ".byte";
  }

  [[nodiscard]] std::string_view defaultFileExtension() const noexcept override { return "s"; }

  [[nodiscard]] std::string formatEquate(std::string_view name,
                                         std::string_view value) const override {
    return ".equ " + std::string(name) + ", " + std::string(value);
  }

  [[nodiscard]] std::pair<std::string, std::string> normalizeEquateSelection(
      std::string_view rawSel, std::string_view constName) const override {
    std::string rawVal(rawSel);
    std::string repl(constName);
    if (rawVal.size() > 1 && rawVal[0] == '$') {
      rawVal.erase(rawVal.begin());
      repl = "$" + repl;
    }
    return {std::move(rawVal), std::move(repl)};
  }

  [[nodiscard]] std::string_view sectionDirective(bool isRodata) const noexcept override {
    return isRodata ? ".section .rodata" : ".text";
  }

  [[nodiscard]] std::string formatGlobalDirective(std::string_view sym) const override {
    return ".global " + std::string(sym);
  }

  [[nodiscard]] std::string formatExternDirective(std::string_view sym) const override {
    return ".extern " + std::string(sym);
  }

  [[nodiscard]] std::string formatMacroWrapper(std::string_view macroName,
                                               std::string_view body,
                                               std::string_view eol) const override {
    return ".macro " + std::string(macroName) + std::string(eol) + std::string(body) +
           ".endm" + std::string(eol) + std::string(eol);
  }

  [[nodiscard]] std::optional<std::string> remapMacroLocalLabel(
      const AsmLabelDef& lbl) const override {
    if (lbl.kind == AsmLabelKind::GasDotL) {
      return lbl.name + "_\\@";
    }
    return std::nullopt;
  }
};

}  // namespace

const IAsmDialectProfile& nasmX86Profile() noexcept {
  static const NasmX86Profile kInstance;
  return kInstance;
}

const IAsmDialectProfile& gasX86Profile() noexcept {
  static const GasX86Profile kInstance;
  return kInstance;
}

}  // namespace gridlock::core::refactor::asm_engine::detail
