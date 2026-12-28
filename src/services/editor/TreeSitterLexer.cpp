/**
 * @file TreeSitterLexer.cpp
 * @brief Registry-driven, cluster-safe lexical syntax highlighters (generic rule engine plus
 *        bespoke Markdown, TOML, YAML, and CSV line tokenizers).
 */

#include "TreeSitterLexer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::services::editor {

namespace {

[[nodiscard]] std::string to_ascii_lower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

[[nodiscard]] bool is_ident_start(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalpha(u) != 0 || c == '_' || u >= 0x80u;
}

[[nodiscard]] bool is_ident_char(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalnum(u) != 0 || c == '_' || u >= 0x80u;
}

[[nodiscard]] bool is_md_word_char(char c) noexcept {
  const auto uc = static_cast<unsigned char>(c);
  return std::isalnum(uc) != 0 || c == '_';
}

[[nodiscard]] bool in_sorted_vec(const std::vector<std::string>& sorted,
                                 std::string_view word) noexcept {
  return std::binary_search(sorted.begin(), sorted.end(), word);
}

void lex_markdown_inline(std::string_view line,
                         size_t start_pos,
                         LexerLineState& state,
                         std::vector<HighlightSpan>& out) {
  const size_t n = line.size();
  auto push = [&](size_t s, size_t len, TokenKind k, uint8_t flags = HighlightStyle::None) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k, flags});
  };

  size_t i = start_pos;
  while (i < n) {
    const char c = line[i];

    // Escaped Markdown punctuation (\*, \`, \[, etc.)
    if (c == '\\' && i + 1 < n) {
      i += 2;
      continue;
    }

    // Inline or start of multi-line HTML comment: <!-- ... -->
    if (c == '<' && i + 3 < n && line.substr(i, 4) == "<!--") {
      const size_t close = line.find("-->", i + 4);
      if (close == std::string_view::npos) {
        push(i, n - i, TokenKind::Comment, HighlightStyle::Italic);
        state.inHtmlComment = true;
        return;
      }
      push(i, close + 3 - i, TokenKind::Comment, HighlightStyle::Italic);
      i = close + 3;
      continue;
    }

    // Inline code spans: `code` or ``code with ` tick``
    if (c == '`') {
      size_t bt = 0;
      while (i + bt < n && line[i + bt] == '`') ++bt;
      size_t j = i + bt;
      size_t close_pos = std::string_view::npos;
      while (j < n) {
        if (line[j] == '`') {
          size_t run = 0;
          while (j + run < n && line[j + run] == '`') ++run;
          if (run == bt) {
            close_pos = j;
            break;
          }
          j += run;
        } else {
          ++j;
        }
      }
      if (close_pos != std::string_view::npos) {
        push(i, close_pos + bt - i, TokenKind::String);
        i = close_pos + bt;
        continue;
      }
      i += bt;
      continue;
    }

    // Autolinks: <https://...>, <http://...>, <mailto:...>
    if (c == '<' &&
        (line.substr(i).starts_with("<https://") || line.substr(i).starts_with("<http://") ||
         line.substr(i).starts_with("<mailto:"))) {
      const size_t close = line.find('>', i + 1);
      if (close != std::string_view::npos &&
          line.substr(i + 1, close - i - 1).find(' ') == std::string_view::npos) {
        push(i, 1, TokenKind::Operator);
        push(i + 1, close - i - 1, TokenKind::String, HighlightStyle::Underline);
        push(close, 1, TokenKind::Operator);
        i = close + 1;
        continue;
      }
    }

    // Images ![alt](url) and Links [text](url) / [text][ref]
    if ((c == '[' || (c == '!' && i + 1 < n && line[i + 1] == '['))) {
      const bool is_img = (c == '!');
      const size_t lbrack = is_img ? (i + 1) : i;
      const size_t rbrack = line.find(']', lbrack + 1);
      if (rbrack != std::string_view::npos && rbrack + 1 < n) {
        const char next_ch = line[rbrack + 1];
        if (next_ch == '(' || next_ch == '[') {
          const char close_ch = (next_ch == '(') ? ')' : ']';
          const size_t close = line.find(close_ch, rbrack + 2);
          if (close != std::string_view::npos) {
            if (is_img) push(i, 1, TokenKind::Operator);
            push(lbrack, 1, TokenKind::Operator);
            push(lbrack + 1, rbrack - lbrack - 1, TokenKind::Function);
            push(rbrack, 2, TokenKind::Operator);
            push(rbrack + 2, close - rbrack - 2, TokenKind::String,
                 next_ch == '(' ? HighlightStyle::Underline : HighlightStyle::None);
            push(close, 1, TokenKind::Operator);
            i = close + 1;
            continue;
          }
        }
      }
    }

    // Strikethrough: ~~text~~
    if (c == '~' && i + 1 < n && line[i + 1] == '~' && i + 2 < n && line[i + 2] != ' ') {
      const size_t close = line.find("~~", i + 2);
      if (close != std::string_view::npos && close > i + 2) {
        push(i, 2, TokenKind::Comment);
        push(i + 2, close - (i + 2), TokenKind::Comment, HighlightStyle::StrikeOut);
        push(close, 2, TokenKind::Comment);
        i = close + 2;
        continue;
      }
    }

    // Bold: **text** or __text__ (word-boundary guarded for __)
    if ((c == '*' || c == '_') && i + 1 < n && line[i + 1] == c && i + 2 < n &&
        line[i + 2] != ' ' && line[i + 2] != c) {
      const bool prev_ok = (c == '*') || (i == 0 || !is_md_word_char(line[i - 1]));
      if (prev_ok) {
        const std::string_view marker = (c == '*') ? "**" : "__";
        const size_t close = line.find(marker, i + 2);
        const bool next_ok = (close != std::string_view::npos) &&
                             ((c == '*') || (close + 2 >= n || !is_md_word_char(line[close + 2])));
        if (close != std::string_view::npos && close > i + 2 && line[close - 1] != ' ' && next_ok) {
          push(i, 2, TokenKind::Comment);
          push(i + 2, close - (i + 2), TokenKind::Type, HighlightStyle::Bold);
          push(close, 2, TokenKind::Comment);
          i = close + 2;
          continue;
        }
      }
    }

    // Italic: *text* or _text_ (strict word-boundary guard for _)
    if ((c == '*' || c == '_') && i + 1 < n && line[i + 1] != ' ' && line[i + 1] != c) {
      const bool prev_ok = (c == '*') || (i == 0 || !is_md_word_char(line[i - 1]));
      if (prev_ok) {
        size_t close = std::string_view::npos;
        for (size_t j = i + 1; j < n; ++j) {
          if (line[j] == '\\' && j + 1 < n) {
            ++j;
            continue;
          }
          if (line[j] == c) {
            if (line[j - 1] != ' ' &&
                ((c == '*') || (j + 1 >= n || !is_md_word_char(line[j + 1])))) {
              close = j;
              break;
            }
          }
        }
        if (close != std::string_view::npos && close > i + 1) {
          push(i, 1, TokenKind::Comment);
          push(i + 1, close - (i + 1), TokenKind::Preprocessor, HighlightStyle::Italic);
          push(close, 1, TokenKind::Comment);
          i = close + 1;
          continue;
        }
      }
    }

    ++i;
  }
}

void lex_toml_value_tokens(std::string_view line, size_t start_pos, std::vector<HighlightSpan>& out) {
  const size_t n = line.size();
  auto push = [&](size_t s, size_t len, TokenKind k, uint8_t flags = HighlightStyle::None) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k, flags});
  };
  size_t i = start_pos;
  while (i < n) {
    const char c = line[i];
    if (c == '#') {
      push(i, n - i, TokenKind::Comment);
      return;
    }
    if (c == '"' || c == '\'') {
      const char q = c;
      const size_t s = i++;
      while (i < n) {
        if (q == '"' && line[i] == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        if (line[i++] == q) break;
      }
      push(s, i - s, TokenKind::String);
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(c)) != 0 ||
        ((c == '-' || c == '+') && i + 1 < n &&
         std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0)) {
      const size_t s = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == '.' ||
                       line[i] == '_' || line[i] == '-' || line[i] == ':')) {
        ++i;
      }
      push(s, i - s, TokenKind::Number);
      continue;
    }
    if (is_ident_start(c)) {
      const size_t s = i++;
      while (i < n && (is_ident_char(line[i]) || line[i] == '-')) ++i;
      const std::string_view w = line.substr(s, i - s);
      if (w == "true" || w == "false" || w == "inf" || w == "nan") {
        push(s, w.size(), TokenKind::Keyword);
      }
      continue;
    }
    ++i;
  }
}

}  // namespace

namespace detail {

void lex_markdown_line(std::string_view line, LexerLineState& state, std::vector<HighlightSpan>& out) {
  out.clear();
  if (line.empty()) return;

  const size_t n = line.size();
  auto push = [&](size_t s, size_t len, TokenKind k, uint8_t flags = HighlightStyle::None) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k, flags});
  };

  size_t pos = 0;

  if (state.inHtmlComment) {
    const size_t close = line.find("-->");
    if (close == std::string_view::npos) {
      push(0, n, TokenKind::Comment, HighlightStyle::Italic);
      return;
    }
    push(0, close + 3, TokenKind::Comment, HighlightStyle::Italic);
    state.inHtmlComment = false;
    pos = close + 3;
    if (pos >= n) return;
    lex_markdown_inline(line, pos, state, out);
    return;
  }

  size_t indent = 0;
  while (indent < n && line[indent] == ' ') ++indent;

  if (indent <= 3 && indent < n && (line[indent] == '`' || line[indent] == '~')) {
    const char fc = line[indent];
    size_t run = 0;
    while (indent + run < n && line[indent + run] == fc) ++run;
    if (run >= 3) {
      const std::string_view rest = line.substr(indent + run);
      if (state.inFence) {
        const bool only_ws = std::all_of(rest.begin(), rest.end(), [](char ch) {
          return ch == ' ' || ch == '\t' || ch == '\r';
        });
        if (fc == state.fenceChar && run >= state.fenceLen && only_ws) {
          push(indent, run, TokenKind::Preprocessor);
          state.inFence = false;
          state.fenceLen = 0;
          return;
        }
      } else if (fc == '~' || rest.find('`') == std::string_view::npos) {
        push(indent, run, TokenKind::Preprocessor);
        size_t info_s = indent + run;
        while (info_s < n && (line[info_s] == ' ' || line[info_s] == '\t')) ++info_s;
        if (info_s < n) {
          size_t info_e = n;
          while (info_e > info_s &&
                 (line[info_e - 1] == ' ' || line[info_e - 1] == '\t' || line[info_e - 1] == '\r')) {
            --info_e;
          }
          push(info_s, info_e - info_s, TokenKind::Type, HighlightStyle::Bold);
        }
        state.inFence = true;
        state.fenceChar = fc;
        state.fenceLen = run;
        return;
      }
    }
  }

  if (state.inFence) {
    push(0, n, TokenKind::String);
    return;
  }

  if (indent <= 3 && indent < n &&
      (line[indent] == '-' || line[indent] == '*' || line[indent] == '_')) {
    const char hr = line[indent];
    size_t count = 0;
    bool valid_hr = true;
    for (size_t j = indent; j < n; ++j) {
      if (line[j] == hr) {
        ++count;
      } else if (line[j] != ' ' && line[j] != '\t' && line[j] != '\r') {
        valid_hr = false;
        break;
      }
    }
    if (valid_hr && count >= 3) {
      push(indent, n - indent, TokenKind::Operator);
      return;
    }
  }

  if (indent <= 3 && indent < n && line[indent] == '#') {
    size_t level = 0;
    while (indent + level < n && line[indent + level] == '#' && level < 7) ++level;
    if (level >= 1 && level <= 6 &&
        (indent + level == n || line[indent + level] == ' ' || line[indent + level] == '\t')) {
      push(indent, level, TokenKind::Comment);
      if (indent + level < n) {
        const TokenKind heading_kind = (level <= 2) ? TokenKind::Keyword : TokenKind::Function;
        push(indent + level, n - (indent + level), heading_kind, HighlightStyle::Bold);
      }
      return;
    }
  }

  if (indent <= 3 && indent < n && line[indent] == '>') {
    size_t q_end = indent;
    while (q_end < n && (line[q_end] == '>' || line[q_end] == ' ')) {
      if (line[q_end] == '>') push(q_end, 1, TokenKind::Operator, HighlightStyle::Bold);
      ++q_end;
      if (q_end < n && line[q_end - 1] == ' ' && line[q_end] != '>') break;
    }
    if (q_end < n) push(q_end, n - q_end, TokenKind::Comment, HighlightStyle::Italic);
    return;
  }

  pos = indent;
  bool matched_list = false;
  if (pos + 1 < n && (line[pos] == '-' || line[pos] == '*' || line[pos] == '+') &&
      (line[pos + 1] == ' ' || line[pos + 1] == '\t')) {
    push(pos, 1, TokenKind::Operator, HighlightStyle::Bold);
    pos += 2;
    matched_list = true;
  } else if (pos < n && std::isdigit(static_cast<unsigned char>(line[pos])) != 0) {
    size_t d = pos;
    while (d < n && std::isdigit(static_cast<unsigned char>(line[d])) != 0) ++d;
    if (d + 1 < n && (line[d] == '.' || line[d] == ')') &&
        (line[d + 1] == ' ' || line[d + 1] == '\t')) {
      push(pos, d - pos + 1, TokenKind::Operator, HighlightStyle::Bold);
      pos = d + 2;
      matched_list = true;
    }
  }

  if (matched_list) {
    while (pos < n && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
    if (pos + 2 < n && line[pos] == '[' && line[pos + 2] == ']' &&
        (line[pos + 1] == ' ' || line[pos + 1] == 'x' || line[pos + 1] == 'X') &&
        (pos + 3 == n || line[pos + 3] == ' ' || line[pos + 3] == '\t')) {
      const bool checked = (line[pos + 1] == 'x' || line[pos + 1] == 'X');
      push(pos, 3, checked ? TokenKind::String : TokenKind::Keyword, HighlightStyle::Bold);
      pos += 3;
    }
  }

  lex_markdown_inline(line, pos, state, out);
}

void lex_toml_line(std::string_view line, std::vector<HighlightSpan>& out) {
  out.clear();
  const size_t n = line.size();
  size_t i = 0;
  while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
  if (i >= n) return;
  if (line[i] == '#') {
    out.push_back(HighlightSpan{i, n - i, TokenKind::Comment, HighlightStyle::None});
    return;
  }
  if (line[i] == '[') {
    const size_t endBracket = line.find(']', i + 1);
    const size_t hdrEnd = (endBracket != std::string_view::npos)
                              ? ((endBracket + 1 < n && line[endBracket + 1] == ']')
                                     ? endBracket + 2
                                     : endBracket + 1)
                              : n;
    out.push_back(HighlightSpan{i, hdrEnd - i, TokenKind::Type, HighlightStyle::Bold});
    if (hdrEnd < n) lex_toml_value_tokens(line, hdrEnd, out);
    return;
  }
  const size_t eq = line.find('=', i);
  if (eq != std::string_view::npos && eq > i) {
    size_t keyEnd = eq;
    while (keyEnd > i && (line[keyEnd - 1] == ' ' || line[keyEnd - 1] == '\t')) --keyEnd;
    if (keyEnd > i) {
      out.push_back(HighlightSpan{i, keyEnd - i, TokenKind::Function, HighlightStyle::None});
    }
    out.push_back(HighlightSpan{eq, 1, TokenKind::Operator, HighlightStyle::None});
    lex_toml_value_tokens(line, eq + 1, out);
    return;
  }
  lex_toml_value_tokens(line, i, out);
}

void lex_yaml_line(std::string_view line, std::vector<HighlightSpan>& out) {
  out.clear();
  const size_t n = line.size();
  size_t i = 0;
  while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
  if (i >= n) return;
  if (line[i] == '#') {
    out.push_back(HighlightSpan{i, n - i, TokenKind::Comment, HighlightStyle::None});
    return;
  }
  const std::string_view rest = line.substr(i);
  if (rest == "---" || rest == "...") {
    out.push_back(HighlightSpan{i, rest.size(), TokenKind::Preprocessor, HighlightStyle::Bold});
    return;
  }
  if (line[i] == '-' && (i + 1 == n || line[i + 1] == ' ' || line[i + 1] == '\t')) {
    out.push_back(HighlightSpan{i, 1, TokenKind::Operator, HighlightStyle::Bold});
    ++i;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
  }
  size_t colon = std::string_view::npos;
  bool inQ = false;
  char qChar = '\0';
  for (size_t k = i; k < n; ++k) {
    const char ch = line[k];
    if (inQ) {
      if (ch == '\\' && qChar == '"' && k + 1 < n) {
        ++k;
        continue;
      }
      if (ch == qChar) inQ = false;
      continue;
    }
    if (ch == '"' || ch == '\'') {
      inQ = true;
      qChar = ch;
      continue;
    }
    if (ch == '#') break;
    if (ch == ':' && (k + 1 == n || line[k + 1] == ' ' || line[k + 1] == '\t')) {
      colon = k;
      break;
    }
  }
  if (colon != std::string_view::npos && colon > i) {
    out.push_back(HighlightSpan{i, colon - i, TokenKind::Function, HighlightStyle::None});
    out.push_back(HighlightSpan{colon, 1, TokenKind::Operator, HighlightStyle::None});
    size_t vPos = colon + 1;
    while (vPos < n && (line[vPos] == ' ' || line[vPos] == '\t')) ++vPos;
    if (vPos < n) {
      size_t vEnd = n;
      for (size_t k = vPos; k < n; ++k) {
        if (line[k] == '#' && (k == vPos || line[k - 1] == ' ' || line[k - 1] == '\t')) {
          vEnd = k;
          break;
        }
      }
      size_t trimmedEnd = vEnd;
      while (trimmedEnd > vPos &&
             (line[trimmedEnd - 1] == ' ' || line[trimmedEnd - 1] == '\t')) {
        --trimmedEnd;
      }
      const std::string_view val = line.substr(vPos, trimmedEnd - vPos);
      if (!val.empty()) {
        if (val == "true" || val == "false" || val == "null" || val == "~" || val == "yes" ||
            val == "no") {
          out.push_back(HighlightSpan{vPos, val.size(), TokenKind::Keyword, HighlightStyle::None});
        } else if (val.front() == '"' || val.front() == '\'') {
          out.push_back(HighlightSpan{vPos, val.size(), TokenKind::String, HighlightStyle::None});
        } else if (std::isdigit(static_cast<unsigned char>(val.front())) != 0 ||
                   (val.size() > 1 && (val.front() == '-' || val.front() == '+') &&
                    std::isdigit(static_cast<unsigned char>(val[1])) != 0)) {
          out.push_back(HighlightSpan{vPos, val.size(), TokenKind::Number, HighlightStyle::None});
        } else {
          out.push_back(HighlightSpan{vPos, val.size(), TokenKind::String, HighlightStyle::None});
        }
      }
      if (vEnd < n) {
        out.push_back(HighlightSpan{vEnd, n - vEnd, TokenKind::Comment, HighlightStyle::None});
      }
    }
    return;
  }
  lex_toml_value_tokens(line, i, out);
}

void lex_csv_line(std::string_view line, size_t line_idx, std::vector<HighlightSpan>& out) {
  out.clear();
  const size_t n = line.size();
  if (n == 0) return;
  const char delim = (line.find('\t') != std::string_view::npos &&
                      line.find(',') == std::string_view::npos)
                         ? '\t'
                         : ',';
  constexpr std::array<TokenKind, 5> kColPalette = {
      TokenKind::Function, TokenKind::String, TokenKind::Number,
      TokenKind::Type,     TokenKind::Preprocessor,
  };
  size_t i = 0;
  size_t col = 0;
  while (i < n) {
    const size_t start = i;
    bool inQuotes = false;
    while (i < n) {
      if (line[i] == '"') {
        inQuotes = !inQuotes;
      } else if (line[i] == delim && !inQuotes) {
        break;
      }
      ++i;
    }
    if (i > start) {
      const TokenKind tk = (line_idx == 0) ? TokenKind::Type : kColPalette[col % kColPalette.size()];
      const uint8_t flags = (line_idx == 0) ? HighlightStyle::Bold : HighlightStyle::None;
      out.push_back(HighlightSpan{start, i - start, tk, flags});
    }
    if (i < n && line[i] == delim) {
      out.push_back(HighlightSpan{i, 1, TokenKind::Operator, HighlightStyle::None});
      ++i;
      ++col;
    }
  }
}

void lex_line_with_spec(std::string_view line,
                        size_t line_idx,
                        const LexerLanguageSpec& spec,
                        LexerLineState& state,
                        std::vector<HighlightSpan>& out) {
  out.clear();
  if (line.empty()) return;

  if (spec.customLineTokenizer) {
    spec.customLineTokenizer(line, line_idx, state, out);
    return;
  }

  const size_t n = line.size();
  size_t i = 0;
  auto push = [&](size_t s, size_t len, TokenKind k) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k});
  };

  const std::string blockOpen = spec.blockCommentOpen.toStdString();
  const std::string blockClose = spec.blockCommentClose.toStdString();
  const bool hasBlockComments = !blockOpen.empty() && !blockClose.empty();
  const std::string opChars = spec.operatorChars.toStdString();

  auto consume_block = [&](size_t start, size_t body) -> bool {
    const size_t close = line.find(blockClose, body);
    if (close == std::string_view::npos) {
      push(start, n - start, TokenKind::Comment);
      state.inBlockComment = true;
      return true;
    }
    i = close + blockClose.size();
    push(start, i - start, TokenKind::Comment);
    state.inBlockComment = false;
    return false;
  };

  if (state.inBlockComment && hasBlockComments && consume_block(0, 0)) return;

  while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;

  if (spec.cHashPreprocessor && i < n && line[i] == '#') {
    const size_t start = i++;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
    const size_t word_start = i;
    while (i < n && is_ident_char(line[i])) ++i;
    const std::string_view dir = line.substr(word_start, i - word_start);
    const bool isPreproc =
        !spec.asmConditionalHashPreproc ||
        dir == "include" || dir == "define" || dir == "undef" || dir == "if" || dir == "ifdef" ||
        dir == "ifndef" || dir == "elif" || dir == "else" || dir == "endif" || dir == "pragma";
    if (isPreproc) {
      push(start, i - start, TokenKind::Preprocessor);
      while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
      if (i < n && line[i] == '<') {
        const size_t ang = line.find('>', i + 1);
        if (ang != std::string_view::npos) {
          push(i, ang - i + 1, TokenKind::String);
          i = ang + 1;
        }
      }
    } else {
      push(start, n - start, TokenKind::Comment);
      return;
    }
  } else if (spec.asmDotDirective && i < n && line[i] == '.') {
    const size_t start = i++;
    while (i < n && (is_ident_char(line[i]) || line[i] == '.')) ++i;
    push(start, i - start, TokenKind::Preprocessor);
  }

  std::vector<std::string> lineComments;
  lineComments.reserve(static_cast<size_t>(spec.lineCommentPrefixes.size()));
  for (const QString& p : spec.lineCommentPrefixes) {
    if (!p.isEmpty()) lineComments.push_back(p.toStdString());
  }

  while (i < n) {
    const char c = line[i];
    if (c == ' ' || c == '\t' || c == '\r') {
      ++i;
      continue;
    }

    // Check block-comment opener BEFORE single-line comments so `--[[` beats `--` in Lua.
    if (hasBlockComments && line.substr(i).starts_with(blockOpen)) {
      if (consume_block(i, i + blockOpen.size())) return;
      continue;
    }

    // Immediate `#<digit>` in GAS assembly before `#` line-comment prefix.
    if (spec.asmHashImmediate && c == '#' && i + 1 < n &&
        std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0) {
      const size_t s = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == 'x')) {
        ++i;
      }
      push(s, i - s, TokenKind::Number);
      continue;
    }

    // Declarative single-line comment prefixes.
    bool matchedLineComment = false;
    for (const std::string& pref : lineComments) {
      if (line.substr(i).starts_with(pref)) {
        push(i, n - i, TokenKind::Comment);
        matchedLineComment = true;
        break;
      }
    }
    if (matchedLineComment) return;

    // Language-specific declarative prefix sigils.
    if (spec.zigBuiltinAt && c == '@' && i + 1 < n && is_ident_start(line[i + 1])) {
      const size_t s = i++;
      while (i < n && is_ident_char(line[i])) ++i;
      push(s, i - s, TokenKind::Preprocessor);
      continue;
    }
    if (spec.pythonDecoratorAt && c == '@') {
      const size_t s = i++;
      while (i < n && (is_ident_char(line[i]) || line[i] == '.')) ++i;
      push(s, i - s, TokenKind::Preprocessor);
      continue;
    }
    if (spec.odinDirectiveHash && c == '#' && i + 1 < n && is_ident_start(line[i + 1])) {
      const size_t s = i++;
      while (i < n && is_ident_char(line[i])) ++i;
      push(s, i - s, TokenKind::Preprocessor);
      continue;
    }
    if (spec.rustAttributeHash && c == '#' && i + 1 < n &&
        (line[i + 1] == '[' || line[i + 1] == '!')) {
      const size_t s = i++;
      while (i < n && line[i] != ']') ++i;
      if (i < n) ++i;
      push(s, i - s, TokenKind::Preprocessor);
      continue;
    }
    if (spec.shellDollarVar && c == '$') {
      const size_t s = i++;
      if (i < n && line[i] == '{') {
        while (i < n && line[i] != '}') ++i;
        if (i < n) ++i;
      } else {
        while (i < n && is_ident_char(line[i])) ++i;
      }
      push(s, i - s, TokenKind::Register);
      continue;
    }

    // Strings (double, single, and optional backtick raw strings).
    if ((spec.doubleQuotedStrings && c == '"') || (spec.singleQuotedStrings && c == '\'') ||
        (spec.backtickRawStrings && c == '`')) {
      const char q = c;
      const size_t s = i++;
      while (i < n) {
        if (q != '`' && line[i] == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        if (line[i++] == q) break;
      }
      TokenKind tk = TokenKind::String;
      if (spec.jsonKeyStrings) {
        size_t lk = i;
        while (lk < n && (line[lk] == ' ' || line[lk] == '\t')) ++lk;
        if (lk < n && line[lk] == ':') tk = TokenKind::Function;
      }
      push(s, i - s, tk);
      continue;
    }

    if (spec.asmPercentRegister && c == '%' && i + 1 < n && is_ident_char(line[i + 1])) {
      const size_t s = i++;
      while (i < n && is_ident_char(line[i])) ++i;
      push(s, i - s, TokenKind::Register);
      continue;
    }

    if (std::isdigit(static_cast<unsigned char>(c)) != 0 ||
        (spec.asmDollarImmediate && c == '$' && i + 1 < n &&
         std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0)) {
      const size_t s = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == '.' ||
                       line[i] == '\'' || line[i] == '_')) {
        ++i;
      }
      push(s, i - s, TokenKind::Number);
      continue;
    }

    if (is_ident_start(c)) {
      const size_t s = i++;
      while (i < n && is_ident_char(line[i])) ++i;
      const std::string_view raw = line.substr(s, i - s);
      std::string lowered;
      std::string_view key = raw;
      if (spec.caseInsensitiveWords) {
        lowered = to_ascii_lower(raw);
        key = lowered;
      }
      size_t lk = i;
      while (lk < n && (line[lk] == ' ' || line[lk] == '\t')) ++lk;
      const bool call = spec.highlightCallIdentifiers && (lk < n && line[lk] == '(');

      if (in_sorted_vec(spec.keywords, key)) {
        push(s, raw.size(), TokenKind::Keyword);
      } else if (in_sorted_vec(spec.directives, key)) {
        push(s, raw.size(), TokenKind::Preprocessor);
      } else if (in_sorted_vec(spec.types, key) ||
                 (spec.suffixUnderscoreTType && raw.size() > 2 && raw.ends_with("_t"))) {
        push(s, raw.size(), TokenKind::Type);
      } else if (in_sorted_vec(spec.registers, key) ||
                 (spec.customRegisterPredicate && spec.customRegisterPredicate(raw))) {
        push(s, raw.size(), TokenKind::Register);
      } else if (in_sorted_vec(spec.functions, key) || call) {
        push(s, raw.size(), TokenKind::Function);
      }
      continue;
    }

    if (spec.cudaLaunchChevrons) {
      if (c == '<' && i + 2 < n && line[i + 1] == '<' && line[i + 2] == '<') {
        push(i, 3, TokenKind::Preprocessor);
        ++state.cudaLaunchDepth;
        i += 3;
        continue;
      }
      if (c == '>' && i + 2 < n && line[i + 1] == '>' && line[i + 2] == '>' &&
          state.cudaLaunchDepth > 0) {
        push(i, 3, TokenKind::Preprocessor);
        --state.cudaLaunchDepth;
        i += 3;
        continue;
      }
    }

    if (!opChars.empty() && opChars.find(c) != std::string::npos) {
      push(i, 1, TokenKind::Operator);
    }
    ++i;
  }
}

void lex_snapshot_range(const core::editor::PieceTable::Snapshot& snapshot,
                        EditorLanguage language,
                        size_t first_ln,
                        size_t span_cnt,
                        std::vector<std::vector<HighlightSpan>>& line_spans) {
  if (language == EditorLanguage::PlainText || span_cnt == 0) return;
  const auto spec = LexerLanguageRegistry::instance().findByEditorLanguage(language);
  if (!spec) return;
  LexerLineState state;
  if (language == EditorLanguage::Org && first_ln > 0) {
    prepare_org_lexer_state(snapshot, first_ln, state);
  }
  for (size_t i = 0; i < span_cnt; ++i) {
    const size_t ln = first_ln + i;
    lex_line_with_spec(snapshot.line_text(ln), ln, *spec, state, line_spans[i]);
  }
}

void lex_snippet_for_spec(std::string_view snippet_utf8,
                          const LexerLanguageSpec& spec,
                          std::vector<std::vector<HighlightSpan>>& line_spans) {
  line_spans.clear();
  if (snippet_utf8.empty()) return;
  LexerLineState state;
  size_t pos = 0;
  size_t line_idx = 0;
  while (pos <= snippet_utf8.size()) {
    const size_t nl = snippet_utf8.find('\n', pos);
    std::string_view line = (nl == std::string_view::npos) ? snippet_utf8.substr(pos)
                                                           : snippet_utf8.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    std::vector<HighlightSpan> spans;
    lex_line_with_spec(line, line_idx, spec, state, spans);
    line_spans.push_back(std::move(spans));
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
    ++line_idx;
  }
}

void lex_snippet_for_alias(std::string_view snippet_utf8,
                           std::string_view lang_or_alias,
                           std::vector<std::vector<HighlightSpan>>& line_spans) {
  line_spans.clear();
  if (snippet_utf8.empty() || lang_or_alias.empty()) return;
  const QString qAlias =
      QString::fromUtf8(lang_or_alias.data(), static_cast<qsizetype>(lang_or_alias.size()));
  const auto spec = LexerLanguageRegistry::instance().findByAlias(qAlias);
  if (!spec) return;
  lex_snippet_for_spec(snippet_utf8, *spec, line_spans);
}

void lex_snippet_for_language(std::string_view snippet_utf8,
                              EditorLanguage language,
                              std::vector<std::vector<HighlightSpan>>& line_spans) {
  line_spans.clear();
  if (snippet_utf8.empty() || language == EditorLanguage::PlainText) return;
  const auto spec = LexerLanguageRegistry::instance().findByEditorLanguage(language);
  if (!spec) return;
  lex_snippet_for_spec(snippet_utf8, *spec, line_spans);
}

}  // namespace detail

}  // namespace gridlock::services::editor
