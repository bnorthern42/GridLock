/**
 * @file AsmIsaTables.hpp
 * @brief Register alias equivalence classes, implicit operand and flag side-effect tables,
 *        branch inversion tables, and ABI profiles (SysV AMD64, AAPCS64, AAPCS32).
 */

#pragma once

#include "AsmParser.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::asm_engine {

using CanonRegId = std::uint16_t;
inline constexpr CanonRegId kInvalidReg = 0xFFFFu;

/** @brief Register sub-width classification used for alias-preserving register renames. */
enum class RegWidth : std::uint8_t {
  Bits8Low,
  Bits8High,
  Bits16,
  Bits32,
  Bits64,
  Bits128,
  Bits256,
  Bits512,
  Special,
};

/** @brief Compact 128-bit register bitset keyed by architecture-local `CanonRegId`. */
struct RegBitSet {
  std::uint64_t lo = 0;
  std::uint64_t hi = 0;

  constexpr void set(CanonRegId id) noexcept {
    if (id < 64u) lo |= (std::uint64_t{1} << id);
    else if (id < 128u) hi |= (std::uint64_t{1} << (id - 64u));
  }
  constexpr void clear(CanonRegId id) noexcept {
    if (id < 64u) lo &= ~(std::uint64_t{1} << id);
    else if (id < 128u) hi &= ~(std::uint64_t{1} << (id - 64u));
  }
  [[nodiscard]] constexpr bool test(CanonRegId id) const noexcept {
    if (id < 64u) return (lo & (std::uint64_t{1} << id)) != 0u;
    if (id < 128u) return (hi & (std::uint64_t{1} << (id - 64u))) != 0u;
    return false;
  }
  [[nodiscard]] constexpr bool any() const noexcept { return lo != 0u || hi != 0u; }
  [[nodiscard]] constexpr RegBitSet operator|(const RegBitSet& o) const noexcept {
    return RegBitSet{lo | o.lo, hi | o.hi};
  }
  [[nodiscard]] constexpr RegBitSet operator&(const RegBitSet& o) const noexcept {
    return RegBitSet{lo & o.lo, hi & o.hi};
  }
  [[nodiscard]] constexpr RegBitSet subtract(const RegBitSet& o) const noexcept {
    return RegBitSet{lo & ~o.lo, hi & ~o.hi};
  }
  constexpr bool operator==(const RegBitSet&) const noexcept = default;
};

/** @brief Resolved register alias metadata. */
struct RegInfo {
  CanonRegId canonId = kInvalidReg;
  RegWidth width = RegWidth::Bits64;
  bool isVector = false;
  bool isSpecial = false;
  std::string canonicalName;
};

/** @brief Bit flags describing condition-flag and implicit-effect properties of an instruction. */
struct FlagEffectBits {
  static constexpr std::uint8_t None = 0u;
  static constexpr std::uint8_t ReadsFlags = 1u << 0;
  static constexpr std::uint8_t WritesFlags = 1u << 1;
  static constexpr std::uint8_t MayReadWriteFlags = 1u << 2;
  static constexpr std::uint8_t MayClobberUnknown = 1u << 3;
  static constexpr std::uint8_t HasFixedRegs = 1u << 4;
};

/** @brief Def/use, implicit clobber, flag, and control-flow summary for one instruction. */
struct InstrEffect {
  RegBitSet readRegs;
  RegBitSet writeRegs;
  RegBitSet fixedRegs;
  std::uint8_t flagEffects = FlagEffectBits::None;
  bool isCall = false;
  bool isReturn = false;
  bool isUncondBranch = false;
  bool isCondBranch = false;
  bool isIndirectBranch = false;
  bool isUnknownOpcode = false;
  bool touchesStackPointer = false;
  bool usesStackRelativeMem = false;
  bool touchesLinkRegister = false;
  std::string directBranchTarget;
  bool hasNumericBranchTarget = false;
  int numericTargetId = -1;
  bool numericTargetForward = true;
};

/** @brief Calling-convention profile for SysV AMD64, AAPCS64, or AAPCS32. */
struct AsmAbiProfile {
  std::string name;
  RegBitSet calleeSaved;
  RegBitSet callerSaved;
  RegBitSet argRegs;
  RegBitSet returnRegs;
  RegBitSet platformReserved;
  CanonRegId stackPointer = kInvalidReg;
  CanonRegId framePointer = kInvalidReg;
  CanonRegId linkRegister = kInvalidReg;
  std::uint32_t stackAlignBytes = 16;
  std::uint32_t redZoneBytes = 0;
};

/** @brief Looks up a register name and resolves its canonical alias ID and width. */
[[nodiscard]] std::optional<RegInfo> lookupRegister(std::string_view name, AsmDialect dialect);

/** @brief Formats canonical register @p id at @p width (or std::nullopt if width unsupported). */
[[nodiscard]] std::optional<std::string> registerNameForWidth(CanonRegId id,
                                                              RegWidth width,
                                                              AsmDialect dialect);

/** @brief Returns the canonical 64/32-bit base name for @p id. */
[[nodiscard]] std::string canonicalRegisterName(CanonRegId id, AsmDialect dialect);

/** @brief Formats all set bits in @p set as sorted human-readable canonical register names. */
[[nodiscard]] std::vector<std::string> formatRegisterSet(const RegBitSet& set, AsmDialect dialect);

/** @brief Returns the ABI profile for @p dialect (SysV AMD64, AAPCS64, or AAPCS32). */
[[nodiscard]] AsmAbiProfile abiProfileFor(AsmDialect dialect);

/** @brief Inverts a conditional branch mnemonic across x86, AArch64, and ARM32. */
[[nodiscard]] std::optional<std::string> invertBranchMnemonic(std::string_view mnemonic,
                                                              AsmDialect dialect);

/** @brief Computes conservative def/use, fixed-register, flag, and control-flow effects. */
[[nodiscard]] InstrEffect analyzeInstructionEffect(const AsmInstruction& ins, AsmDialect dialect);

/** @brief Returns true if @p word collides with a register, mnemonic, or directive in @p dialect. */
[[nodiscard]] bool isAsmReservedIdentifier(std::string_view word, AsmDialect dialect);

}  // namespace gridlock::core::refactor::asm_engine
