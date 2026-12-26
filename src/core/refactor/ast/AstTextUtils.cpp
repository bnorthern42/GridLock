/**
 * @file AstTextUtils.cpp
 * @brief Implementation of shared AST text, line, token-lookup, comma-split, and precedence utils.
 */

#include "AstTextUtils.hpp"

namespace gridlock::core::refactor::ast {

std::string_view trimSv(std::string_view s) noexcept {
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

SyntaxSpan trimSpan(std::string_view src, SyntaxSpan span) noexcept {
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

std::uint64_t lineStartOffset(std::string_view src, std::uint64_t off) noexcept {
  std::uint64_t p = (off <= src.size()) ? off : src.size();
  while (p > 0 && src[p - 1] != '\n') --p;
  return p;
}

std::uint64_t lineEndWithNewline(std::string_view src, std::uint64_t off) noexcept {
  std::uint64_t p = (off <= src.size()) ? off : src.size();
  while (p < src.size() && src[p] != '\n') ++p;
  if (p < src.size() && src[p] == '\n') ++p;
  return p;
}

std::string lineIndentAt(std::string_view src, std::uint64_t off) {
  const std::uint64_t ls = lineStartOffset(src, off);
  std::uint64_t p = ls;
  while (p < src.size() && (src[p] == ' ' || src[p] == '\t')) ++p;
  return std::string(src.substr(ls, p - ls));
}

std::optional<std::size_t> findTokenAtSpan(const TokenStream& stream,
                                           SyntaxSpan sel,
                                           bool preferLifetime) noexcept {
  std::optional<std::size_t> fallback;
  for (std::size_t i = 0; i < stream.tokens.size(); ++i) {
    const auto& t = stream.tokens[i];
    if (t.kind == TriviaTokenKind::Eof) break;
    const bool matches = sel.isEmpty()
                             ? (t.span.start <= sel.start && sel.start <= t.span.end)
                             : (t.span.start <= sel.start && sel.end <= t.span.end);
    if (!matches) continue;
    if (t.kind == TriviaTokenKind::Identifier ||
        (preferLifetime && t.kind == TriviaTokenKind::Lifetime)) {
      return i;
    }
    if (!fallback.has_value()) fallback = i;
  }
  return fallback;
}

std::vector<std::string> splitTopLevelComma(std::string_view text, bool trackAngles) {
  std::vector<std::string> parts;
  int p = 0;
  int b = 0;
  int br = 0;
  int a = 0;
  std::size_t start = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '(') ++p;
    else if (c == ')' && p > 0) --p;
    else if (c == '[') ++b;
    else if (c == ']' && b > 0) --b;
    else if (c == '{') ++br;
    else if (c == '}' && br > 0) --br;
    else if (trackAngles && c == '<') ++a;
    else if (trackAngles && c == '>' && a > 0) --a;
    else if (c == ',' && p == 0 && b == 0 && br == 0 && a == 0) {
      const std::string_view chunk = trimSv(text.substr(start, i - start));
      if (!chunk.empty()) parts.emplace_back(chunk);
      start = i + 1;
    }
  }
  const std::string_view tail = trimSv(text.substr(start));
  if (!tail.empty()) parts.emplace_back(tail);
  return parts;
}

bool identifierAppearsInText(std::string_view haystack,
                             std::string_view needle,
                             const SyntaxLexProfile& profile,
                             bool matchLifetime) {
  if (needle.empty()) return false;
  const TokenStream ts = tokenizeWithTrivia(haystack, profile);
  for (const auto& t : ts.tokens) {
    if ((t.kind == TriviaTokenKind::Identifier ||
         (matchLifetime && t.kind == TriviaTokenKind::Lifetime)) &&
        t.text(haystack) == needle) {
      return true;
    }
  }
  return false;
}

ExprPrecedence classifyExpressionPrecedence(std::string_view expr,
                                            const ExprPrecedenceOptions& opts) {
  const TokenStream ts = tokenizeWithTrivia(expr, opts.lexProfile);
  ExprPrecedence loosest = ExprPrecedence::Atom;
  int p = 0;
  int b = 0;
  int br = 0;
  for (std::size_t i = 0; i < ts.tokens.size(); ++i) {
    const auto& t = ts.tokens[i];
    if (t.kind == TriviaTokenKind::Eof) break;
    if (t.kind == TriviaTokenKind::LParen) { ++p; continue; }
    if (t.kind == TriviaTokenKind::RParen) { if (p > 0) --p; continue; }
    if (t.kind == TriviaTokenKind::LBracket) { ++b; continue; }
    if (t.kind == TriviaTokenKind::RBracket) { if (b > 0) --b; continue; }
    if (t.kind == TriviaTokenKind::LBrace) { ++br; continue; }
    if (t.kind == TriviaTokenKind::RBrace) { if (br > 0) --br; continue; }
    if (p != 0 || b != 0 || br != 0) continue;

    if (t.kind == TriviaTokenKind::Operator) {
      const std::string_view op = t.text(expr);
      const bool isUnary =
          i == 0 && (op == "-" || op == "!" || op == "&" || (opts.unaryTilde && op == "~") ||
                     (opts.unaryStar && op == "*"));
      const ExprPrecedence pr = isUnary ? ExprPrecedence::Unary : operatorPrecedence(op);
      if (static_cast<std::uint8_t>(pr) < static_cast<std::uint8_t>(loosest)) {
        loosest = pr;
      }
    } else if (opts.keywordPrecedence && t.kind == TriviaTokenKind::Identifier) {
      if (const auto kwPr = opts.keywordPrecedence(t.text(expr));
          kwPr.has_value() && static_cast<std::uint8_t>(*kwPr) < static_cast<std::uint8_t>(loosest)) {
        loosest = *kwPr;
      }
    }
  }
  return loosest;
}

std::pair<ExprPrecedence, std::pair<ParentSlot, bool>> detectOuterContextAtToken(
    const TokenStream& ts,
    std::string_view src,
    std::size_t tokIdx,
    bool caretIsAssoc) noexcept {
  auto isAssocOp = [caretIsAssoc](std::string_view op) noexcept {
    if (op == "+" || op == "*" || op == "&&" || op == "||" || op == "&" || op == "|") return true;
    return caretIsAssoc && op == "^";
  };

  ExprPrecedence outerPrec = ExprPrecedence::Lowest;
  ParentSlot slot = ParentSlot::Standalone;
  bool isAssoc = true;

  if (tokIdx + 1 < ts.tokens.size()) {
    const auto& next = ts.tokens[tokIdx + 1];
    if (next.kind == TriviaTokenKind::Dot) {
      return {ExprPrecedence::PostfixMember, {ParentSlot::MemberBase, true}};
    }
    if (next.kind == TriviaTokenKind::Operator) {
      const std::string_view op = next.text(src);
      const ExprPrecedence pr = operatorPrecedence(op);
      if (static_cast<std::uint8_t>(pr) > static_cast<std::uint8_t>(outerPrec)) {
        outerPrec = pr;
        slot = ParentSlot::LeftOperand;
        isAssoc = isAssocOp(op);
      }
    }
  }
  if (tokIdx > 0) {
    const auto& prev = ts.tokens[tokIdx - 1];
    if (prev.kind == TriviaTokenKind::Operator) {
      const std::string_view op = prev.text(src);
      const bool prevIsUnary =
          (tokIdx == 1 || ts.tokens[tokIdx - 2].kind == TriviaTokenKind::LParen ||
           ts.tokens[tokIdx - 2].kind == TriviaTokenKind::Operator ||
           ts.tokens[tokIdx - 2].kind == TriviaTokenKind::Comma ||
           ts.tokens[tokIdx - 2].kind == TriviaTokenKind::Semicolon);
      const ExprPrecedence pr = prevIsUnary ? ExprPrecedence::Unary : operatorPrecedence(op);
      if (static_cast<std::uint8_t>(pr) > static_cast<std::uint8_t>(outerPrec)) {
        outerPrec = pr;
        slot = prevIsUnary ? ParentSlot::UnaryOperand : ParentSlot::RightOperand;
        isAssoc = isAssocOp(op);
      }
    }
  }
  return {outerPrec, {slot, isAssoc}};
}

}  // namespace gridlock::core::refactor::ast
