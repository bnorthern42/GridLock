/**
 * @file ZigCoreRefactorsInternal.hpp
 * @brief Zig-configured thin wrappers delegating to shared `ast::` text/precedence utilities.
 */

#pragma once

#include "ZigCoreRefactors.hpp"

#include "../ast/AstTextUtils.hpp"

namespace gridlock::core::refactor::zig::detail {

using ast::lineEndWithNewline;
using ast::lineIndentAt;
using ast::lineStartOffset;
using ast::trimSpan;
using ast::trimSv;

[[nodiscard]] inline std::optional<std::size_t> findTokenAtSpan(const ast::TokenStream& stream,
                                                                ast::SyntaxSpan sel) noexcept {
  return ast::findTokenAtSpan(stream, sel, /*preferLifetime=*/false);
}

[[nodiscard]] inline std::vector<std::string> splitTopLevelComma(std::string_view text) {
  return ast::splitTopLevelComma(text, /*trackAngles=*/false);
}

[[nodiscard]] inline bool identifierAppearsInText(std::string_view haystack,
                                                  std::string_view needle) {
  return ast::identifierAppearsInText(haystack, needle, zigLexProfile(), /*matchLifetime=*/false);
}

[[nodiscard]] inline std::optional<ast::ExprPrecedence> zigKeywordPrecedence(
    std::string_view word) noexcept {
  if (word == "or" || word == "orelse" || word == "catch") return ast::ExprPrecedence::LogicalOr;
  if (word == "and") return ast::ExprPrecedence::LogicalAnd;
  return std::nullopt;
}

[[nodiscard]] inline ast::ExprPrecedence classifyZigPrecedence(std::string_view expr) {
  return ast::classifyExpressionPrecedence(
      expr, ast::ExprPrecedenceOptions{
                .lexProfile = zigLexProfile(),
                .keywordPrecedence = &zigKeywordPrecedence,
                .unaryTilde = true,
                .unaryStar = false,
            });
}

[[nodiscard]] inline std::pair<ast::ExprPrecedence, std::pair<ast::ParentSlot, bool>>
detectOuterContextAtToken(const ast::TokenStream& ts,
                          std::string_view src,
                          std::size_t tokIdx) noexcept {
  return ast::detectOuterContextAtToken(ts, src, tokIdx, /*caretIsAssoc=*/true);
}

}  // namespace gridlock::core::refactor::zig::detail
