/**
 * @file VimTextObjectResolver.cpp
 * @brief Standard (`iw/aw`, quotes, balanced `()[]{}<>`) and AST-aware (`if/af`, `ic/ac`, `il/al`)
 *        UTF-8 text-object byte-span resolver over `PieceTable`.
 */

#include "VimTextObjectResolver.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::editor {

namespace {

[[nodiscard]] bool is_horiz_space(uint32_t cp) noexcept {
  return cp == ' ' || cp == '\t';
}

[[nodiscard]] int word_char_class(uint32_t cp, bool big_word) noexcept {
  if (cp == '\n' || cp == '\r' || is_horiz_space(cp)) return 0;
  if (big_word) return 1;
  if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
      (cp >= '0' && cp <= '9') || cp == '_' || cp >= 0x80u) {
    return 1;
  }
  return 2;
}

[[nodiscard]] std::vector<uint8_t> build_code_mask(std::string_view text) {
  const size_t n = text.size();
  std::vector<uint8_t> mask(n, 0);
  size_t i = 0;
  while (i < n) {
    const char c = text[i];
    if (c == '/' && i + 1 < n && text[i + 1] == '/') {
      while (i < n && text[i] != '\n') mask[i++] = 1;
      continue;
    }
    if (c == '/' && i + 1 < n && text[i + 1] == '*') {
      mask[i++] = 1;
      mask[i++] = 1;
      while (i < n) {
        if (text[i] == '*' && i + 1 < n && text[i + 1] == '/') {
          mask[i++] = 1;
          mask[i++] = 1;
          break;
        }
        mask[i++] = 1;
      }
      continue;
    }
    if (c == '"' || c == '\'') {
      const char quote = c;
      mask[i++] = 1;
      while (i < n && text[i] != '\n') {
        if (text[i] == '\\' && i + 1 < n) {
          mask[i++] = 1;
          mask[i++] = 1;
          continue;
        }
        mask[i] = 1;
        if (text[i] == quote) {
          ++i;
          break;
        }
        ++i;
      }
      continue;
    }
    ++i;
  }
  return mask;
}

[[nodiscard]] VimByteSpan make_brace_inner_or_around_span(const PieceTable& table,
                                                          size_t open_byte,
                                                          size_t close_byte,
                                                          bool inner) {
  if (!inner) {
    return VimByteSpan{open_byte, close_byte + 1, false, true};
  }
  const size_t open_line = table.offset_to_point(open_byte).line;
  const size_t close_line = table.offset_to_point(close_byte).line;
  if (close_line > open_line) {
    const LineRange open_lr = table.line_range(open_line);
    const LineRange close_lr = table.line_range(close_line);
    bool open_eol_clean = true;
    for (size_t b = open_byte + 1; b < open_lr.content_end_byte; ++b) {
      const std::string ch = table.slice(b, 1);
      if (!ch.empty() && ch[0] != ' ' && ch[0] != '\t') {
        open_eol_clean = false;
        break;
      }
    }
    bool close_bol_clean = true;
    for (size_t b = close_lr.start_byte; b < close_byte; ++b) {
      const std::string ch = table.slice(b, 1);
      if (!ch.empty() && ch[0] != ' ' && ch[0] != '\t') {
        close_bol_clean = false;
        break;
      }
    }
    if (open_eol_clean && close_bol_clean) {
      if (close_line > open_line + 1) {
        const size_t inner_start = table.line_range(open_line + 1).start_byte;
        const size_t inner_end = table.line_range(close_line - 1).end_byte;
        return VimByteSpan{inner_start, inner_end, true, true};
      }
      return VimByteSpan{open_lr.end_byte, open_lr.end_byte, false, true};
    }
  }
  return VimByteSpan{open_byte + 1, close_byte, false, true};
}

[[nodiscard]] VimByteSpan resolve_word_object(const PieceTable& table,
                                              size_t cursor_byte,
                                              bool inner,
                                              bool big_word,
                                              size_t count) {
  if (table.empty()) return {};
  const size_t clamped = std::min(cursor_byte, table.byte_length() - 1);
  const size_t ln = table.offset_to_point(clamped).line;
  const LineRange lr = table.line_range(ln);
  if (lr.content_end_byte <= lr.start_byte) {
    return VimByteSpan{lr.start_byte, lr.content_end_byte, false, true};
  }

  const std::string line = table.slice(lr.start_byte, lr.content_end_byte - lr.start_byte);
  struct CpRun {
    size_t start;
    size_t end;
    int cls;
  };
  std::vector<CpRun> runs;
  size_t pos = 0;
  while (pos < line.size()) {
    size_t next = pos;
    const uint32_t cp = utf8::decode_next(line, pos, &next);
    if (next <= pos) break;
    const int cls = word_char_class(cp, big_word);
    if (!runs.empty() && runs.back().cls == cls) {
      runs.back().end = next;
    } else {
      runs.push_back(CpRun{pos, next, cls});
    }
    pos = next;
  }
  if (runs.empty()) return {};

  const size_t rel = std::min(clamped - lr.start_byte, line.size() - 1);
  size_t idx = 0;
  for (size_t i = 0; i < runs.size(); ++i) {
    if (runs[i].start <= rel && rel < runs[i].end) {
      idx = i;
      break;
    }
  }

  const size_t mult = std::max<size_t>(1, count);
  if (inner) {
    const size_t end_idx = std::min(runs.size() - 1, idx + mult - 1);
    return VimByteSpan{lr.start_byte + runs[idx].start, lr.start_byte + runs[end_idx].end, false, true};
  }

  // `aw` / `aW`
  size_t s_run = idx;
  size_t e_run = idx;
  if (runs[idx].cls == 0) {
    if (idx + 1 < runs.size()) {
      e_run = std::min(runs.size() - 1, idx + 2 * mult - 1);
    } else if (idx > 0) {
      s_run = idx - 1;
    }
  } else {
    // Advance `mult` words, consuming trailing whitespace if available, else leading whitespace.
    for (size_t c = 1; c < mult && e_run + 2 < runs.size(); ++c) {
      e_run += 2;
    }
    if (e_run + 1 < runs.size() && runs[e_run + 1].cls == 0) {
      ++e_run;
    } else if (s_run > 0 && runs[s_run - 1].cls == 0) {
      --s_run;
    }
  }
  return VimByteSpan{lr.start_byte + runs[s_run].start, lr.start_byte + runs[e_run].end, false, true};
}

[[nodiscard]] VimByteSpan resolve_quote_object(const PieceTable& table,
                                               size_t cursor_byte,
                                               bool inner,
                                               char quote_ch) {
  if (table.empty()) return {};
  const size_t clamped = std::min(cursor_byte, table.byte_length() - 1);
  const size_t ln = table.offset_to_point(clamped).line;
  const LineRange lr = table.line_range(ln);
  const std::string line = table.slice(lr.start_byte, lr.content_end_byte - lr.start_byte);

  std::vector<size_t> quotes;
  for (size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '\\' && i + 1 < line.size()) {
      ++i;
      continue;
    }
    if (line[i] == quote_ch) {
      quotes.push_back(lr.start_byte + i);
    }
  }
  if (quotes.size() < 2) return {};

  for (size_t k = 0; k + 1 < quotes.size(); k += 2) {
    if (quotes[k] <= clamped && clamped <= quotes[k + 1]) {
      return inner ? VimByteSpan{quotes[k] + 1, quotes[k + 1], false, true}
                   : VimByteSpan{quotes[k], quotes[k + 1] + 1, false, true};
    }
  }
  for (size_t k = 0; k + 1 < quotes.size(); k += 2) {
    if (quotes[k] > clamped) {
      return inner ? VimByteSpan{quotes[k] + 1, quotes[k + 1], false, true}
                   : VimByteSpan{quotes[k], quotes[k + 1] + 1, false, true};
    }
  }
  return {};
}

[[nodiscard]] VimByteSpan resolve_balanced_delim(const PieceTable& table,
                                                 size_t cursor_byte,
                                                 bool inner,
                                                 char open_ch,
                                                 char close_ch,
                                                 size_t count) {
  const std::string text = table.text();
  if (text.empty()) return {};
  const size_t pos = std::min(cursor_byte, text.size() - 1);
  const auto mask = build_code_mask(text);

  struct Pair {
    size_t open;
    size_t close;
  };
  std::vector<size_t> stack;
  std::vector<Pair> pairs;
  for (size_t i = 0; i < text.size(); ++i) {
    if (mask[i] != 0) continue;
    const char c = text[i];
    if (open_ch == '<' && c == '>' && i > 0 && text[i - 1] == '-') {
      continue;  // Skip `->` member access operator when matching `<...>`
    }
    if (c == open_ch) {
      stack.push_back(i);
    } else if (c == close_ch && !stack.empty()) {
      pairs.push_back(Pair{stack.back(), i});
      stack.pop_back();
    }
  }

  std::vector<Pair> enclosing;
  for (const auto& p : pairs) {
    if (p.open <= pos && pos <= p.close) {
      enclosing.push_back(p);
    }
  }
  std::sort(enclosing.begin(), enclosing.end(), [](const Pair& a, const Pair& b) {
    return (a.close - a.open) < (b.close - b.open);
  });

  Pair chosen{0, 0};
  bool found = false;
  if (!enclosing.empty()) {
    const size_t idx = std::min(std::max<size_t>(1, count) - 1, enclosing.size() - 1);
    chosen = enclosing[idx];
    found = true;
  } else {
    // Forward search on the same line when cursor sits before `( ... )` / `{ ... }`.
    const LineRange lr = table.line_range(table.offset_to_point(pos).line);
    for (const auto& p : pairs) {
      if (p.open > pos && p.open < lr.content_end_byte) {
        if (!found || p.open < chosen.open) {
          chosen = p;
          found = true;
        }
      }
    }
  }
  if (!found) return {};

  if (open_ch == '{') {
    return make_brace_inner_or_around_span(table, chosen.open, chosen.close, inner);
  }
  return inner ? VimByteSpan{chosen.open + 1, chosen.close, false, true}
               : VimByteSpan{chosen.open, chosen.close + 1, false, true};
}

[[nodiscard]] bool matches_ast_target(std::string_view node_type, char object_char) noexcept {
  if (object_char == 'f') {
    return node_type == "function_definition" || node_type == "method_declaration" ||
           node_type == "lambda_expression";
  }
  if (object_char == 'c') {
    return node_type == "class_specifier" || node_type == "struct_specifier";
  }
  if (object_char == 'l') {
    return node_type == "for_statement" || node_type == "while_statement" ||
           node_type == "do_statement" || node_type == "for_range_loop";
  }
  return false;
}

[[nodiscard]] VimByteSpan resolve_ast_object(const PieceTable& table,
                                             size_t cursor_byte,
                                             bool inner,
                                             char object_char,
                                             size_t count,
                                             const VimTextObjectResolver::AstAncestorFn& ast_fn) {
  if (table.empty()) return {};
  const size_t pos = std::min(cursor_byte, table.byte_length() - 1);
  const auto chain = ast_fn ? ast_fn(table, pos) : ast_ancestors_at_byte_offset(table, pos);

  std::vector<AstByteRange> matches;
  for (const auto& node : chain) {
    if (matches_ast_target(node.node_kind, object_char)) {
      matches.push_back(node);
    }
  }

  if (matches.empty()) {
    // Graceful brace-block fallback when no matching AST construct encloses the cursor.
    return resolve_balanced_delim(table, pos, inner, '{', '}', count);
  }

  const size_t idx = std::min(std::max<size_t>(1, count) - 1, matches.size() - 1);
  const AstByteRange target = matches[idx];
  const std::string text = table.text();
  const auto mask = build_code_mask(text);

  if (!inner) {
    // Expand to full linewise span when the AST construct cleanly owns its start and end lines.
    const size_t start_ln = table.offset_to_point(target.start_byte).line;
    const size_t end_probe = target.end_byte > target.start_byte ? (target.end_byte - 1) : target.start_byte;
    const size_t end_ln = table.offset_to_point(end_probe).line;
    const LineRange slr = table.line_range(start_ln);
    const LineRange elr = table.line_range(end_ln);
    bool clean_lead = true;
    for (size_t b = slr.start_byte; b < target.start_byte; ++b) {
      if (text[b] != ' ' && text[b] != '\t') {
        clean_lead = false;
        break;
      }
    }
    bool clean_trail = true;
    for (size_t b = target.end_byte; b < elr.content_end_byte; ++b) {
      if (text[b] != ' ' && text[b] != '\t') {
        clean_trail = false;
        break;
      }
    }
    if (clean_lead && clean_trail) {
      return VimByteSpan{slr.start_byte, elr.end_byte, true, true};
    }
    return VimByteSpan{target.start_byte, target.end_byte, false, true};
  }

  // `inner == true`: locate the top-level `{ ... }` body of `target`.
  size_t open_brace = std::string::npos;
  size_t close_brace = std::string::npos;
  int paren_depth = 0;
  int brace_depth = 0;
  for (size_t i = target.start_byte; i < target.end_byte && i < text.size(); ++i) {
    if (mask[i] != 0) continue;
    const char c = text[i];
    if (open_brace == std::string::npos) {
      if (c == '(') ++paren_depth;
      else if (c == ')' && paren_depth > 0) --paren_depth;
      else if (c == '{' && paren_depth == 0) {
        open_brace = i;
        brace_depth = 1;
      }
    } else {
      if (c == '{') ++brace_depth;
      else if (c == '}') {
        --brace_depth;
        if (brace_depth == 0) {
          close_brace = i;
          break;
        }
      }
    }
  }
  if (open_brace != std::string::npos && close_brace != std::string::npos && close_brace > open_brace) {
    return make_brace_inner_or_around_span(table, open_brace, close_brace, true);
  }
  return VimByteSpan{target.start_byte, target.end_byte, false, true};
}

}  // namespace

VimByteSpan VimTextObjectResolver::resolve(const PieceTable& table,
                                           size_t cursor_byte,
                                           bool inner,
                                           char object_char,
                                           size_t count,
                                           const AstAncestorFn& ast_fn) {
  switch (object_char) {
    case 'w':
      return resolve_word_object(table, cursor_byte, inner, false, count);
    case 'W':
      return resolve_word_object(table, cursor_byte, inner, true, count);
    case '"':
    case '\'':
    case '`':
      return resolve_quote_object(table, cursor_byte, inner, object_char);
    case '(':
    case ')':
    case 'b':
      return resolve_balanced_delim(table, cursor_byte, inner, '(', ')', count);
    case '[':
    case ']':
      return resolve_balanced_delim(table, cursor_byte, inner, '[', ']', count);
    case '{':
    case '}':
    case 'B':
      return resolve_balanced_delim(table, cursor_byte, inner, '{', '}', count);
    case '<':
    case '>':
      return resolve_balanced_delim(table, cursor_byte, inner, '<', '>', count);
    case 'f':
    case 'c':
    case 'l':
      return resolve_ast_object(table, cursor_byte, inner, object_char, count, ast_fn);
    default:
      return {};
  }
}

}  // namespace gridlock::core::editor
