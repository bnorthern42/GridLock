/**
 * @file OdinCoreRefactorsInternal.hpp
 * @brief Odin-configured thin wrappers delegating to shared `ast::` text/precedence utilities
 *        plus Odin named-argument call-label collection.
 */

#pragma once

#include "OdinCoreRefactors.hpp"

#include "../ast/AstTextUtils.hpp"

namespace gridlock::core::refactor::odin::detail {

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
  return ast::identifierAppearsInText(haystack, needle, odinLexProfile(), /*matchLifetime=*/false);
}

[[nodiscard]] inline std::optional<ast::ExprPrecedence> odinKeywordPrecedence(
    std::string_view word) noexcept {
  if (word == "or_else") return ast::ExprPrecedence::LogicalOr;
  return std::nullopt;
}

[[nodiscard]] inline ast::ExprPrecedence classifyOdinPrecedence(std::string_view expr) {
  return ast::classifyExpressionPrecedence(
      expr, ast::ExprPrecedenceOptions{
                .lexProfile = odinLexProfile(),
                .keywordPrecedence = &odinKeywordPrecedence,
                .unaryTilde = true,
                .unaryStar = false,
            });
}

[[nodiscard]] inline std::pair<ast::ExprPrecedence, std::pair<ast::ParentSlot, bool>>
detectOuterContextAtToken(const ast::TokenStream& ts,
                          std::string_view src,
                          std::size_t tokIdx) noexcept {
  return ast::detectOuterContextAtToken(ts, src, tokIdx, /*caretIsAssoc=*/false);
}

// Collects named-argument label spans `paramName = ...` across all calls to `procName` in `parsed`.
inline void collectNamedArgLabelEdits(const OdinParsedFile& parsed,
                                      std::string_view src,
                                      std::string_view procName,
                                      std::string_view oldParam,
                                      std::string_view newParam,
                                      std::vector<ast::SpanEdit>& outEdits) {
  const auto& toks = parsed.tokens.tokens;
  for (std::size_t i = 0; i + 1 < toks.size(); ++i) {
    if (toks[i].kind != ast::TriviaTokenKind::Identifier || toks[i].text(src) != procName) continue;
    if (toks[i + 1].kind != ast::TriviaTokenKind::LParen) continue;
    // Skip the proc definition itself (`name :: proc(...)`).
    if (i >= 1 && toks[i - 1].kind == ast::TriviaTokenKind::Identifier &&
        toks[i - 1].text(src) == "proc") {
      continue;
    }
    const auto cl = ast::findMatchingDelimiter(parsed.tokens, i + 1);
    if (!cl.has_value()) continue;
    std::size_t ai = i + 2;
    while (ai < *cl) {
      const std::size_t aStart = ai;
      int p = 0;
      int b = 0;
      int br = 0;
      while (ai < *cl) {
        const auto k = toks[ai].kind;
        if (k == ast::TriviaTokenKind::LParen) ++p;
        else if (k == ast::TriviaTokenKind::RParen && p > 0) --p;
        else if (k == ast::TriviaTokenKind::LBracket) ++b;
        else if (k == ast::TriviaTokenKind::RBracket && b > 0) --b;
        else if (k == ast::TriviaTokenKind::LBrace) ++br;
        else if (k == ast::TriviaTokenKind::RBrace && br > 0) --br;
        else if (k == ast::TriviaTokenKind::Comma && p == 0 && b == 0 && br == 0) break;
        ++ai;
      }
      if (aStart + 2 <= ai && toks[aStart].kind == ast::TriviaTokenKind::Identifier &&
          toks[aStart].text(src) == oldParam &&
          toks[aStart + 1].kind == ast::TriviaTokenKind::Operator &&
          toks[aStart + 1].text(src) == "=") {
        outEdits.push_back(ast::SpanEdit{toks[aStart].span, std::string(newParam)});
      }
      if (ai < *cl && toks[ai].kind == ast::TriviaTokenKind::Comma) ++ai;
    }
  }
}

}  // namespace gridlock::core::refactor::odin::detail
