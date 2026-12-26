/**
 * @file AstTextUtils.hpp
 * @brief Shared language-neutral text trimming, line-offset/indentation, token-span lookup,
 *        top-level comma splitting, and expression-precedence context helpers for AST refactors.
 */

#pragma once

#include "CodeFormatHelpers.hpp"
#include "SyntaxSpan.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::refactor::ast {

/** @brief Trims leading and trailing ASCII horizontal/vertical whitespace from @p s. */
[[nodiscard]] std::string_view trimSv(std::string_view s) noexcept;

/** @brief Shrinks @p span by trimming leading and trailing ASCII whitespace inside @p src. */
[[nodiscard]] SyntaxSpan trimSpan(std::string_view src, SyntaxSpan span) noexcept;

/** @brief Returns the byte offset of the start of the line containing @p off. */
[[nodiscard]] std::uint64_t lineStartOffset(std::string_view src, std::uint64_t off) noexcept;

/** @brief Returns the byte offset immediately after the newline terminating the line at @p off. */
[[nodiscard]] std::uint64_t lineEndWithNewline(std::string_view src, std::uint64_t off) noexcept;

/** @brief Returns the leading space/tab indentation prefix of the line containing @p off. */
[[nodiscard]] std::string lineIndentAt(std::string_view src, std::uint64_t off);

/** @brief Finds the token containing @p sel, preferring identifiers (and optionally lifetimes). */
[[nodiscard]] std::optional<std::size_t> findTokenAtSpan(const TokenStream& stream,
                                                         SyntaxSpan sel,
                                                         bool preferLifetime) noexcept;

/** @brief Splits @p text on top-level commas respecting `()`, `[]`, `{}`, and optionally `<>`. */
[[nodiscard]] std::vector<std::string> splitTopLevelComma(std::string_view text,
                                                          bool trackAngles);

/** @brief Returns true if @p needle appears as an identifier (or lifetime) token in @p haystack. */
[[nodiscard]] bool identifierAppearsInText(std::string_view haystack,
                                           std::string_view needle,
                                           const SyntaxLexProfile& profile,
                                           bool matchLifetime);

/** @brief Optional callback classifying keyword operators (e.g. `as`, `and`, `or`, `or_else`). */
using KeywordPrecedenceFn = std::optional<ExprPrecedence> (*)(std::string_view) noexcept;

/** @brief Options controlling `classifyExpressionPrecedence`. */
struct ExprPrecedenceOptions {
  SyntaxLexProfile lexProfile = SyntaxLexProfile::generic();
  KeywordPrecedenceFn keywordPrecedence = nullptr;
  bool unaryTilde = false;
  bool unaryStar = false;
};

/** @brief Computes the loosest top-level operator precedence in @p expr without regexes. */
[[nodiscard]] ExprPrecedence classifyExpressionPrecedence(std::string_view expr,
                                                          const ExprPrecedenceOptions& opts);

/** @brief Detects the outer operator precedence, operand slot, and associativity around @p tokIdx. */
[[nodiscard]] std::pair<ExprPrecedence, std::pair<ParentSlot, bool>> detectOuterContextAtToken(
    const TokenStream& ts,
    std::string_view src,
    std::size_t tokIdx,
    bool caretIsAssoc) noexcept;

}  // namespace gridlock::core::refactor::ast
