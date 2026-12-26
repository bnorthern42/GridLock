/**
 * @file AsmParserInternal.hpp
 * @brief Internal operand, mnemonic-suffix, and keyword helpers shared between
 *        `AsmParser.cpp` and `AsmParserOperands.cpp`.
 */

#pragma once

#include "AsmParser.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::asm_engine::detail {

[[nodiscard]] std::string asciiLower(std::string_view sv);
[[nodiscard]] std::string_view trimSv(std::string_view sv) noexcept;

[[nodiscard]] bool isDataKeyword(std::string_view low,
                                 bool isNasm,
                                 std::uint32_t& widthOut,
                                 bool& isStrOut,
                                 bool& isReserveOut) noexcept;

[[nodiscard]] bool isSectionCodeByName(std::string_view name) noexcept;

void splitAttMnemonicSuffix(std::string_view low, std::string& baseOut, char& suffixOut);

[[nodiscard]] AsmOperand parseSingleOperand(std::string_view src,
                                            const std::vector<AsmToken>& toks,
                                            std::size_t begin,
                                            std::size_t end,
                                            AsmDialect dialect,
                                            AsmSyntaxMode mode);

}  // namespace gridlock::core::refactor::asm_engine::detail
