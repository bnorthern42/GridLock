/**
 * @file AsmProfilesArm.cpp
 * @brief Concrete ARM `IAsmDialectProfile` implementations (`GasAArch64Profile`, `GasArm32Profile`)
 *        implementing AAPCS64 and AAPCS32 register tables, branch inversions, instruction effects,
 *        and GAS directive/prologue/epilogue generation.
 */

#include "AsmDialectProfile.hpp"

#include <algorithm>
#include <array>
#include <charconv>

namespace gridlock::core::refactor::asm_engine::detail {

namespace {

constexpr CanonRegId kA64Sp = 31, kA64Xzr = 32, kA64VBase = 33;
constexpr CanonRegId kArmSp = 13, kArmLr = 14, kArmPc = 15;

[[nodiscard]] bool isArm32CondBranch(std::string_view low) noexcept {
  static constexpr std::array<std::string_view, 18> kArmB = {
      "bcc", "bcs", "beq", "bge", "bgt", "bhi", "bhs", "ble", "blo",
      "bls", "blt", "bmi", "bne", "bpl", "bvc", "bvs", "cbnz", "cbz",
  };
  return std::binary_search(kArmB.begin(), kArmB.end(), low);
}

class GasArmProfileBase : public IAsmDialectProfile {
 public:
  [[nodiscard]] bool supportsBlockComments() const noexcept override { return true; }

  [[nodiscard]] bool isFlagSettingMnemonic(std::string_view mnLow) const noexcept override {
    return mnLow == "adds" || mnLow == "subs" || mnLow == "ands" || mnLow == "bics" ||
           mnLow == "cmp" || mnLow == "cmn" || mnLow == "tst" || mnLow == "teq" ||
           mnLow == "movs" || mnLow == "orrs" || mnLow == "eors";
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
    if (rawVal.size() > 1 && rawVal[0] == '#') {
      rawVal.erase(rawVal.begin());
      repl = "#" + repl;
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

  [[nodiscard]] std::string formatCallInstruction(std::string_view target) const override {
    return "    bl " + std::string(target);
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

class GasAArch64Profile final : public GasArmProfileBase {
 public:
  [[nodiscard]] AsmDialect dialect() const noexcept override { return AsmDialect::AArch64Gas; }
  [[nodiscard]] std::string_view commentPrefix() const noexcept override { return "//"; }
  [[nodiscard]] AsmSyntaxMode defaultSyntaxMode() const noexcept override {
    return AsmSyntaxMode::GasAArch64;
  }
  [[nodiscard]] bool supportsDotConditionBranch() const noexcept override { return true; }
  [[nodiscard]] bool supportsPostIndexMemWriteback() const noexcept override { return true; }

  [[nodiscard]] AsmLexerOptions lexerOptions() const noexcept override {
    AsmLexerOptions opt;
    opt.supportsBlockComments = true;
    opt.slashSlashLineComment = true;
    opt.hashLineCommentCol0 = true;
    opt.atRelocation = true;
    opt.colonRelocation = true;
    opt.gasNumericLabels = true;
    opt.allowInternalDotInIdent = true;
    opt.supportsCppPreprocessor = true;
    opt.semicolonStmtSeparator = true;
    return opt;
  }

  [[nodiscard]] std::optional<RegInfo> lookupRegister(std::string_view name) const override {
    if (!name.empty() && name.front() == '%') name.remove_prefix(1);
    const std::string low = profileAsciiLower(name);
    if (low.empty()) return std::nullopt;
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
                       false, id == 30, canonicalRegisterName(id)};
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
        return RegInfo{id, w, true, false, canonicalRegisterName(id)};
      }
    }
    return std::nullopt;
  }

  [[nodiscard]] std::string canonicalRegisterName(CanonRegId id) const override {
    if (id <= 30) return "x" + std::to_string(id);
    if (id == kA64Sp) return "sp";
    if (id == kA64Xzr) return "xzr";
    if (id >= kA64VBase && id < kA64VBase + 32) return "v" + std::to_string(id - kA64VBase);
    return "reg" + std::to_string(id);
  }

  [[nodiscard]] std::optional<std::string> registerNameForWidth(CanonRegId id,
                                                                RegWidth width) const override {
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

  [[nodiscard]] AsmAbiProfile abiProfile() const override {
    AsmAbiProfile p;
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

  [[nodiscard]] std::optional<std::string> invertBranchMnemonic(
      std::string_view mnemonic) const override {
    const std::string low = profileAsciiLower(mnemonic);
    struct Pair { std::string_view a; std::string_view b; };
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

  [[nodiscard]] InstrEffect analyzeInstructionEffect(const AsmInstruction& ins) const override {
    InstrEffect eff;
    const AsmAbiProfile abi = abiProfile();
    const std::string low = profileAsciiLower(ins.mnemonic);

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
      if (!ins.operands.empty()) addOperandReadRegs(ins.operands[0], *this, eff, kA64Sp, kA64Xzr);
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
        recordBranchTarget(ins.operands[0], eff);
        addOperandReadRegs(ins.operands[0], *this, eff, kA64Sp, kA64Xzr);
      }
      return eff;
    }
    if (low.starts_with("b.") || low == "cbz" || low == "cbnz" || low == "tbz" || low == "tbnz") {
      eff.isCondBranch = true;
      if (low.starts_with("b.")) eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (!ins.operands.empty()) {
        recordBranchTarget(ins.operands.back(), eff);
        for (std::size_t i = 0; i + 1 < ins.operands.size(); ++i) {
          addOperandReadRegs(ins.operands[i], *this, eff, kA64Sp, kA64Xzr);
        }
      }
      return eff;
    }
    if (low == "cmp" || low == "cmn" || low == "tst") {
      eff.flagEffects = FlagEffectBits::WritesFlags;
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kA64Sp, kA64Xzr);
      return eff;
    }
    if (low == "str" || low == "strb" || low == "strh" || low == "strw" || low == "stp" || low == "stur") {
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kA64Sp, kA64Xzr);
      return eff;
    }
    if (low == "ldp" && ins.operands.size() >= 3) {
      addOperandWriteReg(ins.operands[0], *this, false, false, eff, kA64Sp, kA64Xzr);
      addOperandWriteReg(ins.operands[1], *this, false, false, eff, kA64Sp, kA64Xzr);
      for (std::size_t i = 2; i < ins.operands.size(); ++i) {
        addOperandReadRegs(ins.operands[i], *this, eff, kA64Sp, kA64Xzr);
      }
      return eff;
    }
    if (low == "csel" || low == "cset" || low == "csinc" || low == "csinv" || low == "csneg" ||
        low == "cinc" || low == "cinv" || low == "cneg" || low == "ccmp") {
      eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (!ins.operands.empty()) {
        addOperandWriteReg(ins.operands[0], *this, false, false, eff, kA64Sp, kA64Xzr);
        for (std::size_t i = 1; i < ins.operands.size(); ++i) {
          addOperandReadRegs(ins.operands[i], *this, eff, kA64Sp, kA64Xzr);
        }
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
        addOperandWriteReg(ins.operands[0], *this, low == "movk", false, eff, kA64Sp, kA64Xzr);
        for (std::size_t i = 1; i < ins.operands.size(); ++i) {
          addOperandReadRegs(ins.operands[i], *this, eff, kA64Sp, kA64Xzr);
        }
      }
      return eff;
    }
    eff.isUnknownOpcode = true;
    eff.flagEffects = FlagEffectBits::MayReadWriteFlags | FlagEffectBits::MayClobberUnknown;
    for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kA64Sp, kA64Xzr);
    return eff;
  }

  [[nodiscard]] std::string formatRetInstruction(AsmSyntaxMode) const override {
    return "    ret";
  }

  void appendExtractSubroutineWarnings(const std::string&,
                                       std::string_view,
                                       bool,
                                       bool,
                                       bool touchesPlatformReg,
                                       std::vector<QString>& outWarnings) const override {
    outWarnings.push_back(QStringLiteral("Inserting 'bl' clobbers x30 (lr); save/restore x29, x30 in caller."));
    if (touchesPlatformReg) {
      outWarnings.push_back(QStringLiteral("Selection references AAPCS64 platform-reserved register x18."));
    }
  }

  [[nodiscard]] RegBitSet filterCalleeSavedForPrologue(RegBitSet clobbered) const override {
    const AsmAbiProfile abi = abiProfile();
    RegBitSet toSave = clobbered & abi.calleeSaved;
    toSave.clear(abi.stackPointer);
    toSave.clear(abi.linkRegister);
    toSave.clear(29);
    return toSave;
  }

  [[nodiscard]] AsmPrologueEpilogueResult emitPrologueEpilogue(
      const std::vector<std::string>& saveRegs,
      bool routineHasCall,
      bool touchesPlatformReg,
      AsmSyntaxMode,
      std::string_view eol) const override {
    AsmPrologueEpilogueResult res;
    std::vector<std::pair<std::string, std::string>> pairs;
    if (routineHasCall) pairs.push_back({"x29", "x30"});
    for (std::size_t i = 0; i < saveRegs.size(); i += 2) {
      if (i + 1 < saveRegs.size()) pairs.push_back({saveRegs[i], saveRegs[i + 1]});
      else pairs.push_back({saveRegs[i], "xzr"});
    }
    const std::size_t totalBytes = pairs.size() * 16u;
    if (!pairs.empty()) {
      res.prologue += "    stp " + pairs[0].first + ", " + pairs[0].second + ", [sp, #-" +
                      std::to_string(totalBytes) + "]!" + std::string(eol);
      for (std::size_t i = 1; i < pairs.size(); ++i) {
        res.prologue += "    stp " + pairs[i].first + ", " + pairs[i].second + ", [sp, #" +
                        std::to_string(i * 16u) + "]" + std::string(eol);
      }
      if (routineHasCall) res.prologue += "    mov x29, sp" + std::string(eol);
      for (std::size_t i = pairs.size(); i > 1; --i) {
        const std::size_t k = i - 1;
        res.epilogue += "    ldp " + pairs[k].first + ", " + pairs[k].second + ", [sp, #" +
                        std::to_string(k * 16u) + "]" + std::string(eol);
      }
      res.epilogue += "    ldp " + pairs[0].first + ", " + pairs[0].second + ", [sp], #" +
                      std::to_string(totalBytes) + std::string(eol);
    }
    if (touchesPlatformReg) {
      res.warnings.push_back(
          QStringLiteral("Routine modifies AAPCS64 platform register x18 (not saved automatically)."));
    }
    return res;
  }
};

class GasArm32Profile final : public GasArmProfileBase {
 public:
  [[nodiscard]] AsmDialect dialect() const noexcept override { return AsmDialect::Arm32Gas; }
  [[nodiscard]] std::string_view commentPrefix() const noexcept override { return "@"; }
  [[nodiscard]] AsmSyntaxMode defaultSyntaxMode() const noexcept override {
    return AsmSyntaxMode::GasArm32;
  }

  [[nodiscard]] AsmLexerOptions lexerOptions() const noexcept override {
    AsmLexerOptions opt;
    opt.supportsBlockComments = true;
    opt.slashSlashLineComment = true;
    opt.atLineComment = true;
    opt.gasNumericLabels = true;
    opt.supportsCppPreprocessor = true;
    opt.semicolonStmtSeparator = true;
    opt.supportsArmLiteralPool = true;
    return opt;
  }

  [[nodiscard]] std::optional<RegInfo> lookupRegister(std::string_view name) const override {
    if (!name.empty() && name.front() == '%') name.remove_prefix(1);
    const std::string low = profileAsciiLower(name);
    if (low.empty()) return std::nullopt;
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
        return RegInfo{id, RegWidth::Bits32, false, v >= 13, canonicalRegisterName(id)};
      }
    }
    return std::nullopt;
  }

  [[nodiscard]] bool isKnownRegisterToken(std::string_view name) const override {
    if (lookupRegister(name).has_value()) return true;
    const std::string low = profileAsciiLower(name);
    if ((low.size() == 2 || low.size() == 3) &&
        (low[0] == 's' || low[0] == 'd' || low[0] == 'q')) {
      int v = -1;
      const auto res = std::from_chars(low.data() + 1, low.data() + low.size(), v);
      return res.ec == std::errc{} && res.ptr == low.data() + low.size() && v >= 0 && v <= 31;
    }
    return false;
  }

  [[nodiscard]] std::string canonicalRegisterName(CanonRegId id) const override {
    if (id == kArmSp) return "sp";
    if (id == kArmLr) return "lr";
    if (id == kArmPc) return "pc";
    if (id <= 15) return "r" + std::to_string(id);
    return "reg" + std::to_string(id);
  }

  [[nodiscard]] std::optional<std::string> registerNameForWidth(CanonRegId id,
                                                                RegWidth width) const override {
    if (id <= 12 && width == RegWidth::Bits32) return "r" + std::to_string(id);
    return std::nullopt;
  }

  [[nodiscard]] AsmAbiProfile abiProfile() const override {
    AsmAbiProfile p;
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

  [[nodiscard]] std::optional<std::string> invertBranchMnemonic(
      std::string_view mnemonic) const override {
    const std::string low = profileAsciiLower(mnemonic);
    struct Pair { std::string_view a; std::string_view b; };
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

  [[nodiscard]] InstrEffect analyzeInstructionEffect(const AsmInstruction& ins) const override {
    InstrEffect eff;
    const AsmAbiProfile abi = abiProfile();
    const std::string low = profileAsciiLower(ins.mnemonic);

    if (low == "nop") return eff;
    if (low == "bx" && !ins.operands.empty() && profileAsciiLower(ins.operands[0].regName) == "lr") {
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
        recordBranchTarget(ins.operands[0], eff);
        addOperandReadRegs(ins.operands[0], *this, eff, kArmSp);
      }
      return eff;
    }
    if (isArm32CondBranch(low)) {
      eff.isCondBranch = true;
      if (low != "cbz" && low != "cbnz") eff.flagEffects = FlagEffectBits::ReadsFlags;
      if (!ins.operands.empty()) {
        recordBranchTarget(ins.operands.back(), eff);
        for (std::size_t i = 0; i + 1 < ins.operands.size(); ++i) {
          addOperandReadRegs(ins.operands[i], *this, eff, kArmSp);
        }
      }
      return eff;
    }
    if (low == "push" || low == "stmfd") {
      eff.readRegs.set(kArmSp);
      eff.writeRegs.set(kArmSp);
      eff.fixedRegs.set(kArmSp);
      eff.touchesStackPointer = true;
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kArmSp);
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
            if (const auto r = lookupRegister(rn)) {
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
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kArmSp);
      return eff;
    }
    if (low == "str" || low == "strb" || low == "strh") {
      for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kArmSp);
      return eff;
    }
    static constexpr std::array<std::string_view, 22> kArmOps = {
        "add",  "adds", "and",  "ands", "asr",  "bic",  "bics", "eor",  "eors", "ldr",  "ldrb",
        "ldrh", "lsl",  "lsr",  "mov",  "movs", "mul",  "mvn",  "orr",  "orrs", "sub",  "subs",
    };
    if (std::binary_search(kArmOps.begin(), kArmOps.end(), std::string_view(low))) {
      if (ins.setsFlags) eff.flagEffects = FlagEffectBits::WritesFlags;
      if (!ins.operands.empty()) {
        addOperandWriteReg(ins.operands[0], *this, false, false, eff, kArmSp);
        for (std::size_t i = 1; i < ins.operands.size(); ++i) {
          addOperandReadRegs(ins.operands[i], *this, eff, kArmSp);
        }
      }
      return eff;
    }
    eff.isUnknownOpcode = true;
    eff.flagEffects = FlagEffectBits::MayReadWriteFlags | FlagEffectBits::MayClobberUnknown;
    for (const AsmOperand& op : ins.operands) addOperandReadRegs(op, *this, eff, kArmSp);
    return eff;
  }

  [[nodiscard]] std::string formatRetInstruction(AsmSyntaxMode) const override {
    return "    bx lr";
  }

  void appendExtractSubroutineWarnings(const std::string&,
                                       std::string_view,
                                       bool,
                                       bool,
                                       bool touchesPlatformReg,
                                       std::vector<QString>& outWarnings) const override {
    outWarnings.push_back(QStringLiteral("Inserting 'bl' clobbers lr (r14); save/restore lr in caller."));
    if (touchesPlatformReg) {
      outWarnings.push_back(QStringLiteral("Selection references AAPCS32 platform register r9."));
    }
  }

  [[nodiscard]] RegBitSet filterCalleeSavedForPrologue(RegBitSet clobbered) const override {
    const AsmAbiProfile abi = abiProfile();
    RegBitSet toSave = clobbered & abi.calleeSaved;
    toSave.clear(abi.stackPointer);
    toSave.clear(abi.linkRegister);
    return toSave;
  }

  [[nodiscard]] AsmPrologueEpilogueResult emitPrologueEpilogue(
      const std::vector<std::string>& saveRegs,
      bool routineHasCall,
      bool touchesPlatformReg,
      AsmSyntaxMode,
      std::string_view eol) const override {
    AsmPrologueEpilogueResult res;
    std::vector<std::string> pushList = saveRegs;
    if (routineHasCall) pushList.push_back("lr");
    if ((pushList.size() % 2u) != 0u) {
      res.warnings.push_back(
          QStringLiteral("AAPCS32 stack requires 8-byte alignment across public calls (odd register count pushed)."));
    }
    res.prologue = "    push {" + joinRegNames(pushList, ", ") + "}" + std::string(eol);
    if (routineHasCall) {
      std::vector<std::string> popList = saveRegs;
      popList.push_back("pc");
      res.epilogue = "    pop {" + joinRegNames(popList, ", ") + "}" + std::string(eol);
      res.replaceRetWithPopPc = true;
    } else {
      res.epilogue = "    pop {" + joinRegNames(saveRegs, ", ") + "}" + std::string(eol);
    }
    if (touchesPlatformReg) {
      res.warnings.push_back(
          QStringLiteral("Routine modifies AAPCS32 platform register r9 (not saved automatically)."));
    }
    return res;
  }
};

}  // namespace

const IAsmDialectProfile& gasAArch64Profile() noexcept {
  static const GasAArch64Profile kInstance;
  return kInstance;
}

const IAsmDialectProfile& gasArm32Profile() noexcept {
  static const GasArm32Profile kInstance;
  return kInstance;
}

}  // namespace gridlock::core::refactor::asm_engine::detail
