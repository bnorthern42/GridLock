/**
 * @file TokenCursor.hpp
 * @brief Shared CRTP cursor mixin eliminating duplicated token-stream accessors across
 *        language parser implementations.
 */

#pragma once

#include "SyntaxSpan.hpp"

#include <cstddef>
#include <string_view>

namespace gridlock::core::refactor::ast {

/**
 * @class TokenCursorMixin
 * @brief Zero-overhead CRTP base providing `codeTokenCount`, `tok`, `text`, `isWord`,
 *        `isOp`, `isBuiltin`, and `sameLine` over a derived parser's `m_src` / `m_out.tokens`.
 */
template <typename Derived>
class TokenCursorMixin {
 protected:
  [[nodiscard]] std::size_t codeTokenCount() const noexcept {
    const auto& toks = static_cast<const Derived*>(this)->m_out.tokens.tokens;
    if (toks.empty()) return 0;
    const std::size_t n = toks.size();
    return (toks.back().kind == TriviaTokenKind::Eof) ? (n - 1) : n;
  }

  [[nodiscard]] const TriviaPreservingToken& tok(std::size_t i) const noexcept {
    return static_cast<const Derived*>(this)->m_out.tokens.tokens[i];
  }

  [[nodiscard]] std::string_view text(std::size_t i) const noexcept {
    return tok(i).text(static_cast<const Derived*>(this)->m_src);
  }

  [[nodiscard]] bool isWord(std::size_t i, std::size_t end, std::string_view w) const noexcept {
    return i < end && tok(i).kind == TriviaTokenKind::Identifier && text(i) == w;
  }

  [[nodiscard]] bool isOp(std::size_t i, std::size_t end, std::string_view op) const noexcept {
    return i < end && tok(i).kind == TriviaTokenKind::Operator && text(i) == op;
  }

  [[nodiscard]] bool isBuiltin(std::size_t i, std::size_t end, std::string_view b) const noexcept {
    return i < end && tok(i).kind == TriviaTokenKind::Builtin && text(i) == b;
  }

  [[nodiscard]] bool sameLine(std::size_t a, std::size_t b) const noexcept {
    return tok(a).span.line == tok(b).span.line;
  }
};

}  // namespace gridlock::core::refactor::ast
