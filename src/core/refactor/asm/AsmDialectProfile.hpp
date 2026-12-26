/**
 * @file AsmDialectProfile.hpp
 * @brief Polymorphic `IAsmDialectProfile` interface unifying Assembly dialect lexer options,
 *        register alias tables, ABI rules, instruction effects, branch inversion, directives,
 *        equates, macros, and prologue/epilogue code generation across NASM, GAS x86-64,
 *        GAS AArch64, and GAS ARM32.
 */

#pragma once

#include "AsmIsaTables.hpp"

#include <QString>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::refactor::asm_engine {

/** @brief Capability flags driving `lexAssembly` without per-dialect conditionals. */
struct AsmLexerOptions {
  bool supportsBlockComments = true;
  bool semicolonLineComment = false;
  bool slashSlashLineComment = true;
  bool hashLineCommentAnywhere = false;
  bool hashLineCommentCol0 = false;
  bool atLineComment = false;
  bool atRelocation = false;
  bool colonRelocation = false;
  bool backtickStrings = false;
  bool nasmPercentForms = false;
  bool dollarLocationCounter = false;
  bool attDollarImmediate = false;
  bool gasNumericLabels = true;
  bool dotStartsLocalLabel = false;
  bool allowInternalDotInIdent = false;
  bool allowDollarInIdent = false;
  bool supportsSyntaxSwitch = false;
  bool supportsCppPreprocessor = true;
  bool semicolonStmtSeparator = true;
  bool supportsArmLiteralPool = false;
};

/** @brief Emitted callee-saved prologue/epilogue code and ABI diagnostics. */
struct AsmPrologueEpilogueResult {
  std::string prologue;
  std::string epilogue;
  bool replaceRetWithPopPc = false;
  std::vector<QString> warnings;
};

/**
 * @class IAsmDialectProfile
 * @brief Pure-virtual dialect profile resolved once via `IAsmDialectProfile::forDialect()`.
 */
class IAsmDialectProfile {
 public:
  virtual ~IAsmDialectProfile() = default;

  // Identity, comments, and lexer/parser traits.
  [[nodiscard]] virtual AsmDialect dialect() const noexcept = 0;
  [[nodiscard]] virtual std::string_view commentPrefix() const noexcept = 0;
  [[nodiscard]] virtual bool supportsBlockComments() const noexcept = 0;
  [[nodiscard]] virtual AsmSyntaxMode defaultSyntaxMode() const noexcept = 0;
  [[nodiscard]] virtual AsmLexerOptions lexerOptions() const noexcept = 0;
  [[nodiscard]] virtual bool supportsAttIntelConversion() const noexcept { return false; }
  [[nodiscard]] virtual bool isNasmStyle() const noexcept { return false; }
  [[nodiscard]] virtual bool supportsDotConditionBranch() const noexcept { return false; }
  [[nodiscard]] virtual bool supportsPostIndexMemWriteback() const noexcept { return false; }
  [[nodiscard]] virtual bool isFlagSettingMnemonic(std::string_view mnLow) const noexcept {
    (void)mnLow;
    return false;
  }
  [[nodiscard]] virtual bool isDataKeyword(std::string_view low,
                                           std::uint32_t& widthOut,
                                           bool& isStrOut,
                                           bool& isReserveOut) const noexcept = 0;
  [[nodiscard]] virtual std::uint32_t numericDataWidthBytes(std::string_view low) const noexcept = 0;
  [[nodiscard]] virtual std::string_view nextDataWidthDirective(
      std::uint32_t curWidth) const noexcept = 0;
  [[nodiscard]] virtual std::string_view defaultFileExtension() const noexcept = 0;

  // Register, ABI, branch, and instruction semantics.
  [[nodiscard]] virtual std::optional<RegInfo> lookupRegister(std::string_view name) const = 0;
  [[nodiscard]] virtual bool isKnownRegisterToken(std::string_view name) const;
  [[nodiscard]] virtual std::optional<std::string> registerNameForWidth(
      CanonRegId id, RegWidth width) const = 0;
  [[nodiscard]] virtual std::string canonicalRegisterName(CanonRegId id) const = 0;
  [[nodiscard]] virtual AsmAbiProfile abiProfile() const = 0;
  [[nodiscard]] virtual std::optional<std::string> invertBranchMnemonic(
      std::string_view mnemonic) const = 0;
  [[nodiscard]] virtual InstrEffect analyzeInstructionEffect(const AsmInstruction& ins) const = 0;
  [[nodiscard]] virtual bool isReservedIdentifier(std::string_view word) const;

  // Formatting and code generation hooks.
  [[nodiscard]] virtual std::string formatEquate(std::string_view name,
                                                 std::string_view value) const = 0;
  [[nodiscard]] virtual std::pair<std::string, std::string> normalizeEquateSelection(
      std::string_view rawSel, std::string_view constName) const = 0;
  [[nodiscard]] virtual std::string_view sectionDirective(bool isRodata) const noexcept = 0;
  [[nodiscard]] virtual std::string formatGlobalDirective(std::string_view sym) const = 0;
  [[nodiscard]] virtual std::string formatExternDirective(std::string_view sym) const = 0;
  [[nodiscard]] virtual std::string formatCallInstruction(std::string_view target) const = 0;
  [[nodiscard]] virtual std::string formatRetInstruction(AsmSyntaxMode mode) const = 0;
  virtual void appendExtractSubroutineWarnings(const std::string& routineName,
                                               std::string_view subName,
                                               bool routineHasCall,
                                               bool usesStackRelative,
                                               bool touchesPlatformReg,
                                               std::vector<QString>& outWarnings) const = 0;
  [[nodiscard]] virtual RegBitSet filterCalleeSavedForPrologue(RegBitSet clobbered) const = 0;
  [[nodiscard]] virtual AsmPrologueEpilogueResult emitPrologueEpilogue(
      const std::vector<std::string>& saveRegs,
      bool routineHasCall,
      bool touchesPlatformReg,
      AsmSyntaxMode mode,
      std::string_view eol) const = 0;
  [[nodiscard]] virtual std::string formatMacroWrapper(std::string_view macroName,
                                                       std::string_view body,
                                                       std::string_view eol) const = 0;
  [[nodiscard]] virtual std::optional<std::string> remapMacroLocalLabel(
      const AsmLabelDef& lbl) const = 0;

  /**
   * @brief Resolves the singleton dialect profile for @p dialect, returning `nullptr` for
   *        `AsmDialect::Unknown` so callers refuse ambiguous dialects uniformly.
   */
  [[nodiscard]] static const IAsmDialectProfile* forDialect(AsmDialect dialect) noexcept;
};

namespace detail {

[[nodiscard]] std::string profileAsciiLower(std::string_view sv);
[[nodiscard]] std::string joinRegNames(const std::vector<std::string>& v, std::string_view sep);
void recordBranchTarget(const AsmOperand& op, InstrEffect& eff);
void addOperandReadRegs(const AsmOperand& op,
                        const IAsmDialectProfile& profile,
                        InstrEffect& eff,
                        CanonRegId spId,
                        CanonRegId zeroRegId = kInvalidReg);
void addOperandWriteReg(const AsmOperand& op,
                        const IAsmDialectProfile& profile,
                        bool alsoReadsDst,
                        bool partialSubRegPreservesUpper,
                        InstrEffect& eff,
                        CanonRegId spId,
                        CanonRegId zeroRegId = kInvalidReg);

[[nodiscard]] const IAsmDialectProfile& nasmX86Profile() noexcept;
[[nodiscard]] const IAsmDialectProfile& gasX86Profile() noexcept;
[[nodiscard]] const IAsmDialectProfile& gasAArch64Profile() noexcept;
[[nodiscard]] const IAsmDialectProfile& gasArm32Profile() noexcept;

}  // namespace detail

}  // namespace gridlock::core::refactor::asm_engine
