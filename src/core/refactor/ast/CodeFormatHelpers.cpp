/**
 * @file CodeFormatHelpers.cpp
 * @brief Implementation of precedence parenthesizer, fresh identifier generator, and block re-indenter.
 */

#include "CodeFormatHelpers.hpp"

#include <algorithm>
#include <limits>

namespace gridlock::core::refactor::ast {

namespace {

[[nodiscard]] std::string_view trimAsciiWhitespace(std::string_view s) noexcept {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

[[nodiscard]] bool hasBalancedOuterParens(std::string_view trimmed) noexcept {
  if (trimmed.size() < 2 || trimmed.front() != '(' || trimmed.back() != ')') return false;
  int depth = 0;
  bool inSingle = false;
  bool inDouble = false;
  for (std::size_t i = 0; i < trimmed.size(); ++i) {
    const char c = trimmed[i];
    if ((inSingle || inDouble) && c == '\\' && i + 1 < trimmed.size()) {
      ++i;
      continue;
    }
    if (!inDouble && c == '\'') {
      inSingle = !inSingle;
      continue;
    }
    if (!inSingle && c == '"') {
      inDouble = !inDouble;
      continue;
    }
    if (inSingle || inDouble) continue;
    if (c == '(') {
      ++depth;
    } else if (c == ')') {
      --depth;
      if (depth == 0 && i + 1 < trimmed.size()) {
        // Closed before the final character, e.g. `(a + b) + (c + d)`.
        return false;
      }
      if (depth < 0) return false;
    }
  }
  return depth == 0;
}

[[nodiscard]] bool isKeywordInList(std::string_view candidate,
                                   const std::vector<std::string_view>& keywords) noexcept {
  return std::find(keywords.begin(), keywords.end(), candidate) != keywords.end();
}

[[nodiscard]] std::size_t leadingIndentColumns(std::string_view line,
                                               std::uint32_t tabWidth) noexcept {
  std::size_t cols = 0;
  const std::size_t w = (tabWidth > 0) ? tabWidth : 4u;
  for (char c : line) {
    if (c == ' ') ++cols;
    else if (c == '\t') cols += w;
    else break;
  }
  return cols;
}

[[nodiscard]] std::string_view stripLeadingIndent(std::string_view line) noexcept {
  std::size_t i = 0;
  while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
  return line.substr(i);
}

}  // namespace

ExprPrecedence operatorPrecedence(std::string_view op) noexcept {
  if (op == "=" || op == "+=" || op == "-=" || op == "*=" || op == "/=" || op == "%=" ||
      op == "&=" || op == "|=" || op == "^=" || op == "<<=" || op == ">>=") {
    return ExprPrecedence::Assignment;
  }
  if (op == ".." || op == "..=" || op == "..<") return ExprPrecedence::Range;
  if (op == "||" || op == "or") return ExprPrecedence::LogicalOr;
  if (op == "&&" || op == "and") return ExprPrecedence::LogicalAnd;
  if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=") {
    return ExprPrecedence::Comparison;
  }
  if (op == "|") return ExprPrecedence::BitOr;
  if (op == "^") return ExprPrecedence::BitXor;
  if (op == "&") return ExprPrecedence::BitAnd;
  if (op == "<<" || op == ">>") return ExprPrecedence::Shift;
  if (op == "+" || op == "-") return ExprPrecedence::Additive;
  if (op == "*" || op == "/" || op == "%") return ExprPrecedence::Multiplicative;
  if (op == "as") return ExprPrecedence::Cast;
  if (op == "!" || op == "~" || op == "&mut") return ExprPrecedence::Unary;
  if (op == "." || op == "()" || op == "[]" || op == "?") return ExprPrecedence::PostfixMember;
  return ExprPrecedence::Atom;
}

bool needsParentheses(ExprPrecedence innerPrec,
                      ExprPrecedence outerPrec,
                      ParentSlot slot,
                      bool isOuterAssociative) noexcept {
  if (slot == ParentSlot::Standalone || innerPrec == ExprPrecedence::Atom) return false;
  if (slot == ParentSlot::MemberBase) {
    return static_cast<std::uint8_t>(innerPrec) <
           static_cast<std::uint8_t>(ExprPrecedence::PostfixMember);
  }
  if (slot == ParentSlot::UnaryOperand) {
    return static_cast<std::uint8_t>(innerPrec) < static_cast<std::uint8_t>(ExprPrecedence::Unary);
  }
  const auto innerVal = static_cast<std::uint8_t>(innerPrec);
  const auto outerVal = static_cast<std::uint8_t>(outerPrec);
  if (innerVal < outerVal) return true;
  if (innerVal == outerVal && slot == ParentSlot::RightOperand && !isOuterAssociative) {
    return true;
  }
  return false;
}

std::string parenthesizeExpression(std::string_view exprText,
                                   ExprPrecedence innerPrec,
                                   ExprPrecedence outerPrec,
                                   ParentSlot slot,
                                   bool isOuterAssociative) {
  const std::string_view trimmed = trimAsciiWhitespace(exprText);
  if (trimmed.empty()) return {};
  if (!needsParentheses(innerPrec, outerPrec, slot, isOuterAssociative) ||
      hasBalancedOuterParens(trimmed)) {
    return std::string(trimmed);
  }
  std::string out;
  out.reserve(trimmed.size() + 2u);
  out.push_back('(');
  out.append(trimmed);
  out.push_back(')');
  return out;
}

std::string generateFreshName(std::string_view baseName,
                              const std::unordered_set<std::string>& occupiedNames,
                              const std::vector<std::string_view>& keywords) {
  std::string base = baseName.empty() ? std::string("extracted") : std::string(baseName);
  if (!occupiedNames.contains(base) && !isKeywordInList(base, keywords)) {
    return base;
  }
  for (std::size_t suffix = 1; suffix < 100000u; ++suffix) {
    std::string candidate = base + "_" + std::to_string(suffix);
    if (!occupiedNames.contains(candidate) && !isKeywordInList(candidate, keywords)) {
      return candidate;
    }
  }
  return base + "_tmp";
}

std::string reindentBlock(std::string_view blockText,
                          std::string_view targetIndent,
                          const IndentationStyle& style,
                          std::string_view lineEnding) {
  if (blockText.empty()) return {};
  const std::uint32_t width = (style.width > 0) ? style.width : 4u;
  const bool trailingNewline = blockText.ends_with('\n');

  std::vector<std::string_view> lines;
  std::size_t pos = 0;
  while (pos < blockText.size()) {
    const std::size_t nl = blockText.find('\n', pos);
    const std::size_t end = (nl == std::string_view::npos) ? blockText.size() : nl;
    std::string_view ln = blockText.substr(pos, end - pos);
    if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
    lines.push_back(ln);
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }

  std::size_t minCols = (std::numeric_limits<std::size_t>::max)();
  for (std::string_view ln : lines) {
    if (stripLeadingIndent(ln).empty()) continue;
    minCols = (std::min)(minCols, leadingIndentColumns(ln, width));
  }
  if (minCols == (std::numeric_limits<std::size_t>::max)()) minCols = 0;

  const std::string unit = style.unit();
  std::string out;
  out.reserve(blockText.size() + lines.size() * targetIndent.size());
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::string_view content = stripLeadingIndent(lines[i]);
    if (!content.empty()) {
      const std::size_t cols = leadingIndentColumns(lines[i], width);
      const std::size_t relCols = (cols > minCols) ? (cols - minCols) : 0u;
      const std::size_t relLevels = relCols / width;
      const std::size_t remSpaces = relCols % width;
      out.append(targetIndent);
      for (std::size_t lv = 0; lv < relLevels; ++lv) out.append(unit);
      if (!style.useTabs && remSpaces > 0) out.append(remSpaces, ' ');
      out.append(content);
    }
    if (i + 1 < lines.size() || trailingNewline) {
      out.append(lineEnding);
    }
  }
  return out;
}

}  // namespace gridlock::core::refactor::ast
