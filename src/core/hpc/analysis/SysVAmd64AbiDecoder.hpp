/// @file SysVAmd64AbiDecoder.hpp
/// @brief System V AMD64 ABI entry-argument decoder, pointer heuristics, and C++ register cast formatter for sourceless or stripped frames.

#pragma once

#include <cstdint>

#include <QHash>
#include <QString>
#include <QVector>

namespace gridlock::core::hpc {

/// @brief Decoded System V AMD64 entry argument slot (`rdi`..`r9` and `xmm0`..`xmm3`).
struct AbiArgumentSlot {
  /// @brief ABI role label (for example, `"this / arg0"`, `"arg1"`, or `"fp0"`).
  QString roleLabel;
  /// @brief Canonical lowercase register mnemonic (for example, `"rdi"` or `"xmm0"`).
  QString regName;
  /// @brief True for XMM floating-point slots (`xmm0`..`xmm3`).
  bool isFloat = false;
  /// @brief Raw or normalized hexadecimal register string.
  QString rawHex;
  /// @brief Decoded unsigned 64-bit integer value.
  uint64_t uintVal = 0ULL;
  /// @brief Decoded signed 64-bit integer value.
  int64_t intVal = 0LL;
  /// @brief Decoded IEEE-754 double value for XMM slots.
  double doubleVal = 0.0;
  /// @brief True when `rawHex` parsed cleanly into numeric form.
  bool validNumeric = false;
  /// @brief True when `uintVal` falls within the canonical user-space pointer range.
  bool looksLikePointer = false;
  /// @brief Human-readable hex, signed/unsigned, or floating-point summary.
  QString decodedSummary;
};

/// @brief Stateless System V AMD64 ABI argument decoder and GDB cast-expression helper.
/// @par Usage
/// Used by the Variables dock when stopped in stripped or assembly frames where DWARF
/// formal-parameter metadata is unavailable.
class SysVAmd64AbiDecoder {
 public:
  /// @brief Decodes System V AMD64 integer (`rdi`, `rsi`, `rdx`, `rcx`, `r8`, `r9`) and floating-point (`xmm0`..`xmm3`) entry arguments from `registers`.
  /// @param registers Map of lowercase register names to hex value strings.
  /// @returns Ordered ABI argument slots.
  [[nodiscard]] static QVector<AbiArgumentSlot> decodeArguments(const QHash<QString, QString>& registers);

  /// @brief Returns true when `addr` falls inside the canonical x86-64 user-space virtual address range `[0x400000, 0x7fffffffffff]`.
  [[nodiscard]] static constexpr bool isLikelyPointer(uint64_t addr) noexcept {
    return addr >= 0x400000ULL && addr <= 0x7fffffffffffULL;
  }

  /// @brief Formats `*(<Type>*)$<reg>` after sanitizing `typeName` and `regName` for GDB expression evaluation.
  /// @param typeName User-provided C/C++ pointee type string.
  /// @param regName Target register mnemonic.
  /// @returns Sanitized GDB cast expression string.
  [[nodiscard]] static QString formatCastExpression(const QString& typeName, const QString& regName);

  /// @brief Returns true when a stopped frame lacks usable DWARF source file or line metadata.
  [[nodiscard]] static bool isStrippedOrSourcelessFrame(const QString& filePath, int line) noexcept;
};

}  // namespace gridlock::core::hpc
