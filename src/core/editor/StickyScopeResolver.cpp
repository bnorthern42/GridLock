/**
 * @file StickyScopeResolver.cpp
 * @brief Implementation of `StickyScopeResolver` over `PieceTable` and `AstOutline`.
 */

#include "StickyScopeResolver.hpp"
#include "AstOutline.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>

namespace gridlock::core::editor {

namespace {

bool is_ident_start(unsigned char c) noexcept {
  return std::isalpha(c) != 0 || c == '_';
}

bool is_ident_char(unsigned char c) noexcept {
  return std::isalnum(c) != 0 || c == '_';
}

std::vector<uint8_t> build_non_code_mask(std::string_view text) {
  std::vector<uint8_t> mask(text.size(), 0);
  const size_t n = text.size();
  size_t i = 0;
  while (i < n) {
    if (i + 1 < n && text[i] == '/' && text[i + 1] == '/') {
      while (i < n && text[i] != '\n') mask[i++] = 1;
      continue;
    }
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
    if (text[i] == '"' || text[i] == '\'') {
      const char q = text[i];
      mask[i++] = 1;
      while (i < n) {
        if (text[i] == '\\' && i + 1 < n) {
          mask[i++] = 1;
          mask[i++] = 1;
          continue;
        }
        const char c = text[i];
        mask[i++] = 1;
        if (c == q) break;
      }
      continue;
    }
    ++i;
  }
  return mask;
}

std::vector<size_t> build_matching_close(std::string_view text,
                                         const std::vector<uint8_t>& mask) {
  std::vector<size_t> match(text.size(), std::string::npos);
  std::vector<std::pair<char, size_t>> stack;
  for (size_t i = 0; i < text.size(); ++i) {
    if (mask[i] != 0) continue;
    const char c = text[i];
    if (c == '(' || c == '{') {
      stack.emplace_back(c, i);
    } else if (c == ')' || c == '}') {
      const char expected = (c == ')') ? '(' : '{';
      for (size_t k = stack.size(); k > 0; --k) {
        if (stack[k - 1].first == expected) {
          match[stack[k - 1].second] = i;
          stack.resize(k - 1);
          break;
        }
      }
    }
  }
  return match;
}

size_t skip_ws_and_masked(std::string_view text, const std::vector<uint8_t>& mask, size_t pos) {
  while (pos < text.size() &&
         (mask[pos] != 0 || std::isspace(static_cast<unsigned char>(text[pos])) != 0)) {
    ++pos;
  }
  return pos;
}

}  // namespace

std::vector<StickyScopeRange> StickyScopeResolver::extract_scopes(const PieceTable& table) {
  const std::string text = table.text();
  if (text.empty()) return {};

  std::vector<StickyScopeRange> scopes;

  // 1. Add namespace, class, struct, and function/method scopes from AstOutline.
  for (const auto& sym : extract_ast_symbols(table)) {
    if (sym.end_byte <= sym.start_byte) continue;
    const size_t endLine = table.offset_to_point(sym.end_byte - 1).line;
    if (endLine <= sym.line) continue;

    StickyScopeKind kind = StickyScopeKind::Function;
    std::string nodeKind = "function_definition";
    switch (sym.kind) {
      case AstSymbolKind::Namespace:
        kind = StickyScopeKind::Namespace;
        nodeKind = "namespace_definition";
        break;
      case AstSymbolKind::Class:
        kind = StickyScopeKind::Class;
        nodeKind = "class_specifier";
        break;
      case AstSymbolKind::Struct:
        kind = StickyScopeKind::Struct;
        nodeKind = "struct_specifier";
        break;
      case AstSymbolKind::Function:
      case AstSymbolKind::Method:
        kind = StickyScopeKind::Function;
        nodeKind = "function_definition";
        break;
    }
    scopes.push_back(StickyScopeRange{kind, sym.line, endLine, std::move(nodeKind)});
  }

  // 2. Scan for `for (...) { ... }` and `while (...) { ... }` loop headers.
  const auto mask = build_non_code_mask(text);
  const auto matchClose = build_matching_close(text, mask);
  const size_t n = text.size();
  size_t i = 0;
  while (i < n) {
    if (mask[i] != 0 || !is_ident_start(static_cast<unsigned char>(text[i]))) {
      ++i;
      continue;
    }
    const size_t start = i;
    while (i < n && mask[i] == 0 && is_ident_char(static_cast<unsigned char>(text[i]))) {
      ++i;
    }
    const std::string_view word(text.data() + start, i - start);
    if (word != "for" && word != "while") continue;

    const size_t openParen = skip_ws_and_masked(text, mask, i);
    if (openParen >= n || text[openParen] != '(' || matchClose[openParen] == std::string::npos) {
      continue;
    }
    const size_t openBrace = skip_ws_and_masked(text, mask, matchClose[openParen] + 1);
    if (openBrace >= n || text[openBrace] != '{' || matchClose[openBrace] == std::string::npos) {
      continue;
    }
    const size_t startLine = table.offset_to_point(start).line;
    const size_t endLine = table.offset_to_point(matchClose[openBrace]).line;
    if (endLine > startLine) {
      const bool isFor = (word == "for");
      scopes.push_back(StickyScopeRange{
          isFor ? StickyScopeKind::ForLoop : StickyScopeKind::WhileLoop,
          startLine,
          endLine,
          isFor ? "for_statement" : "while_statement",
      });
    }
  }

  std::sort(scopes.begin(), scopes.end(), [](const StickyScopeRange& a, const StickyScopeRange& b) {
    if (a.start_line != b.start_line) return a.start_line < b.start_line;
    return a.end_line > b.end_line;
  });
  return scopes;
}

std::vector<StickyScopeHeader> StickyScopeResolver::resolve(const PieceTable& table,
                                                            size_t first_visible_line,
                                                            size_t max_sticky_lines) {
  if (first_visible_line == 0 || max_sticky_lines == 0 || table.line_count() == 0) {
    return {};
  }

  const auto scopes = extract_scopes(table);
  std::vector<StickyScopeHeader> headers;
  headers.reserve(max_sticky_lines);

  for (const auto& sc : scopes) {
    // Exclude scopes whose header is already visible or whose body has already closed.
    if (sc.start_line >= first_visible_line || sc.end_line <= first_visible_line) {
      continue;
    }
    if (!headers.empty() && headers.back().line == sc.start_line) {
      continue;
    }
    const LineRange lr = table.line_range(sc.start_line);
    headers.push_back(StickyScopeHeader{
        .line = sc.start_line,
        .kind = sc.kind,
        .text = table.slice(lr.start_byte, lr.content_length()),
        .node_kind = sc.node_kind,
    });
    if (headers.size() >= max_sticky_lines) {
      break;
    }
  }

  return headers;
}

}  // namespace gridlock::core::editor
