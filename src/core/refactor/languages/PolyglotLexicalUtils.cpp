/**
 * @file PolyglotLexicalUtils.cpp
 * @brief Implementation of lexical tokenizing, comment/string skipping, keyword validation,
 *        balanced-expression checking, and enclosing function/proc scope discovery.
 */

#include "PolyglotLexicalUtils.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <string>

namespace gridlock::core::refactor {

namespace {

[[nodiscard]] bool isIdentStart(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalpha(u) != 0 || c == '_' || u >= 0x80u;
}

[[nodiscard]] bool isIdentChar(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalnum(u) != 0 || c == '_' || u >= 0x80u;
}

template <size_t N>
[[nodiscard]] constexpr bool isStrictlySorted(const std::array<std::string_view, N>& a) noexcept {
  for (size_t i = 1; i < N; ++i) {
    if (!(a[i - 1] < a[i])) return false;
  }
  return true;
}

template <size_t N>
[[nodiscard]] bool inSorted(const std::array<std::string_view, N>& a, std::string_view w) noexcept {
  return std::binary_search(a.begin(), a.end(), w);
}

constexpr std::array<std::string_view, 51> kRustLowerKeywords = {
    "abstract", "as",       "async",    "await",    "become",   "box",      "break",    "const",
    "continue", "crate",    "do",       "dyn",      "else",     "enum",     "extern",   "false",
    "final",    "fn",       "for",      "gen",      "if",       "impl",     "in",       "let",
    "loop",     "macro",    "match",    "mod",      "move",     "mut",      "override", "priv",
    "pub",      "ref",      "return",   "self",     "static",   "struct",   "super",    "trait",
    "true",     "try",      "type",     "typeof",   "unsafe",   "unsized",  "use",      "virtual",
    "where",    "while",    "yield",
};
static_assert(isStrictlySorted(kRustLowerKeywords), "kRustLowerKeywords must be sorted");

constexpr std::array<std::string_view, 48> kZigKeywords = {
    "addrspace", "align",       "allowzero", "and",        "anyframe",  "anytype",   "asm",
    "async",     "await",       "break",     "callconv",   "catch",     "comptime",  "const",
    "continue",  "defer",       "else",      "enum",       "errdefer",  "error",     "export",
    "extern",    "false",       "fn",        "for",        "if",        "inline",    "linksection",
    "noalias",   "noinline",    "nosuspend", "null",       "opaque",    "or",        "orelse",
    "packed",    "pub",         "resume",    "return",     "struct",    "suspend",   "switch",
    "test",      "threadlocal", "true",      "try",        "undefined", "union",
};
static_assert(isStrictlySorted(kZigKeywords), "kZigKeywords must be sorted");

constexpr std::array<std::string_view, 4> kZigKeywordsTail = {
    "unreachable", "usingnamespace", "var", "volatile",
};
static_assert(isStrictlySorted(kZigKeywordsTail), "kZigKeywordsTail must be sorted");

constexpr std::array<std::string_view, 43> kOdinKeywords = {
    "asm",        "auto_cast", "bit_field", "bit_set", "break",    "case",      "cast",
    "context",    "continue",  "defer",     "distinct","do",       "dynamic",   "else",
    "enum",       "fallthrough","false",    "for",     "foreign",  "if",        "import",
    "in",         "map",       "matrix",    "nil",     "no_in",    "not_in",    "or_break",
    "or_continue","or_else",   "or_return", "package", "proc",     "return",    "struct",
    "switch",     "transmute", "true",      "typeid",  "union",    "using",     "when",
    "where",
};
static_assert(isStrictlySorted(kOdinKeywords), "kOdinKeywords must be sorted");

[[nodiscard]] std::string_view tokText(QByteArrayView utf8, const LexToken& t) noexcept {
  return std::string_view(utf8.data() + t.begin, static_cast<size_t>(t.end - t.begin));
}

// Skips nested `/* ... */` block comments starting at `i` (pointing at '/').
void skipNestedBlockComment(QByteArrayView utf8, size_t& i) noexcept {
  const size_t n = static_cast<size_t>(utf8.size());
  i += 2;
  int depth = 1;
  while (i < n && depth > 0) {
    if (i + 1 < n && utf8[i] == '/' && utf8[i + 1] == '*') {
      ++depth;
      i += 2;
      continue;
    }
    if (i + 1 < n && utf8[i] == '*' && utf8[i + 1] == '/') {
      --depth;
      i += 2;
      continue;
    }
    ++i;
  }
}

void skipQuotedLiteral(QByteArrayView utf8, size_t& i, char quote, bool allowEscapes) noexcept {
  const size_t n = static_cast<size_t>(utf8.size());
  ++i;  // skip opening quote
  while (i < n) {
    if (allowEscapes && utf8[i] == '\\' && i + 1 < n) {
      i += 2;
      continue;
    }
    if (utf8[i++] == quote) return;
  }
}

// Attempts to skip a Rust raw string (`r"..."`, `r#"..."#`, `br#"..."#`, `cr#"..."#`).
bool trySkipRustRawString(QByteArrayView utf8, size_t& i) noexcept {
  const size_t n = static_cast<size_t>(utf8.size());
  size_t p = i;
  if (p < n && (utf8[p] == 'b' || utf8[p] == 'c')) ++p;
  if (p >= n || utf8[p] != 'r') return false;
  ++p;
  size_t hashes = 0;
  while (p < n && utf8[p] == '#') {
    ++hashes;
    ++p;
  }
  if (p >= n || utf8[p] != '"') return false;
  ++p;  // past opening '"'
  while (p < n) {
    if (utf8[p] == '"') {
      size_t closeHashes = 0;
      size_t q = p + 1;
      while (closeHashes < hashes && q < n && utf8[q] == '#') {
        ++closeHashes;
        ++q;
      }
      if (closeHashes == hashes) {
        i = q;
        return true;
      }
    }
    ++p;
  }
  i = n;
  return true;
}

// Distinguishes Rust char literal `'x'` / `'\n'` / `'\u{1234}'` from lifetime `'a`.
bool isRustCharLiteral(QByteArrayView utf8, size_t i) noexcept {
  const size_t n = static_cast<size_t>(utf8.size());
  if (i + 2 >= n || utf8[i] != '\'') return false;
  if (utf8[i + 1] == '\\') return true;
  // Single ASCII or UTF-8 scalar followed immediately by closing '\''.
  size_t p = i + 1;
  const auto lead = static_cast<unsigned char>(utf8[p]);
  if (lead < 0x80u) {
    ++p;
  } else if ((lead & 0xE0u) == 0xC0u) {
    p += 2;
  } else if ((lead & 0xF0u) == 0xE0u) {
    p += 3;
  } else if ((lead & 0xF8u) == 0xF0u) {
    p += 4;
  } else {
    return false;
  }
  return p < n && utf8[p] == '\'';
}

}  // namespace

bool isPolyglotKeyword(std::string_view word, PolyglotLexMode mode) noexcept {
  switch (mode) {
    case PolyglotLexMode::Rust:
      return word == "Self" || word == "_" || inSorted(kRustLowerKeywords, word);
    case PolyglotLexMode::Zig:
      return word == "while" || inSorted(kZigKeywords, word) || inSorted(kZigKeywordsTail, word);
    case PolyglotLexMode::Odin:
      return inSorted(kOdinKeywords, word);
  }
  return false;
}

bool isValidPolyglotIdentifier(QStringView name, PolyglotLexMode mode) noexcept {
  const QByteArray bytes = name.toString().trimmed().toUtf8();
  if (bytes.isEmpty()) return false;
  std::string_view sv(bytes.constData(), static_cast<size_t>(bytes.size()));

  if (mode == PolyglotLexMode::Rust && sv.starts_with("r#")) {
    const std::string_view tail = sv.substr(2);
    if (tail.empty() || !isIdentStart(tail[0])) return false;
    for (size_t i = 1; i < tail.size(); ++i) {
      if (!isIdentChar(tail[i])) return false;
    }
    return tail != "crate" && tail != "self" && tail != "super" && tail != "Self" && tail != "_";
  }
  if (mode == PolyglotLexMode::Zig && sv.size() >= 4 && sv.starts_with("@\"") && sv.ends_with("\"")) {
    const std::string_view inner = sv.substr(2, sv.size() - 3);
    return !inner.empty() && inner.find('\n') == std::string_view::npos &&
           inner.find('\r') == std::string_view::npos;
  }

  if (!isIdentStart(sv[0])) return false;
  for (size_t i = 1; i < sv.size(); ++i) {
    if (!isIdentChar(sv[i])) return false;
  }
  return !isPolyglotKeyword(sv, mode);
}

std::vector<LexToken> tokenizePolyglotCode(QByteArrayView utf8, PolyglotLexMode mode) {
  std::vector<LexToken> out;
  const size_t n = static_cast<size_t>(utf8.size());
  size_t i = 0;

  while (i < n) {
    const char c = utf8[i];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      ++i;
      continue;
    }

    // Line comments (`//` in Rust, Zig, Odin).
    if (c == '/' && i + 1 < n && utf8[i + 1] == '/') {
      while (i < n && utf8[i] != '\n') ++i;
      continue;
    }

    // Nested block comments (`/* ... */` in Rust and Odin ONLY; Zig has no block comments).
    if (mode != PolyglotLexMode::Zig && c == '/' && i + 1 < n && utf8[i + 1] == '*') {
      skipNestedBlockComment(utf8, i);
      continue;
    }

    // Zig multiline string literals (`\\...` to end of line).
    if (mode == PolyglotLexMode::Zig && c == '\\' && i + 1 < n && utf8[i + 1] == '\\') {
      while (i < n && utf8[i] != '\n') ++i;
      continue;
    }

    // Odin backtick raw string literals (`` `...` ``).
    if (mode == PolyglotLexMode::Odin && c == '`') {
      skipQuotedLiteral(utf8, i, '`', false);
      continue;
    }

    // Rust raw strings (`r"..."`, `r#"..."#`, `br#"..."#`, `cr#"..."#`) & byte/c strings (`b"..."`, `b'x'`).
    if (mode == PolyglotLexMode::Rust) {
      if ((c == 'r' || c == 'b' || c == 'c') && trySkipRustRawString(utf8, i)) {
        continue;
      }
      if ((c == 'b' || c == 'c') && i + 1 < n && utf8[i + 1] == '"') {
        ++i;
        skipQuotedLiteral(utf8, i, '"', true);
        continue;
      }
      if (c == 'b' && i + 1 < n && utf8[i + 1] == '\'') {
        ++i;
        skipQuotedLiteral(utf8, i, '\'', true);
        continue;
      }
      // Raw identifier (`r#ident`).
      if (c == 'r' && i + 2 < n && utf8[i + 1] == '#' && isIdentStart(utf8[i + 2])) {
        const size_t s = i;
        i += 2;
        while (i < n && isIdentChar(utf8[i])) ++i;
        out.push_back(LexToken{static_cast<std::uint64_t>(s), static_cast<std::uint64_t>(i),
                               LexTokenKind::Identifier});
        continue;
      }
      // Lifetimes (`'a`, `'static`) vs char literals (`'x'`, `'\n'`).
      if (c == '\'') {
        if (isRustCharLiteral(utf8, i)) {
          skipQuotedLiteral(utf8, i, '\'', true);
          continue;
        }
        if (i + 1 < n && isIdentStart(utf8[i + 1])) {
          const size_t s = i++;
          while (i < n && isIdentChar(utf8[i])) ++i;
          out.push_back(LexToken{static_cast<std::uint64_t>(s), static_cast<std::uint64_t>(i),
                                 LexTokenKind::Lifetime});
          continue;
        }
      }
    }

    // Standard double/single quoted string & char literals.
    if (c == '"') {
      skipQuotedLiteral(utf8, i, '"', true);
      continue;
    }
    if (c == '\'') {
      skipQuotedLiteral(utf8, i, '\'', true);
      continue;
    }

    // Zig quoted identifiers (`@"..."`) and builtins (`@import`, `@as`).
    if (mode == PolyglotLexMode::Zig && c == '@') {
      if (i + 1 < n && utf8[i + 1] == '"') {
        const size_t s = i;
        ++i;
        skipQuotedLiteral(utf8, i, '"', true);
        out.push_back(LexToken{static_cast<std::uint64_t>(s), static_cast<std::uint64_t>(i),
                               LexTokenKind::Identifier});
        continue;
      }
      if (i + 1 < n && isIdentStart(utf8[i + 1])) {
        const size_t s = i++;
        while (i < n && isIdentChar(utf8[i])) ++i;
        out.push_back(LexToken{static_cast<std::uint64_t>(s), static_cast<std::uint64_t>(i),
                               LexTokenKind::Builtin});
        continue;
      }
    }

    // Identifiers.
    if (isIdentStart(c)) {
      const size_t s = i++;
      while (i < n && isIdentChar(utf8[i])) ++i;
      out.push_back(LexToken{static_cast<std::uint64_t>(s), static_cast<std::uint64_t>(i),
                             LexTokenKind::Identifier});
      continue;
    }

    // Numbers.
    if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
      const size_t s = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(utf8[i])) != 0 || utf8[i] == '_')) {
        ++i;
      }
      out.push_back(LexToken{static_cast<std::uint64_t>(s), static_cast<std::uint64_t>(i),
                             LexTokenKind::Other});
      continue;
    }

    // Multi-char punctuation (`::`, `..`, `:=`, `->`, `==`, `!=`, `<=`, `>=`, `+=`, `-=`, `*=`, `/=`).
    if (i + 1 < n) {
      const char next = utf8[i + 1];
      if ((c == ':' && (next == ':' || next == '=')) ||
          (c == '.' && next == '.') ||
          (c == '-' && next == '>') ||
          ((c == '=' || c == '!' || c == '<' || c == '>' || c == '+' || c == '-' || c == '*' ||
            c == '/' || c == '%' || c == '&' || c == '|' || c == '^') && next == '=')) {
        out.push_back(LexToken{static_cast<std::uint64_t>(i), static_cast<std::uint64_t>(i + 2),
                               LexTokenKind::Punct});
        i += 2;
        continue;
      }
    }

    out.push_back(LexToken{static_cast<std::uint64_t>(i), static_cast<std::uint64_t>(i + 1),
                           LexTokenKind::Punct});
    ++i;
  }
  return out;
}

std::optional<std::size_t> findIdentifierTokenAtSelection(const std::vector<LexToken>& tokens,
                                                        const ByteRange& selection) noexcept {
  for (std::size_t idx = 0; idx < tokens.size(); ++idx) {
    const LexToken& t = tokens[idx];
    if (t.kind != LexTokenKind::Identifier) continue;
    if (selection.isEmpty()) {
      if (selection.begin.value >= t.begin && selection.begin.value <= t.end) {
        return idx;
      }
    } else if (selection.begin.value >= t.begin && selection.end.value <= t.end) {
      return idx;
    }
  }
  return std::nullopt;
}

std::optional<EnclosingFuncScope> findEnclosingFuncScope(QByteArrayView utf8,
                                                         const std::vector<LexToken>& tokens,
                                                         std::uint64_t offset,
                                                         PolyglotLexMode mode) {
  // Build matching `{` -> `}` map via stack.
  std::vector<size_t> braceStack;
  std::vector<std::pair<size_t, size_t>> pairs;
  for (size_t idx = 0; idx < tokens.size(); ++idx) {
    if (tokens[idx].kind != LexTokenKind::Punct) continue;
    const std::string_view sv = tokText(utf8, tokens[idx]);
    if (sv == "{") {
      braceStack.push_back(idx);
    } else if (sv == "}" && !braceStack.empty()) {
      const size_t openIdx = braceStack.back();
      braceStack.pop_back();
      if (tokens[openIdx].begin <= offset && offset <= tokens[idx].end) {
        pairs.emplace_back(openIdx, idx);
      }
    }
  }
  if (pairs.empty()) return std::nullopt;

  // Sort innermost first (largest open brace offset first).
  std::sort(pairs.begin(), pairs.end(), [&](const auto& a, const auto& b) {
    return tokens[a.first].begin > tokens[b.first].begin;
  });

  for (const auto& [openIdx, closeIdx] : pairs) {
    // Walk backwards from `{` looking for matching `)` ... `(` and `fn` / `proc` keyword.
    int parenDepth = 0;
    size_t closeParenIdx = SIZE_MAX;
    size_t openParenIdx = SIZE_MAX;
    size_t fnKwIdx = SIZE_MAX;
    const size_t minSearch = (openIdx > 96) ? (openIdx - 96) : 0;

    for (size_t k = openIdx; k > minSearch; --k) {
      const size_t cur = k - 1;
      const std::string_view sv = tokText(utf8, tokens[cur]);
      if (tokens[cur].kind == LexTokenKind::Punct) {
        if (sv == ";" || sv == "}" || sv == "{") break;
        if (sv == ")") {
          if (parenDepth == 0 && closeParenIdx == SIZE_MAX) closeParenIdx = cur;
          ++parenDepth;
        } else if (sv == "(") {
          if (parenDepth > 0) --parenDepth;
          if (parenDepth == 0 && closeParenIdx != SIZE_MAX && openParenIdx == SIZE_MAX) {
            openParenIdx = cur;
          }
        }
      } else if (tokens[cur].kind == LexTokenKind::Identifier && parenDepth == 0 &&
                 openParenIdx != SIZE_MAX) {
        if ((mode == PolyglotLexMode::Rust || mode == PolyglotLexMode::Zig) && sv == "fn") {
          fnKwIdx = cur;
          break;
        }
        if (mode == PolyglotLexMode::Odin && sv == "proc") {
          fnKwIdx = cur;
          break;
        }
      }
    }
    if (fnKwIdx == SIZE_MAX || openParenIdx == SIZE_MAX || closeParenIdx == SIZE_MAX) {
      continue;
    }

    const std::uint64_t declLineStart = polyglotLineStartAt(utf8, tokens[fnKwIdx].begin);
    return EnclosingFuncScope{
        .declStart = declLineStart,
        .paramOpenParen = tokens[openParenIdx].begin,
        .paramCloseParen = tokens[closeParenIdx].end,
        .bodyOpenBrace = tokens[openIdx].begin,
        .bodyCloseBrace = tokens[closeIdx].end,
    };
  }
  return std::nullopt;
}

bool isBalancedExpressionSelection(QByteArrayView utf8,
                                   const std::vector<LexToken>& tokens,
                                   const ByteRange& selection) {
  if (selection.isEmpty() || !selection.isOrdered()) return false;
  const std::uint64_t s = selection.begin.value;
  const std::uint64_t e = selection.end.value;
  if (e > static_cast<std::uint64_t>(utf8.size())) return false;

  // Trim outer ASCII whitespace from selection before checking code tokens.
  std::uint64_t ts = s;
  std::uint64_t te = e;
  while (ts < te && (utf8[ts] == ' ' || utf8[ts] == '\t' || utf8[ts] == '\r' || utf8[ts] == '\n')) {
    ++ts;
  }
  while (te > ts && (utf8[te - 1] == ' ' || utf8[te - 1] == '\t' || utf8[te - 1] == '\r' || utf8[te - 1] == '\n')) {
    --te;
  }
  if (ts >= te) return false;

  int paren = 0;
  int brack = 0;
  int brace = 0;
  bool sawToken = false;
  for (const LexToken& tok : tokens) {
    if (tok.end <= ts || tok.begin >= te) continue;
    // Reject selection slicing through the middle of a token.
    if (tok.begin < ts || tok.end > te) return false;
    sawToken = true;
    if (tok.kind == LexTokenKind::Punct) {
      const std::string_view sv = tokText(utf8, tok);
      if (sv == "(") ++paren;
      else if (sv == ")") --paren;
      else if (sv == "[") ++brack;
      else if (sv == "]") --brack;
      else if (sv == "{") ++brace;
      else if (sv == "}") --brace;
      else if (sv == ";" && paren == 0 && brack == 0 && brace == 0) return false;
      if (paren < 0 || brack < 0 || brace < 0) return false;
    }
  }
  return sawToken && paren == 0 && brack == 0 && brace == 0;
}

std::uint64_t polyglotLineStartAt(QByteArrayView utf8, std::uint64_t offset) noexcept {
  std::uint64_t pos = (std::min)(offset, static_cast<std::uint64_t>(utf8.size()));
  while (pos > 0 && utf8[static_cast<qsizetype>(pos - 1)] != '\n') --pos;
  return pos;
}

QByteArray polyglotLineIndentAt(QByteArrayView utf8, std::uint64_t offset) {
  const std::uint64_t start = polyglotLineStartAt(utf8, offset);
  const std::uint64_t total = static_cast<std::uint64_t>(utf8.size());
  std::uint64_t p = start;
  while (p < total && (utf8[static_cast<qsizetype>(p)] == ' ' || utf8[static_cast<qsizetype>(p)] == '\t')) {
    ++p;
  }
  return QByteArray(utf8.data() + start, static_cast<qsizetype>(p - start));
}

QByteArray detectPolyglotEol(QByteArrayView utf8) {
  for (qsizetype i = 0; i + 1 < utf8.size(); ++i) {
    if (utf8[i] == '\r' && utf8[i + 1] == '\n') return QByteArrayLiteral("\r\n");
    if (utf8[i] == '\n') return QByteArrayLiteral("\n");
  }
  return QByteArrayLiteral("\n");
}

}  // namespace gridlock::core::refactor
