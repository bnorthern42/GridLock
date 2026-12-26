/**
 * @file SyntaxSpan.hpp
 * @brief Exact UTF-8 byte spans, trivia-preserving token streams, indentation/line-ending
 *        detectors, balanced delimiter matching, and language-neutral literal/comment skippers.
 */

#pragma once

#include "../RefactorTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::refactor::ast {

/** @brief Half-open UTF-8 byte span `[start, end)` paired with 0-based `(line, col)`. */
struct SyntaxSpan {
  std::uint64_t start = 0;
  std::uint64_t end = 0;
  std::uint32_t line = 0;
  std::uint32_t col = 0;

  [[nodiscard]] constexpr bool isEmpty() const noexcept { return start == end; }
  [[nodiscard]] constexpr bool isValid() const noexcept { return start <= end; }
  [[nodiscard]] constexpr std::uint64_t length() const noexcept {
    return (end >= start) ? (end - start) : 0u;
  }
  [[nodiscard]] constexpr bool contains(std::uint64_t byteOffset) const noexcept {
    return isValid() && byteOffset >= start && byteOffset < end;
  }
  [[nodiscard]] constexpr bool contains(const SyntaxSpan& other) const noexcept {
    return isValid() && other.isValid() && start <= other.start && other.end <= end;
  }
  [[nodiscard]] constexpr bool overlaps(const SyntaxSpan& other) const noexcept {
    if (!isValid() || !other.isValid()) return false;
    if (isEmpty() && other.isEmpty()) return start == other.start;
    if (isEmpty()) return start >= other.start && start < other.end;
    if (other.isEmpty()) return other.start >= start && other.start < end;
    return start < other.end && other.start < end;
  }
  [[nodiscard]] constexpr ByteRange toByteRange() const noexcept {
    return ByteRange{ByteOffset{start}, ByteOffset{end}};
  }
  [[nodiscard]] static constexpr SyntaxSpan fromByteRange(const ByteRange& r,
                                                          std::uint32_t ln = 0,
                                                          std::uint32_t c = 0) noexcept {
    return SyntaxSpan{r.begin.value, r.end.value, ln, c};
  }
  [[nodiscard]] constexpr std::string_view slice(std::string_view source) const noexcept {
    if (!isValid() || start > source.size()) return {};
    const std::size_t clampedEnd = (end <= source.size()) ? static_cast<std::size_t>(end) : source.size();
    return source.substr(static_cast<std::size_t>(start),
                         clampedEnd - static_cast<std::size_t>(start));
  }

  constexpr bool operator==(const SyntaxSpan&) const noexcept = default;
};

/** @brief Non-code trivia category attached to leading/trailing token slots. */
enum class TriviaKind : std::uint8_t {
  Whitespace,
  Newline,
  LineComment,
  BlockComment,
  DocComment,
};

/** @brief Single trivia piece (whitespace, newline, or comment) with exact byte span. */
struct TriviaPiece {
  TriviaKind kind = TriviaKind::Whitespace;
  SyntaxSpan span;

  constexpr bool operator==(const TriviaPiece&) const noexcept = default;
};

/** @brief Language-agnostic code token kind preserving delimiters and literal boundaries. */
enum class TriviaTokenKind : std::uint8_t {
  Identifier,
  Keyword,
  Number,
  String,
  RawString,
  Char,
  Lifetime,
  Builtin,
  Operator,
  Punct,
  LParen,
  RParen,
  LBracket,
  RBracket,
  LBrace,
  RBrace,
  Semicolon,
  Comma,
  Colon,
  Dot,
  Arrow,
  FatArrow,
  Eof,
  Unknown,
};

/** @brief Code token carrying flat index ranges into `TokenStream::trivia` (zero heap allocs/token). */
struct TriviaPreservingToken {
  TriviaTokenKind kind = TriviaTokenKind::Unknown;
  SyntaxSpan span;
  std::uint32_t leadingTriviaBegin = 0;
  std::uint32_t leadingTriviaEnd = 0;
  std::uint32_t trailingTriviaBegin = 0;
  std::uint32_t trailingTriviaEnd = 0;

  [[nodiscard]] constexpr std::string_view text(std::string_view source) const noexcept {
    return span.slice(source);
  }
};

/** @brief Flat token and trivia stream with O(log N) byte-offset to `(line, col)` lookup. */
struct TokenStream {
  std::vector<TriviaPreservingToken> tokens;
  std::vector<TriviaPiece> trivia;
  std::vector<std::uint64_t> lineStarts;

  [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> lineColAt(
      std::uint64_t byteOffset) const noexcept;
  [[nodiscard]] SyntaxSpan spanFromBytes(std::uint64_t start, std::uint64_t end) const noexcept;
  [[nodiscard]] SyntaxSpan fullSpanOf(const TriviaPreservingToken& token) const noexcept;
};

/** @brief Slash-star block comment scanning behavior. */
enum class BlockCommentStyle : std::uint8_t {
  None,
  NonNested,
  Nested,
};

/** @brief Raw or multiline string literal scanning style. */
enum class RawStringStyle : std::uint8_t {
  None,
  HashDelimited,        ///< Prefixed `r"..."`, `r#"..."#`, `br#"..."#`, `cr#"..."#`.
  BacktickLiteral,      ///< Backtick-delimited `` `...` `` raw string.
  LinePrefixBackslash,  ///< Leading `\\...` line-terminated multiline string slice.
};

/** @brief Single-quote disambiguation between character literals and tick-prefixed lifetimes. */
enum class SingleQuoteRole : std::uint8_t {
  CharLiteral,
  CharOrLifetimeTick,
};

/** @brief `@`-prefixed token scanning behavior (`@"..."` quoted identifiers and/or `@name` builtins). */
enum class AtIdentifierStyle : std::uint8_t {
  None,
  QuotedIdent,
  BuiltinCall,
  QuotedOrBuiltin,
};

/** @brief Composable language-neutral lexer capability descriptors for `tokenizeWithTrivia`. */
struct SyntaxLexProfile {
  BlockCommentStyle blockComments = BlockCommentStyle::NonNested;
  RawStringStyle rawStrings = RawStringStyle::None;
  SingleQuoteRole singleQuotes = SingleQuoteRole::CharLiteral;
  AtIdentifierStyle atIdentifiers = AtIdentifierStyle::None;
  bool rawHashIdentifiers = false;  ///< Recognizes `r#ident` raw identifier escapes.
  bool bytePrefixQuotes = true;     ///< Recognizes `b"..."` / `c"..."` / `b'...'` prefixed literals.

  [[nodiscard]] static constexpr SyntaxLexProfile generic() noexcept {
    return SyntaxLexProfile{};
  }

  constexpr bool operator==(const SyntaxLexProfile&) const noexcept = default;
};

/** @brief Detected source indentation style (tabs vs N spaces). */
struct IndentationStyle {
  bool useTabs = false;
  std::uint32_t width = 4;

  [[nodiscard]] std::string unit() const {
    return useTabs ? std::string("\t") : std::string(width > 0 ? width : 4u, ' ');
  }

  constexpr bool operator==(const IndentationStyle&) const noexcept = default;
};

/** @brief Tokenizes @p source attaching leading/trailing trivia without regexes. */
[[nodiscard]] TokenStream tokenizeWithTrivia(
    std::string_view source,
    const SyntaxLexProfile& profile = SyntaxLexProfile::generic());

/** @brief Detects dominant indentation (tabs vs space width) from @p source. */
[[nodiscard]] IndentationStyle detectIndentation(std::string_view source) noexcept;

/** @brief Detects dominant line ending (`"\r\n"` vs `"\n"`) from @p source. */
[[nodiscard]] std::string_view detectLineEnding(std::string_view source) noexcept;

/** @brief Matches `()`, `[]`, or `{}` starting at @p openTokenIdx inside @p stream. */
[[nodiscard]] std::optional<std::size_t> findMatchingDelimiter(const TokenStream& stream,
                                                               std::size_t openTokenIdx) noexcept;

/** @brief Skips a `//...` line comment starting at @p pos, returning byte index at `\r`/`\n`/EOF. */
[[nodiscard]] std::size_t skipLineComment(std::string_view src, std::size_t pos) noexcept;

/** @brief Skips a C-style block comment starting at @p pos (supporting nesting when @p nested is true). */
[[nodiscard]] std::size_t skipBlockComment(std::string_view src,
                                           std::size_t pos,
                                           bool nested) noexcept;

/** @brief Skips a quoted/raw/multiline string or char literal starting at @p pos per @p profile. */
[[nodiscard]] std::size_t skipStringLiteral(std::string_view src,
                                            std::size_t pos,
                                            const SyntaxLexProfile& profile,
                                            bool* outWasRawString = nullptr) noexcept;

}  // namespace gridlock::core::refactor::ast
