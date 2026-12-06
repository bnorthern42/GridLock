/**
 * @file AstOutline.cpp
 * @brief Implementation of zero-Qt AST symbol outline extraction and incremental
 *        enclosing byte-range computation over `PieceTable` UTF-8 text.
 */

#include "AstOutline.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <unordered_set>

namespace gridlock::core::editor {

namespace {

enum class ScopeKind : uint8_t {
  Other = 0,
  Namespace = 1,
  ClassOrStruct = 2,
  FunctionBody = 3,
};

struct DelimPair {
  size_t open = 0;
  size_t close = 0;
  char kind = '(';  // '(', '[', or '{'
};

bool is_ident_start(unsigned char c) noexcept {
  return std::isalpha(c) != 0 || c == '_';
}

bool is_ident_char(unsigned char c) noexcept {
  return std::isalnum(c) != 0 || c == '_';
}

bool is_control_keyword(std::string_view word) noexcept {
  static const std::unordered_set<std::string_view> kKeywords = {
      "if",     "else",     "for",      "while",    "do",       "switch",
      "case",   "catch",    "return",   "sizeof",   "alignof",  "decltype",
      "static_assert", "noexcept", "co_await", "co_return", "co_yield",
      "try",    "throw",    "new",      "delete",   "namespace", "class",
      "struct", "union",    "enum",     "template", "typename", "using",
      "typedef",
  };
  return kKeywords.contains(word);
}

/** @brief Builds a boolean mask where `masked[i] == true` for bytes inside comments or string/char literals. */
std::vector<uint8_t> build_non_code_mask(std::string_view text) {
  std::vector<uint8_t> mask(text.size(), 0);
  const size_t n = text.size();
  size_t i = 0;
  while (i < n) {
    // Line comment //
    if (i + 1 < n && text[i] == '/' && text[i + 1] == '/') {
      while (i < n && text[i] != '\n') {
        mask[i++] = 1;
      }
      continue;
    }
    // Block comment /* ... */
    if (i + 1 < n && text[i] == '/' && text[i + 1] == '*') {
      mask[i++] = 1;
      mask[i++] = 1;
      while (i < n) {
        if (i + 1 < n && text[i] == '*' && text[i + 1] == '/') {
          mask[i++] = 1;
          mask[i++] = 1;
          break;
        }
        mask[i++] = 1;
      }
      continue;
    }
    // String or char literal
    if (text[i] == '"' || text[i] == '\'') {
      const char quote = text[i];
      mask[i++] = 1;
      while (i < n) {
        if (text[i] == '\\' && i + 1 < n) {
          mask[i++] = 1;
          mask[i++] = 1;
          continue;
        }
        const char ch = text[i];
        mask[i++] = 1;
        if (ch == quote) break;
      }
      continue;
    }
    ++i;
  }
  return mask;
}

/** @brief Finds all matched `()`, `[]`, and `{}` delimiter pairs in code (outside comments/strings). */
std::vector<DelimPair> collect_delim_pairs(std::string_view text,
                                           const std::vector<uint8_t>& mask) {
  std::vector<DelimPair> pairs;
  std::vector<std::pair<char, size_t>> stack;
  for (size_t i = 0; i < text.size(); ++i) {
    if (mask[i] != 0) continue;
    const char c = text[i];
    if (c == '(' || c == '[' || c == '{') {
      stack.emplace_back(c, i);
    } else if (c == ')' || c == ']' || c == '}') {
      const char expected = (c == ')') ? '(' : (c == ']' ? '[' : '{');
      for (size_t k = stack.size(); k > 0; --k) {
        if (stack[k - 1].first == expected) {
          pairs.push_back(DelimPair{stack[k - 1].second, i, expected});
          stack.resize(k - 1);
          break;
        }
      }
    }
  }
  return pairs;
}

/** @brief Maps opening delimiter offset -> closing delimiter offset. */
std::vector<size_t> build_matching_close_table(size_t n, const std::vector<DelimPair>& pairs) {
  std::vector<size_t> match(n, std::string::npos);
  for (const auto& p : pairs) {
    if (p.open < n) match[p.open] = p.close;
  }
  return match;
}

size_t skip_ws_and_masked(std::string_view text, const std::vector<uint8_t>& mask, size_t pos) {
  while (pos < text.size()) {
    if (mask[pos] != 0 || std::isspace(static_cast<unsigned char>(text[pos])) != 0) {
      ++pos;
    } else {
      break;
    }
  }
  return pos;
}

std::string_view read_ident(std::string_view text, const std::vector<uint8_t>& mask,
                            size_t pos, size_t& end_out) {
  if (pos >= text.size() || mask[pos] != 0 ||
      !is_ident_start(static_cast<unsigned char>(text[pos]))) {
    end_out = pos;
    return {};
  }
  size_t end = pos + 1;
  while (end < text.size() && mask[end] == 0 &&
         is_ident_char(static_cast<unsigned char>(text[end]))) {
    ++end;
  }
  end_out = end;
  return text.substr(pos, end - pos);
}

/** @brief Computes start of the logical declaration on the same line (skipping leading spaces). */
size_t line_decl_start(std::string_view text, size_t pos) {
  size_t lineStart = pos;
  while (lineStart > 0 && text[lineStart - 1] != '\n') {
    --lineStart;
  }
  while (lineStart < pos && (text[lineStart] == ' ' || text[lineStart] == '\t')) {
    ++lineStart;
  }
  return lineStart;
}

}  // namespace

std::vector<AstSymbol> extract_ast_symbols(const PieceTable& table) {
  const std::string text = table.text();
  if (text.empty()) return {};

  const auto mask = build_non_code_mask(text);
  const auto pairs = collect_delim_pairs(text, mask);
  const auto matchClose = build_matching_close_table(text.size(), pairs);

  std::vector<AstSymbol> symbols;
  std::vector<std::pair<size_t, ScopeKind>> braceStack;

  auto inside_function_body = [&]() -> bool {
    for (const auto& [closePos, kind] : braceStack) {
      if (kind == ScopeKind::FunctionBody) return true;
    }
    return false;
  };
  auto inside_class_or_struct = [&]() -> bool {
    for (auto it = braceStack.rbegin(); it != braceStack.rend(); ++it) {
      if (it->second == ScopeKind::ClassOrStruct) return true;
      if (it->second == ScopeKind::Namespace) return false;
    }
    return false;
  };

  size_t i = 0;
  const size_t n = text.size();
  while (i < n) {
    if (mask[i] != 0) {
      ++i;
      continue;
    }

    // Pop completed scopes when reaching their closing brace.
    if (text[i] == '}') {
      if (!braceStack.empty() && braceStack.back().first == i) {
        braceStack.pop_back();
      }
      ++i;
      continue;
    }

    // Skip preprocessor lines (#include, #define, etc.).
    if (text[i] == '#') {
      while (i < n && text[i] != '\n') ++i;
      continue;
    }

    if (text[i] == '{') {
      const size_t closePos = matchClose[i];
      if (closePos != std::string::npos) {
        braceStack.emplace_back(closePos, ScopeKind::Other);
      }
      ++i;
      continue;
    }

    if (!is_ident_start(static_cast<unsigned char>(text[i]))) {
      ++i;
      continue;
    }

    const size_t tokStart = i;
    size_t tokEnd = i;
    const std::string_view word = read_ident(text, mask, tokStart, tokEnd);
    i = tokEnd;

    if (inside_function_body()) {
      continue;
    }

    // 1. Namespace / Class / Struct declarations
    if (word == "namespace" || word == "class" || word == "struct") {
      const size_t namePos = skip_ws_and_masked(text, mask, i);
      size_t nameEnd = namePos;
      const std::string_view name = read_ident(text, mask, namePos, nameEnd);
      if (name.empty()) continue;

      // Scan forward until '{' or ';' (skipping inheritance, final, etc.)
      size_t scan = nameEnd;
      size_t openBrace = std::string::npos;
      while (scan < n) {
        if (mask[scan] != 0) {
          ++scan;
          continue;
        }
        if (text[scan] == '{') {
          openBrace = scan;
          break;
        }
        if (text[scan] == ';') {
          break;
        }
        ++scan;
      }
      if (openBrace != std::string::npos && matchClose[openBrace] != std::string::npos) {
        const size_t closeBrace = matchClose[openBrace];
        AstSymbolKind kind = AstSymbolKind::Struct;
        ScopeKind scopeKind = ScopeKind::ClassOrStruct;
        if (word == "namespace") {
          kind = AstSymbolKind::Namespace;
          scopeKind = ScopeKind::Namespace;
        } else if (word == "class") {
          kind = AstSymbolKind::Class;
        }
        symbols.push_back(AstSymbol{
            .name = std::string(name),
            .kind = kind,
            .line = table.offset_to_point(tokStart).line,
            .start_byte = tokStart,
            .end_byte = closeBrace + 1,
        });
        braceStack.emplace_back(closeBrace, scopeKind);
        i = openBrace + 1;
      }
      continue;
    }

    // 2. Lua / Fortran function & subroutine declarations
    if (word == "function" || word == "subroutine" || word == "program") {
      const size_t namePos = skip_ws_and_masked(text, mask, i);
      size_t nameEnd = namePos;
      const std::string_view name = read_ident(text, mask, namePos, nameEnd);
      if (!name.empty()) {
        const size_t lineEnd = text.find('\n', nameEnd);
        symbols.push_back(AstSymbol{
            .name = std::string(name),
            .kind = AstSymbolKind::Function,
            .line = table.offset_to_point(tokStart).line,
            .start_byte = tokStart,
            .end_byte = (lineEnd == std::string::npos) ? n : lineEnd,
        });
        i = nameEnd;
      }
      continue;
    }

    // 3. C / C++ Function or Method definition: `<name> ( ... ) [qualifiers] { ... }`
    if (is_control_keyword(word)) {
      continue;
    }
    const size_t nextPos = skip_ws_and_masked(text, mask, i);
    if (nextPos < n && text[nextPos] == '(' && matchClose[nextPos] != std::string::npos) {
      const size_t closeParen = matchClose[nextPos];
      // Check if followed by '{' before any ';' (allowing const, noexcept, override, -> T, : init)
      size_t scan = closeParen + 1;
      size_t openBrace = std::string::npos;
      while (scan < n) {
        if (mask[scan] != 0) {
          ++scan;
          continue;
        }
        if (text[scan] == '{') {
          openBrace = scan;
          break;
        }
        if (text[scan] == ';') {
          break;
        }
        if (text[scan] == '(' && matchClose[scan] != std::string::npos) {
          scan = matchClose[scan] + 1;
          continue;
        }
        ++scan;
      }
      if (openBrace != std::string::npos && matchClose[openBrace] != std::string::npos) {
        const size_t closeBrace = matchClose[openBrace];
        // Check if qualified with `::` immediately before `tokStart`.
        bool hasScopeQualifier = false;
        size_t back = tokStart;
        while (back > 0 && std::isspace(static_cast<unsigned char>(text[back - 1])) != 0) {
          --back;
        }
        if (back >= 2 && text[back - 1] == ':' && text[back - 2] == ':') {
          hasScopeQualifier = true;
        }
        const bool isMethod = inside_class_or_struct() || hasScopeQualifier;
        symbols.push_back(AstSymbol{
            .name = std::string(word),
            .kind = isMethod ? AstSymbolKind::Method : AstSymbolKind::Function,
            .line = table.offset_to_point(tokStart).line,
            .start_byte = line_decl_start(text, tokStart),
            .end_byte = closeBrace + 1,
        });
        braceStack.emplace_back(closeBrace, ScopeKind::FunctionBody);
        i = openBrace + 1;
      }
    }
  }

  return symbols;
}

std::vector<AstByteRange> ast_ancestors_at_byte_offset(const PieceTable& table,
                                                       size_t byte_offset) {
  const std::string text = table.text();
  const size_t n = text.size();
  if (n == 0) return {};

  const size_t pos = std::min(byte_offset, n - 1);
  const auto mask = build_non_code_mask(text);
  const auto pairs = collect_delim_pairs(text, mask);
  const auto symbols = extract_ast_symbols(table);

  std::vector<AstByteRange> candidates;

  // 1. Identifier / word at `pos`
  size_t probe = pos;
  if (!is_ident_char(static_cast<unsigned char>(text[probe])) && probe > 0 &&
      is_ident_char(static_cast<unsigned char>(text[probe - 1]))) {
    --probe;
  }
  if (is_ident_char(static_cast<unsigned char>(text[probe]))) {
    size_t wStart = probe;
    while (wStart > 0 && is_ident_char(static_cast<unsigned char>(text[wStart - 1]))) {
      --wStart;
    }
    size_t wEnd = probe + 1;
    while (wEnd < n && is_ident_char(static_cast<unsigned char>(text[wEnd]))) {
      ++wEnd;
    }
    candidates.push_back(AstByteRange{wStart, wEnd, "identifier"});
  }

  // 2. Collect enclosing delimiter pairs sorted from smallest to largest
  std::vector<DelimPair> enclosingParens;
  std::vector<DelimPair> enclosingBraces;
  for (const auto& p : pairs) {
    if (p.open <= pos && pos <= p.close) {
      if (p.kind == '{') {
        enclosingBraces.push_back(p);
      } else {
        enclosingParens.push_back(p);
      }
    }
  }
  auto bySpanAsc = [](const DelimPair& a, const DelimPair& b) {
    return (a.close - a.open) < (b.close - b.open);
  };
  std::sort(enclosingParens.begin(), enclosingParens.end(), bySpanAsc);
  std::sort(enclosingBraces.begin(), enclosingBraces.end(), bySpanAsc);

  for (const auto& p : enclosingParens) {
    candidates.push_back(AstByteRange{
        p.open, p.close + 1,
        (p.kind == '(') ? "parenthesized_expression" : "subscript_expression"});
    // Include preceding callee/object identifier if immediately before `(` or `[`
    size_t calleeEnd = p.open;
    while (calleeEnd > 0 && std::isspace(static_cast<unsigned char>(text[calleeEnd - 1])) != 0) {
      --calleeEnd;
    }
    if (calleeEnd > 0 && is_ident_char(static_cast<unsigned char>(text[calleeEnd - 1]))) {
      size_t calleeStart = calleeEnd - 1;
      while (calleeStart > 0 &&
             (is_ident_char(static_cast<unsigned char>(text[calleeStart - 1])) ||
              text[calleeStart - 1] == '.' || text[calleeStart - 1] == ':')) {
        --calleeStart;
      }
      candidates.push_back(AstByteRange{calleeStart, p.close + 1, "call_expression"});
    }
  }

  // 3. Enclosing statement within innermost `{ ... }` (or file bounds)
  const size_t blockStart = enclosingBraces.empty() ? 0 : (enclosingBraces.front().open + 1);
  const size_t blockEnd = enclosingBraces.empty() ? n : enclosingBraces.front().close;
  if (pos >= blockStart && pos < blockEnd) {
    size_t stmtStart = pos;
    int depth = 0;
    while (stmtStart > blockStart) {
      const size_t prev = stmtStart - 1;
      if (mask[prev] == 0) {
        const char c = text[prev];
        if (c == ')' || c == ']' || c == '}') {
          ++depth;
        } else if (c == '(' || c == '[' || c == '{') {
          if (depth > 0) --depth;
        } else if (depth == 0 && (c == ';' || c == '{' || c == '}')) {
          break;
        }
      }
      --stmtStart;
    }
    while (stmtStart < blockEnd &&
           std::isspace(static_cast<unsigned char>(text[stmtStart])) != 0) {
      ++stmtStart;
    }

    size_t stmtEnd = pos;
    depth = 0;
    while (stmtEnd < blockEnd) {
      if (mask[stmtEnd] == 0) {
        const char c = text[stmtEnd];
        if (c == '(' || c == '[' || c == '{') {
          ++depth;
        } else if (c == ')' || c == ']' || c == '}') {
          if (depth > 0) --depth;
        } else if (depth == 0 && c == ';') {
          ++stmtEnd;  // Include terminating semicolon
          break;
        }
      }
      ++stmtEnd;
    }
    while (stmtEnd > stmtStart &&
           std::isspace(static_cast<unsigned char>(text[stmtEnd - 1])) != 0) {
      --stmtEnd;
    }
    if (stmtStart <= pos && pos < stmtEnd && stmtEnd > stmtStart) {
      candidates.push_back(AstByteRange{stmtStart, stmtEnd, "statement"});
    }
  }

  // 4. Enclosing compound blocks `{ ... }`, loops (`for`/`while`/`do`), and symbol declarations
  for (const auto& b : enclosingBraces) {
    candidates.push_back(AstByteRange{b.open, b.close + 1, "compound_statement"});

    // Check if this `{ ... }` is the body of a `for (...)`, `while (...)`, or `do { ... } while (...);` loop.
    size_t hdrEnd = b.open;
    while (hdrEnd > 0 &&
           (std::isspace(static_cast<unsigned char>(text[hdrEnd - 1])) != 0 || mask[hdrEnd - 1] != 0)) {
      --hdrEnd;
    }
    if (hdrEnd > 0 && text[hdrEnd - 1] == ')') {
      for (const auto& p : pairs) {
        if (p.kind == '(' && p.close == hdrEnd - 1) {
          size_t kwEnd = p.open;
          while (kwEnd > 0 &&
                 (std::isspace(static_cast<unsigned char>(text[kwEnd - 1])) != 0 || mask[kwEnd - 1] != 0)) {
            --kwEnd;
          }
          size_t kwStart = kwEnd;
          while (kwStart > 0 && is_ident_char(static_cast<unsigned char>(text[kwStart - 1]))) {
            --kwStart;
          }
          const std::string_view kw(text.data() + kwStart, kwEnd - kwStart);
          if (kw == "for" || kw == "while") {
            candidates.push_back(AstByteRange{
                kwStart, b.close + 1,
                kw == "for" ? "for_statement" : "while_statement"});
          }
          break;
        }
      }
    } else if (hdrEnd > 0 && is_ident_char(static_cast<unsigned char>(text[hdrEnd - 1]))) {
      size_t kwStart = hdrEnd;
      while (kwStart > 0 && is_ident_char(static_cast<unsigned char>(text[kwStart - 1]))) {
        --kwStart;
      }
      if (std::string_view(text.data() + kwStart, hdrEnd - kwStart) == "do") {
        size_t doEnd = b.close + 1;
        size_t scan = doEnd;
        while (scan < n && (mask[scan] != 0 || text[scan] != ';')) ++scan;
        if (scan < n && text[scan] == ';') doEnd = scan + 1;
        candidates.push_back(AstByteRange{kwStart, doEnd, "do_statement"});
      }
    }

    for (const auto& sym : symbols) {
      if (sym.end_byte == b.close + 1 && sym.start_byte <= b.open) {
        std::string kind = "function_definition";
        size_t symEnd = sym.end_byte;
        if (sym.kind == AstSymbolKind::Class || sym.kind == AstSymbolKind::Struct) {
          kind = "class_specifier";
          size_t semi = symEnd;
          while (semi < n && (text[semi] == ' ' || text[semi] == '\t')) ++semi;
          if (semi < n && mask[semi] == 0 && text[semi] == ';') {
            symEnd = semi + 1;
          }
        } else if (sym.kind == AstSymbolKind::Namespace) {
          kind = "namespace_definition";
        }
        candidates.push_back(AstByteRange{sym.start_byte, symEnd, std::move(kind)});
      }
    }
  }

  // 5. Full document (`translation_unit`)
  candidates.push_back(AstByteRange{0, n, "translation_unit"});

  // Sort by ascending byte length and filter into a strictly monotonically nested chain.
  std::stable_sort(candidates.begin(), candidates.end(),
                   [](const AstByteRange& a, const AstByteRange& b) {
                     return (a.end_byte - a.start_byte) < (b.end_byte - b.start_byte);
                   });

  std::vector<AstByteRange> chain;
  for (const auto& cand : candidates) {
    if (cand.end_byte <= cand.start_byte) continue;
    if (chain.empty()) {
      chain.push_back(cand);
      continue;
    }
    const auto& prev = chain.back();
    if (cand.start_byte <= prev.start_byte && cand.end_byte >= prev.end_byte &&
        (cand.end_byte - cand.start_byte) > (prev.end_byte - prev.start_byte)) {
      chain.push_back(cand);
    }
  }
  return chain;
}

}  // namespace gridlock::core::editor
