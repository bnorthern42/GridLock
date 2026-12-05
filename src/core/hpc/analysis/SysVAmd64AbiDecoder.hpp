/**
 * @file SysVAmd64AbiDecoder.hpp
 * @brief System V AMD64 ABI entry-argument decoder, pointer heuristics, and C++ cast formatter.
 */

#pragma once

#include <cstdint>

#include <QHash>
#include <QString>
#include <QVector>

namespace gridlock::core::hpc {

/**
 * @struct AbiArgumentSlot
 * @brief Decoded System V AMD64 entry argument slot (`rdi..r9` and `xmm0..xmm3`).
 */
struct AbiArgumentSlot {
  QString roleLabel;        ///< ABI role (e.g. `"this / arg0"`, `"arg1"`, `"fp0"`).
  QString regName;          ///< Canonical lowercase register mnemonic (e.g. `"rdi"`, `"xmm0"`).
  bool isFloat = false;     ///< True for XMM floating-point slots (`xmm0..xmm3`).
  QString rawHex;           ///< Raw or normalized hexadecimal/register string.
  uint64_t uintVal = 0ULL;  ///< Decoded unsigned 64-bit integer value.
  int64_t intVal = 0LL;     ///< Decoded signed 64-bit integer value.
  double doubleVal = 0.0;   ///< Decoded IEEE-754 double value (for XMM slots).
  bool validNumeric = false;
  bool looksLikePointer = false;
  QString decodedSummary;   ///< Human-readable hex + signed/unsigned/double summary.
};

/**
 * @class SysVAmd64AbiDecoder
 * @brief Stateless System V AMD64 ABI argument decoder and register type-cast helper.
 */
class SysVAmd64AbiDecoder {
 public:
  /** @brief Decodes SysV AMD64 integer (`rdi,rsi,rdx,rcx,r8,r9`) and FP (`xmm0..xmm3`) entry arguments. */
  [[nodiscard]] static QVector<AbiArgumentSlot> decodeArguments(const QHash<QString, QString>& registers);

  /** @brief Returns true when @p addr falls inside canonical user-space x86_64 pointer range `[0x400000, 0x7fffffffffff]`. */
  [[nodiscard]] static constexpr bool isLikelyPointer(uint64_t addr) noexcept {
    return addr >= 0x400000ULL && addr <= 0x7fffffffffffULL;
  }

  /** @brief Formats `*(<Type>*)$<reg>` after sanitizing @p typeName and @p regName. */
  [[nodiscard]] static QString formatCastExpression(const QString& typeName, const QString& regName);

  /** @brief Returns true when a stopped frame has no DWARF source file or line information. */
  [[nodiscard]] static bool isStrippedOrSourcelessFrame(const QString& filePath, int line) noexcept;
};

}  // namespace gridlock::core::hpc
