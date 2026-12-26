/**
 * @file CodeFormatHelpers.hpp
 * @brief Smart non-colliding identifier generator, precedence-aware expression parenthesizer,
 *        and tab/space-preserving block re-indenter shared across AST refactoring engines.
 */

#pragma once

#include "SyntaxSpan.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace gridlock::core::refactor::ast {

/** @brief Expression precedence tiers ordered from loosest (`Lowest`) to tightest (`Atom`). */
enum class ExprPrecedence : std::uint8_t {
  Lowest = 0,
  Assignment = 10,
  Range = 20,
  LogicalOr = 30,
  LogicalAnd = 40,
  Comparison = 50,
  BitOr = 60,
  BitXor = 70,
  BitAnd = 80,
  Shift = 90,
  Additive = 100,
  Multiplicative = 110,
  Cast = 120,
  Unary = 130,
  PostfixMember = 140,
  Atom = 150,
};

/** @brief Position where a substituted sub-expression is placed inside its parent expression. */
enum class ParentSlot : std::uint8_t {
  LeftOperand,
  RightOperand,
  UnaryOperand,
  MemberBase,
  Standalone,
};

/** @brief Maps a binary/unary operator token (`"+"`, `"*"`, `"&&"`, etc.) to its precedence tier. */
[[nodiscard]] ExprPrecedence operatorPrecedence(std::string_view op) noexcept;

/** @brief Returns true if an expression of @p innerPrec requires parentheses in @p outerPrec / @p slot. */
[[nodiscard]] bool needsParentheses(ExprPrecedence innerPrec,
                                    ExprPrecedence outerPrec,
                                    ParentSlot slot,
                                    bool isOuterAssociative = true) noexcept;

/**
 * @brief Wraps @p exprText in `(...)` only when required by operator precedence and slot,
 *        never double-wrapping expressions already enclosed by balanced outer parentheses.
 */
[[nodiscard]] std::string parenthesizeExpression(std::string_view exprText,
                                                 ExprPrecedence innerPrec,
                                                 ExprPrecedence outerPrec,
                                                 ParentSlot slot,
                                                 bool isOuterAssociative = true);

/**
 * @brief Generates a fresh non-colliding identifier (`baseName`, `baseName_1`, `baseName_2`, ...)
 *        that avoids every symbol in @p occupiedNames and every keyword in @p keywords.
 */
[[nodiscard]] std::string generateFreshName(std::string_view baseName,
                                            const std::unordered_set<std::string>& occupiedNames,
                                            const std::vector<std::string_view>& keywords = {});

/**
 * @brief Re-indents a multi-line code block to @p targetIndent while preserving relative nesting
 *        under @p style (tabs vs N spaces), clean blank lines, and @p lineEnding (`\n` or `\r\n`).
 */
[[nodiscard]] std::string reindentBlock(std::string_view blockText,
                                        std::string_view targetIndent,
                                        const IndentationStyle& style,
                                        std::string_view lineEnding = "\n");

}  // namespace gridlock::core::refactor::ast
