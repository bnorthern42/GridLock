/**
 * @file SyntaxSpan.cpp
 * @brief Implementation of zero-regex trivia-preserving lexer, delimiter matcher,
 *        indentation/line-ending detectors, and string/comment skippers.
 */

#include "SyntaxSpan.hpp"

#include <algorithm>
#include <array>

namespace gridlock::core::refactor::ast {

namespace {

constexpr bool isIdentStart(unsigned char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c >= 0x80u;
}

constexpr bool isIdentContinue(unsigned char c) noexcept {
  return isIdentStart(c) || (c >= '0' && c <= '9');
}

constexpr bool isDigit(unsigned char c) noexcept { return c >= '0' && c <= '9'; }

constexpr bool isHexDigit(unsigned char c) noexcept {
  return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

[[nodiscard]] std::vector<std::uint64_t> buildLineStarts(std::string_view src) {
  std::vector<std::uint64_t> starts;
  starts.push_back(0u);
  for (std::size_t i = 0; i < src.size(); ++i) {
    if (src[i] == '\n') starts.push_back(static_cast<std::uint64_t>(i + 1));
  }
  return starts;
}

[[nodiscard]] std::size_t trySkipRustRawString(std::string_view src, std::size_t pos) noexcept {
  std::size_t p = pos;
  if (p < src.size() && (src[p] == 'b' || src[p] == 'c') && p + 1 < src.size() && src[p + 1] == 'r') {
    p += 2;
  } else if (p < src.size() && src[p] == 'r') {
    ++p;
  } else {
    return pos;
  }

  std::size_t hashes = 0;
  while (p < src.size() && src[p] == '#') {
    ++hashes;
    ++p;
  }
  if (p >= src.size() || src[p] != '"') return pos;
  ++p;  // opening quote
  while (p < src.size()) {
    if (src[p] == '"') {
      std::size_t closeHashes = 0;
      std::size_t q = p + 1;
      while (closeHashes < hashes && q < src.size() && src[q] == '#') {
        ++closeHashes;
        ++q;
      }
      if (closeHashes == hashes) return q;
    }
    ++p;
  }
  return src.size();
}

[[nodiscard]] bool isDocLineComment(std::string_view src, std::size_t pos) noexcept {
  if (pos + 2 >= src.size() || src[pos] != '/' || src[pos + 1] != '/') return false;
  if (src[pos + 2] == '!') return true;
  if (src[pos + 2] == '/') {
    // `////` is typically a divider comment, whereas `///` is a doc comment.
    return !(pos + 3 < src.size() && src[pos + 3] == '/');
  }
  return false;
}

[[nodiscard]] bool isDocBlockComment(std::string_view src, std::size_t pos) noexcept {
  if (pos + 2 >= src.size() || src[pos] != '/' || src[pos + 1] != '*') return false;
  if (src[pos + 2] == '!') return true;
  if (src[pos + 2] == '*') {
    return !(pos + 3 < src.size() && (src[pos + 3] == '*' || src[pos + 3] == '/'));
  }
  return false;
}

}  // namespace

std::pair<std::uint32_t, std::uint32_t> TokenStream::lineColAt(
    std::uint64_t byteOffset) const noexcept {
  if (lineStarts.empty()) return {0u, static_cast<std::uint32_t>(byteOffset)};
  const auto it = std::upper_bound(lineStarts.begin(), lineStarts.end(), byteOffset);
  const std::size_t idx = (it == lineStarts.begin())
                              ? 0u
                              : static_cast<std::size_t>((it - lineStarts.begin()) - 1);
  return {static_cast<std::uint32_t>(idx),
          static_cast<std::uint32_t>(byteOffset - lineStarts[idx])};
}

SyntaxSpan TokenStream::spanFromBytes(std::uint64_t start, std::uint64_t end) const noexcept {
  const auto [ln, c] = lineColAt(start);
  return SyntaxSpan{start, end, ln, c};
}

SyntaxSpan TokenStream::fullSpanOf(const TriviaPreservingToken& token) const noexcept {
  std::uint64_t s = token.span.start;
  std::uint64_t e = token.span.end;
  if (token.leadingTriviaBegin < token.leadingTriviaEnd && token.leadingTriviaBegin < trivia.size()) {
    s = trivia[token.leadingTriviaBegin].span.start;
  }
  if (token.trailingTriviaBegin < token.trailingTriviaEnd && token.trailingTriviaEnd <= trivia.size()) {
    e = trivia[token.trailingTriviaEnd - 1].span.end;
  }
  return spanFromBytes(s, e);
}

SyntaxLexProfile SyntaxLexProfile::rust() noexcept {
  return SyntaxLexProfile{
      .blockComments = true,
      .nestedBlockComments = true,
      .rustRawStrings = true,
      .zigMultilineStrings = false,
      .odinRawStrings = false,
      .rustLifetimes = true,
      .zigBuiltins = false,
  };
}

SyntaxLexProfile SyntaxLexProfile::zig() noexcept {
  return SyntaxLexProfile{
      .blockComments = false,
      .nestedBlockComments = false,
      .rustRawStrings = false,
      .zigMultilineStrings = true,
      .odinRawStrings = false,
      .rustLifetimes = false,
      .zigBuiltins = true,
  };
}

SyntaxLexProfile SyntaxLexProfile::odin() noexcept {
  return SyntaxLexProfile{
      .blockComments = true,
      .nestedBlockComments = true,
      .rustRawStrings = false,
      .zigMultilineStrings = false,
      .odinRawStrings = true,
      .rustLifetimes = false,
      .zigBuiltins = false,
  };
}

SyntaxLexProfile SyntaxLexProfile::generic() noexcept { return SyntaxLexProfile{}; }

std::size_t skipLineComment(std::string_view src, std::size_t pos) noexcept {
  std::size_t p = pos;
  while (p < src.size() && src[p] != '\n' && src[p] != '\r') ++p;
  return p;
}

std::size_t skipBlockComment(std::string_view src, std::size_t pos, bool nested) noexcept {
  if (pos + 1 >= src.size() || src[pos] != '/' || src[pos + 1] != '*') return pos;
  std::size_t p = pos + 2;
  int depth = 1;
  while (p < src.size() && depth > 0) {
    if (nested && p + 1 < src.size() && src[p] == '/' && src[p + 1] == '*') {
      ++depth;
      p += 2;
      continue;
    }
    if (p + 1 < src.size() && src[p] == '*' && src[p + 1] == '/') {
      --depth;
      p += 2;
      continue;
    }
    ++p;
  }
  return p;
}

std::size_t skipStringLiteral(std::string_view src,
                              std::size_t pos,
                              const SyntaxLexProfile& profile,
                              bool* outWasRawString) noexcept {
  if (outWasRawString) *outWasRawString = false;
  if (pos >= src.size()) return pos;

  if (profile.rustRawStrings) {
    const std::size_t rawEnd = trySkipRustRawString(src, pos);
    if (rawEnd != pos) {
      if (outWasRawString) *outWasRawString = true;
      return rawEnd;
    }
  }

  if (profile.zigMultilineStrings && pos + 1 < src.size() && src[pos] == '\\' &&
      src[pos + 1] == '\\') {
    if (outWasRawString) *outWasRawString = true;
    return skipLineComment(src, pos + 2);
  }

  if (profile.odinRawStrings && src[pos] == '`') {
    if (outWasRawString) *outWasRawString = true;
    std::size_t p = pos + 1;
    while (p < src.size() && src[p] != '`') ++p;
    return (p < src.size()) ? (p + 1) : src.size();
  }

  // Optional single-char string prefix (`b"..."`, `c"..."`).
  std::size_t p = pos;
  if ((src[p] == 'b' || src[p] == 'c') && p + 1 < src.size() &&
      (src[p + 1] == '"' || src[p + 1] == '\'')) {
    ++p;
  }

  const char quote = src[p];
  if (quote != '"' && quote != '\'') return pos;
  ++p;
  while (p < src.size()) {
    if (src[p] == '\\' && p + 1 < src.size()) {
      p += 2;
      continue;
    }
    if (src[p] == quote) return p + 1;
    if (quote == '\'' && (src[p] == '\n' || src[p] == '\r')) return p;
    ++p;
  }
  return src.size();
}

TokenStream tokenizeWithTrivia(std::string_view source, const SyntaxLexProfile& profile) {
  TokenStream stream;
  stream.lineStarts = buildLineStarts(source);

  const std::size_t n = source.size();
  std::size_t pos = 0;

  auto consumeTrivia = [&](bool stopAtNewline) {
    while (pos < n) {
      const char c = source[pos];
      if (c == ' ' || c == '\t' || c == '\f' || c == '\v') {
        const std::size_t start = pos;
        while (pos < n && (source[pos] == ' ' || source[pos] == '\t' || source[pos] == '\f' ||
                           source[pos] == '\v')) {
          ++pos;
        }
        stream.trivia.push_back(TriviaPiece{TriviaKind::Whitespace, stream.spanFromBytes(start, pos)});
        continue;
      }
      if (c == '\r' || c == '\n') {
        if (stopAtNewline) break;
        const std::size_t start = pos;
        if (c == '\r' && pos + 1 < n && source[pos + 1] == '\n') pos += 2;
        else ++pos;
        stream.trivia.push_back(TriviaPiece{TriviaKind::Newline, stream.spanFromBytes(start, pos)});
        continue;
      }
      if (c == '/' && pos + 1 < n && source[pos + 1] == '/') {
        const std::size_t start = pos;
        const bool isDoc = isDocLineComment(source, pos);
        pos = skipLineComment(source, pos + 2);
        stream.trivia.push_back(
            TriviaPiece{isDoc ? TriviaKind::DocComment : TriviaKind::LineComment,
                        stream.spanFromBytes(start, pos)});
        continue;
      }
      if (profile.blockComments && c == '/' && pos + 1 < n && source[pos + 1] == '*') {
        const std::size_t start = pos;
        const bool isDoc = isDocBlockComment(source, pos);
        pos = skipBlockComment(source, pos, profile.nestedBlockComments);
        stream.trivia.push_back(
            TriviaPiece{isDoc ? TriviaKind::DocComment : TriviaKind::BlockComment,
                        stream.spanFromBytes(start, pos)});
        continue;
      }
      break;
    }
  };

  while (pos < n) {
    const auto leadBegin = static_cast<std::uint32_t>(stream.trivia.size());
    consumeTrivia(/*stopAtNewline=*/false);
    const auto leadEnd = static_cast<std::uint32_t>(stream.trivia.size());
    if (pos >= n) {
      TriviaPreservingToken eofTok;
      eofTok.kind = TriviaTokenKind::Eof;
      eofTok.span = stream.spanFromBytes(n, n);
      eofTok.leadingTriviaBegin = leadBegin;
      eofTok.leadingTriviaEnd = leadEnd;
      stream.tokens.push_back(eofTok);
      return stream;
    }

    const std::size_t tokStart = pos;
    TriviaTokenKind tokKind = TriviaTokenKind::Unknown;
    const unsigned char c = static_cast<unsigned char>(source[pos]);

    // 1. Raw strings, multiline strings, normal strings, and char/lifetime literals.
    bool wasRaw = false;
    const std::size_t strEnd =
        (c == '"' || (profile.odinRawStrings && c == '`') ||
         (profile.zigMultilineStrings && c == '\\' && pos + 1 < n && source[pos + 1] == '\\') ||
         (profile.rustRawStrings && (c == 'r' || c == 'b' || c == 'c') &&
          trySkipRustRawString(source, pos) != pos) ||
         ((c == 'b' || c == 'c') && pos + 1 < n && source[pos + 1] == '"'))
            ? skipStringLiteral(source, pos, profile, &wasRaw)
            : pos;

    if (strEnd != pos) {
      pos = strEnd;
      tokKind = wasRaw ? TriviaTokenKind::RawString : TriviaTokenKind::String;
    } else if (c == '\'') {
      // Distinguish Rust lifetimes (`'a`, `'static`) from char literals (`'x'`, `'\n'`).
      const bool isCharLit =
          (pos + 2 < n && source[pos + 1] != '\\' && source[pos + 2] == '\'') ||
          (pos + 2 < n && source[pos + 1] == '\\');
      if (profile.rustLifetimes && !isCharLit && pos + 1 < n &&
          isIdentStart(static_cast<unsigned char>(source[pos + 1]))) {
        pos += 2;
        while (pos < n && isIdentContinue(static_cast<unsigned char>(source[pos]))) ++pos;
        tokKind = TriviaTokenKind::Lifetime;
      } else {
        pos = skipStringLiteral(source, pos, profile);
        tokKind = TriviaTokenKind::Char;
      }
    } else if (profile.zigBuiltins && c == '@' && pos + 1 < n && source[pos + 1] == '"') {
      // Zig quoted identifier `@"..."`.
      pos += 2;
      while (pos < n) {
        if (source[pos] == '\\' && pos + 1 < n) {
          pos += 2;
          continue;
        }
        if (source[pos] == '"') {
          ++pos;
          break;
        }
        if (source[pos] == '\n' || source[pos] == '\r') break;
        ++pos;
      }
      tokKind = TriviaTokenKind::Identifier;
    } else if (profile.zigBuiltins && c == '@' && pos + 1 < n &&
               isIdentStart(static_cast<unsigned char>(source[pos + 1]))) {
      pos += 2;
      while (pos < n && isIdentContinue(static_cast<unsigned char>(source[pos]))) ++pos;
      tokKind = TriviaTokenKind::Builtin;
    } else if (profile.rustRawStrings && c == 'r' && pos + 2 < n && source[pos + 1] == '#' &&
               isIdentStart(static_cast<unsigned char>(source[pos + 2]))) {
      pos += 3;
      while (pos < n && isIdentContinue(static_cast<unsigned char>(source[pos]))) ++pos;
      tokKind = TriviaTokenKind::Identifier;
    } else if (isIdentStart(c)) {
      ++pos;
      while (pos < n && isIdentContinue(static_cast<unsigned char>(source[pos]))) ++pos;
      tokKind = TriviaTokenKind::Identifier;
    } else if (isDigit(c)) {
      ++pos;
      while (pos < n && (isHexDigit(static_cast<unsigned char>(source[pos])) ||
                         source[pos] == '_' || source[pos] == 'x' || source[pos] == 'X' ||
                         source[pos] == 'o' || source[pos] == 'b' || source[pos] == '.')) {
        if (source[pos] == '.' && pos + 1 < n && source[pos + 1] == '.') break;
        ++pos;
      }
      tokKind = TriviaTokenKind::Number;
    } else if (c == '(') {
      ++pos;
      tokKind = TriviaTokenKind::LParen;
    } else if (c == ')') {
      ++pos;
      tokKind = TriviaTokenKind::RParen;
    } else if (c == '[') {
      ++pos;
      tokKind = TriviaTokenKind::LBracket;
    } else if (c == ']') {
      ++pos;
      tokKind = TriviaTokenKind::RBracket;
    } else if (c == '{') {
      ++pos;
      tokKind = TriviaTokenKind::LBrace;
    } else if (c == '}') {
      ++pos;
      tokKind = TriviaTokenKind::RBrace;
    } else if (c == ';') {
      ++pos;
      tokKind = TriviaTokenKind::Semicolon;
    } else if (c == ',') {
      ++pos;
      tokKind = TriviaTokenKind::Comma;
    } else if (c == '-' && pos + 1 < n && source[pos + 1] == '>') {
      pos += 2;
      tokKind = TriviaTokenKind::Arrow;
    } else if (c == '=' && pos + 1 < n && source[pos + 1] == '>') {
      pos += 2;
      tokKind = TriviaTokenKind::FatArrow;
    } else if (c == ':' && !(pos + 1 < n && (source[pos + 1] == ':' || source[pos + 1] == '='))) {
      ++pos;
      tokKind = TriviaTokenKind::Colon;
    } else if (c == '.' && !(pos + 1 < n && source[pos + 1] == '.')) {
      ++pos;
      tokKind = TriviaTokenKind::Dot;
    } else {
      // Multi-char operators (`::`, `:=`, `..=`, `==`, `!=`, `<=`, `>=`, `+=`, `&&`, `||`, etc.).
      ++pos;
      if (pos < n) {
        const char prev = static_cast<char>(c);
        const char next = source[pos];
        if ((prev == ':' && (next == ':' || next == '=')) ||
            (prev == '.' && next == '.') ||
            (prev == '&' && next == '&') || (prev == '|' && next == '|') ||
            (prev == '<' && next == '<') || (prev == '>' && next == '>') ||
            next == '=') {
          ++pos;
          if (pos < n && (source[pos] == '=' || (prev == '.' && source[pos] == '.'))) ++pos;
        }
      }
      tokKind = TriviaTokenKind::Operator;
    }

    const SyntaxSpan tokSpan = stream.spanFromBytes(tokStart, pos);
    const auto trailBegin = static_cast<std::uint32_t>(stream.trivia.size());
    consumeTrivia(/*stopAtNewline=*/true);
    const auto trailEnd = static_cast<std::uint32_t>(stream.trivia.size());

    stream.tokens.push_back(TriviaPreservingToken{
        tokKind,
        tokSpan,
        leadBegin,
        leadEnd,
        trailBegin,
        trailEnd,
    });
  }

  TriviaPreservingToken eofTok;
  eofTok.kind = TriviaTokenKind::Eof;
  eofTok.span = stream.spanFromBytes(n, n);
  stream.tokens.push_back(eofTok);
  return stream;
}

IndentationStyle detectIndentation(std::string_view source) noexcept {
  std::size_t tabLines = 0;
  std::size_t spaceLines = 0;
  std::array<std::size_t, 9> widthCounts{};
  std::size_t prevSpaces = 0;

  std::size_t i = 0;
  while (i < source.size()) {
    const std::size_t lineStart = i;
    while (i < source.size() && source[i] != '\n') ++i;
    const std::size_t lineEnd = (i > lineStart && source[i - 1] == '\r') ? (i - 1) : i;
    if (i < source.size()) ++i;

    if (lineStart == lineEnd) continue;
    if (source[lineStart] == '\t') {
      ++tabLines;
      prevSpaces = 0;
      continue;
    }
    std::size_t spaces = 0;
    while (lineStart + spaces < lineEnd && source[lineStart + spaces] == ' ') ++spaces;
    if (spaces > 0 && lineStart + spaces < lineEnd) {
      ++spaceLines;
      const std::size_t delta = (spaces > prevSpaces) ? (spaces - prevSpaces) : spaces;
      if (delta >= 2 && delta <= 8) ++widthCounts[delta];
      else if (spaces >= 2 && spaces <= 8) ++widthCounts[spaces];
    }
    prevSpaces = spaces;
  }

  if (tabLines > spaceLines) return IndentationStyle{true, 4};
  std::uint32_t bestWidth = 4;
  std::size_t bestCount = 0;
  for (std::uint32_t w : {2u, 4u, 8u, 3u, 6u}) {
    if (widthCounts[w] > bestCount) {
      bestCount = widthCounts[w];
      bestWidth = w;
    }
  }
  return IndentationStyle{false, bestWidth};
}

std::string_view detectLineEnding(std::string_view source) noexcept {
  std::size_t crlf = 0;
  std::size_t lf = 0;
  for (std::size_t i = 0; i < source.size(); ++i) {
    if (source[i] == '\n') {
      if (i > 0 && source[i - 1] == '\r') ++crlf;
      else ++lf;
    }
  }
  return (crlf > lf) ? std::string_view("\r\n") : std::string_view("\n");
}

std::optional<std::size_t> findMatchingDelimiter(const TokenStream& stream,
                                                 std::size_t openTokenIdx) noexcept {
  if (openTokenIdx >= stream.tokens.size()) return std::nullopt;
  const TriviaTokenKind openK = stream.tokens[openTokenIdx].kind;
  TriviaTokenKind closeK = TriviaTokenKind::Unknown;
  if (openK == TriviaTokenKind::LParen) closeK = TriviaTokenKind::RParen;
  else if (openK == TriviaTokenKind::LBracket) closeK = TriviaTokenKind::RBracket;
  else if (openK == TriviaTokenKind::LBrace) closeK = TriviaTokenKind::RBrace;
  else return std::nullopt;

  int depth = 1;
  for (std::size_t i = openTokenIdx + 1; i < stream.tokens.size(); ++i) {
    const TriviaTokenKind k = stream.tokens[i].kind;
    if (k == openK) {
      ++depth;
    } else if (k == closeK) {
      --depth;
      if (depth == 0) return i;
    }
  }
  return std::nullopt;
}

}  // namespace gridlock::core::refactor::ast
