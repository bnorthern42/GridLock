/**
 * @file RustCoreRefactorsInternal.hpp
 * @brief Rust-configured thin wrappers delegating to shared `ast::` text/precedence utilities.
 */

#pragma once

#include "RustCoreRefactors.hpp"

#include "../ast/AstTextUtils.hpp"

namespace gridlock::core::refactor::rust::detail {

using ast::lineEndWithNewline;
using ast::lineIndentAt;
using ast::lineStartOffset;
using ast::trimSpan;
using ast::trimSv;

[[nodiscard]] inline std::optional<std::size_t> findTokenAtSpan(const ast::TokenStream& stream,
                                                                ast::SyntaxSpan sel) noexcept {
  return ast::findTokenAtSpan(stream, sel, /*preferLifetime=*/true);
}

[[nodiscard]] inline std::vector<std::string> splitTopLevelComma(std::string_view text) {
  return ast::splitTopLevelComma(text, /*trackAngles=*/true);
}

[[nodiscard]] inline bool identifierAppearsInText(std::string_view haystack,
                                                  std::string_view needle) {
  return ast::identifierAppearsInText(haystack, needle, rustLexProfile(), /*matchLifetime=*/true);
}

[[nodiscard]] inline std::optional<ast::ExprPrecedence> rustKeywordPrecedence(
    std::string_view word) noexcept {
  if (word == "as") return ast::ExprPrecedence::Cast;
  return std::nullopt;
}

[[nodiscard]] inline ast::ExprPrecedence classifyExpressionPrecedence(std::string_view expr) {
  return ast::classifyExpressionPrecedence(
      expr, ast::ExprPrecedenceOptions{
                .lexProfile = rustLexProfile(),
                .keywordPrecedence = &rustKeywordPrecedence,
                .unaryTilde = false,
                .unaryStar = true,
            });
}

[[nodiscard]] inline std::pair<ast::ExprPrecedence, std::pair<ast::ParentSlot, bool>>
detectOuterContextAtToken(const ast::TokenStream& ts,
                          std::string_view src,
                          std::size_t tokIdx) noexcept {
  return ast::detectOuterContextAtToken(ts, src, tokIdx, /*caretIsAssoc=*/true);
}

}  // namespace gridlock::core::refactor::rust::detail
