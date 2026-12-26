/**
 * @file PolyglotLexicalUtils.hpp
 * @brief Shared lexical tokenization, keyword validation, balanced-expression checks, and
 *        enclosing-function scope helpers for Rust, Zig, and Odin refactoring providers.
 */

#pragma once

#include "../RefactorTypes.hpp"

#include <QByteArray>
#include <QByteArrayView>
#include <QStringView>

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor {

/** @brief Lexical mode controlling comments, raw strings, lifetimes, and keyword tables. */
enum class PolyglotLexMode : std::uint8_t {
  Rust,
  Zig,
  Odin,
};

/** @brief Lexical category for code tokens outside comments and string literals. */
enum class LexTokenKind : std::uint8_t {
  Identifier,
  Lifetime,
  Builtin,
  Punct,
  Other,
};

/** @brief Single code token slice `[begin, end)` in UTF-8 byte offsets. */
struct LexToken {
  std::uint64_t begin = 0;
  std::uint64_t end = 0;
  LexTokenKind kind = LexTokenKind::Other;
};

/** @brief Enclosing function or procedure scope located purely via lexical token scanning. */
struct EnclosingFuncScope {
  std::uint64_t declStart = 0;
  std::uint64_t paramOpenParen = 0;
  std::uint64_t paramCloseParen = 0;
  std::uint64_t bodyOpenBrace = 0;
  std::uint64_t bodyCloseBrace = 0;
};

/** @brief Tokenizes @p utf8 skipping all comments and string/char literals per @p mode. */
[[nodiscard]] std::vector<LexToken> tokenizePolyglotCode(QByteArrayView utf8, PolyglotLexMode mode);

/** @brief Returns true when @p word is a reserved keyword in @p mode. */
[[nodiscard]] bool isPolyglotKeyword(std::string_view word, PolyglotLexMode mode) noexcept;

/** @brief Returns true when @p name is a legal non-keyword identifier for @p mode. */
[[nodiscard]] bool isValidPolyglotIdentifier(QStringView name, PolyglotLexMode mode) noexcept;

/** @brief Finds the code token at or strictly enclosing @p selection, if any. */
[[nodiscard]] std::optional<std::size_t> findIdentifierTokenAtSelection(
    const std::vector<LexToken>& tokens,
    const ByteRange& selection) noexcept;

/** @brief Finds the innermost enclosing `fn` (Rust/Zig) or `proc` (Odin) containing @p offset. */
[[nodiscard]] std::optional<EnclosingFuncScope> findEnclosingFuncScope(
    QByteArrayView utf8,
    const std::vector<LexToken>& tokens,
    std::uint64_t offset,
    PolyglotLexMode mode);

/** @brief Returns true when @p selection is a non-empty balanced expression (no split tokens/top-level ';'). */
[[nodiscard]] bool isBalancedExpressionSelection(QByteArrayView utf8,
                                                 const std::vector<LexToken>& tokens,
                                                 const ByteRange& selection);

/** @brief Returns the byte offset of the start of the line containing @p offset. */
[[nodiscard]] std::uint64_t polyglotLineStartAt(QByteArrayView utf8, std::uint64_t offset) noexcept;

/** @brief Returns leading spaces/tabs of the line containing @p offset. */
[[nodiscard]] QByteArray polyglotLineIndentAt(QByteArrayView utf8, std::uint64_t offset);

/** @brief Detects dominant line ending (`"\r\n"` vs `"\n"`). */
[[nodiscard]] QByteArray detectPolyglotEol(QByteArrayView utf8);

}  // namespace gridlock::core::refactor
