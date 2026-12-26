/**
 * @file OdinCoreRefactorsInternal.hpp
 * @brief Shared inline token, span, indentation, and precedence helpers for Odin refactorings.
 */

#pragma once

#include "OdinCoreRefactors.hpp"

#include "../ast/CodeFormatHelpers.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::refactor::odin::detail {

[[nodiscard]] inline std::string_view trimSv(std::string_view s) noexcept {
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

[[nodiscard]] inline ast::SyntaxSpan trimSpan(std::string_view src, ast::SyntaxSpan span) noexcept {
  if (!span.isValid() || span.end > src.size()) return span;
  while (span.start < span.end &&
         (src[span.start] == ' ' || src[span.start] == '\t' || src[span.start] == '\r' ||
          src[span.start] == '\n')) {
    ++span.start;
  }
  while (span.end > span.start &&
         (src[span.end - 1] == ' ' || src[span.end - 1] == '\t' || src[span.end - 1] == '\r' ||
          src[span.end - 1] == '\n')) {
    --span.end;
  }
  return span;
}

[[nodiscard]] inline std::uint64_t lineStartOffset(std::string_view src, std::uint64_t off) noexcept {
  std::uint64_t p = (off <= src.size()) ? off : src.size();
  while (p > 0 && src[p - 1] != '\n') --p;
  return p;
}

[[nodiscard]] inline std::uint64_t lineEndWithNewline(std::string_view src,
                                                      std::uint64_t off) noexcept {
  std::uint64_t p = (off <= src.size()) ? off : src.size();
  while (p < src.size() && src[p] != '\n') ++p;
  if (p < src.size() && src[p] == '\n') ++p;
  return p;
}

[[nodiscard]] inline std::string lineIndentAt(std::string_view src, std::uint64_t off) {
  const std::uint64_t ls = lineStartOffset(src, off);
  std::uint64_t p = ls;
  while (p < src.size() && (src[p] == ' ' || src[p] == '\t')) ++p;
  return std::string(src.substr(ls, p - ls));
}

[[nodiscard]] inline std::optional<std::size_t> findTokenAtSpan(const ast::TokenStream& stream,
                                                                ast::SyntaxSpan sel) noexcept {
  std::optional<std::size_t> fallback;
  for (std::size_t i = 0; i < stream.tokens.size(); ++i) {
    const auto& t = stream.tokens[i];
    if (t.kind == ast::TriviaTokenKind::Eof) break;
    const bool matches = sel.isEmpty()
                             ? (t.span.start <= sel.start && sel.start <= t.span.end)
                             : (t.span.start <= sel.start && sel.end <= t.span.end);
    if (!matches) continue;
    if (t.kind == ast::TriviaTokenKind::Identifier) return i;
    if (!fallback.has_value()) fallback = i;
  }
  return fallback;
}

[[nodiscard]] inline std::vector<std::string> splitTopLevelComma(std::string_view text) {
  std::vector<std::string> parts;
  int p = 0, b = 0, br = 0;
  std::size_t start = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '(') ++p;
    else if (c == ')' && p > 0) --p;
    else if (c == '[') ++b;
    else if (c == ']' && b > 0) --b;
    else if (c == '{') ++br;
    else if (c == '}' && br > 0) --br;
    else if (c == ',' && p == 0 && b == 0 && br == 0) {
      const std::string_view chunk = trimSv(text.substr(start, i - start));
      if (!chunk.empty()) parts.emplace_back(chunk);
      start = i + 1;
    }
  }
  const std::string_view tail = trimSv(text.substr(start));
  if (!tail.empty()) parts.emplace_back(tail);
  return parts;
}

[[nodiscard]] inline bool identifierAppearsInText(std::string_view haystack,
                                                  std::string_view needle) {
  if (needle.empty()) return false;
  const ast::TokenStream ts = ast::tokenizeWithTrivia(haystack, ast::SyntaxLexProfile::odin());
  for (const auto& t : ts.tokens) {
    if (t.kind == ast::TriviaTokenKind::Identifier && t.text(haystack) == needle) return true;
  }
  return false;
}

[[nodiscard]] inline ast::ExprPrecedence classifyOdinPrecedence(std::string_view expr) {
  const ast::TokenStream ts = ast::tokenizeWithTrivia(expr, ast::SyntaxLexProfile::odin());
  ast::ExprPrecedence loosest = ast::ExprPrecedence::Atom;
  int p = 0, b = 0, br = 0;
  for (std::size_t i = 0; i < ts.tokens.size(); ++i) {
    const auto& t = ts.tokens[i];
    if (t.kind == ast::TriviaTokenKind::Eof) break;
    if (t.kind == ast::TriviaTokenKind::LParen) { ++p; continue; }
    if (t.kind == ast::TriviaTokenKind::RParen) { if (p > 0) --p; continue; }
    if (t.kind == ast::TriviaTokenKind::LBracket) { ++b; continue; }
    if (t.kind == ast::TriviaTokenKind::RBracket) { if (b > 0) --b; continue; }
    if (t.kind == ast::TriviaTokenKind::LBrace) { ++br; continue; }
    if (t.kind == ast::TriviaTokenKind::RBrace) { if (br > 0) --br; continue; }
    if (p != 0 || b != 0 || br != 0) continue;
    if (t.kind == ast::TriviaTokenKind::Operator) {
      const std::string_view op = t.text(expr);
      const ast::ExprPrecedence pr =
          (i == 0 && (op == "-" || op == "!" || op == "~" || op == "&"))
              ? ast::ExprPrecedence::Unary
              : ast::operatorPrecedence(op);
      if (static_cast<std::uint8_t>(pr) < static_cast<std::uint8_t>(loosest)) loosest = pr;
    } else if (t.kind == ast::TriviaTokenKind::Identifier && t.text(expr) == "or_else") {
      if (static_cast<std::uint8_t>(ast::ExprPrecedence::LogicalOr) <
          static_cast<std::uint8_t>(loosest)) {
        loosest = ast::ExprPrecedence::LogicalOr;
      }
    }
  }
  return loosest;
}

[[nodiscard]] inline std::pair<ast::ExprPrecedence, std::pair<ast::ParentSlot, bool>>
detectOuterContextAtToken(const ast::TokenStream& ts,
                          std::string_view src,
                          std::size_t tokIdx) noexcept {
  ast::ExprPrecedence outerPrec = ast::ExprPrecedence::Lowest;
  ast::ParentSlot slot = ast::ParentSlot::Standalone;
  bool isAssoc = true;

  if (tokIdx + 1 < ts.tokens.size()) {
    const auto& next = ts.tokens[tokIdx + 1];
    if (next.kind == ast::TriviaTokenKind::Dot) {
      return {ast::ExprPrecedence::PostfixMember, {ast::ParentSlot::MemberBase, true}};
    }
    if (next.kind == ast::TriviaTokenKind::Operator) {
      const std::string_view op = next.text(src);
      const ast::ExprPrecedence pr = ast::operatorPrecedence(op);
      if (static_cast<std::uint8_t>(pr) > static_cast<std::uint8_t>(outerPrec)) {
        outerPrec = pr;
        slot = ast::ParentSlot::LeftOperand;
        isAssoc = (op == "+" || op == "*" || op == "&&" || op == "||" || op == "&" || op == "|");
      }
    }
  }
  if (tokIdx > 0) {
    const auto& prev = ts.tokens[tokIdx - 1];
    if (prev.kind == ast::TriviaTokenKind::Operator) {
      const std::string_view op = prev.text(src);
      const bool prevIsUnary =
          (tokIdx == 1 || ts.tokens[tokIdx - 2].kind == ast::TriviaTokenKind::LParen ||
           ts.tokens[tokIdx - 2].kind == ast::TriviaTokenKind::Operator ||
           ts.tokens[tokIdx - 2].kind == ast::TriviaTokenKind::Comma ||
           ts.tokens[tokIdx - 2].kind == ast::TriviaTokenKind::Semicolon);
      const ast::ExprPrecedence pr =
          prevIsUnary ? ast::ExprPrecedence::Unary : ast::operatorPrecedence(op);
      if (static_cast<std::uint8_t>(pr) > static_cast<std::uint8_t>(outerPrec)) {
        outerPrec = pr;
        slot = prevIsUnary ? ast::ParentSlot::UnaryOperand : ast::ParentSlot::RightOperand;
        isAssoc = (op == "+" || op == "*" || op == "&&" || op == "||" || op == "&" || op == "|");
      }
    }
  }
  return {outerPrec, {slot, isAssoc}};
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
      int p = 0, b = 0, br = 0;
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
