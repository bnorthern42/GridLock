/**
 * @file TreeSitterService.cpp
 * @brief Asynchronous background syntax highlighting service with cluster-safe lexical fallback.
 */

#include "TreeSitterService.hpp"

#include <QFont>
#include <QList>
#include <QMetaObject>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextLayout>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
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

template <size_t N>
[[nodiscard]] bool in_sorted(const std::array<std::string_view, N>& a, std::string_view w) noexcept {
  return std::binary_search(a.begin(), a.end(), w);
}

constexpr std::array<std::string_view, 51> kCppKeywords = {
    "alignas", "alignof", "auto", "break", "case", "catch", "class", "co_await", "co_return",
    "co_yield", "concept", "const", "consteval", "constexpr", "continue", "default", "delete",
    "do", "else", "enum", "explicit", "false", "for", "friend", "if", "inline", "namespace",
    "new", "noexcept", "nullptr", "override", "private", "protected", "public", "requires",
    "return", "sizeof", "static", "static_assert", "struct", "switch", "template", "this",
    "throw", "true", "try", "typedef", "typename", "using", "virtual", "while",
};
constexpr std::array<std::string_view, 18> kCTypes = {
    "MPI_Comm", "MPI_Datatype", "MPI_Request", "MPI_Status", "bool", "char", "double", "float",
    "int", "int32_t", "int64_t", "long", "ptrdiff_t", "short", "signed", "size_t", "unsigned", "void",
};
constexpr std::array<std::string_view, 22> kLuaKeywords = {
    "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if",
    "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while",
};
constexpr std::array<std::string_view, 19> kFortranKeywords = {
    "allocatable", "call", "contains", "do", "else", "elseif", "end", "function", "if",
    "implicit", "intent", "module", "none", "only", "program", "return", "subroutine", "then", "use",
};
constexpr std::array<std::string_view, 6> kFortranTypes = {
    "character", "complex", "double", "integer", "logical", "real",
};
constexpr std::array<std::string_view, 48> kAsmMnemonics = {
    "add",  "addq", "adr",  "adrp", "and",  "asr",  "b",    "bl",   "call", "cbnz", "cbz",  "cmp",
    "eor",  "imul", "int",  "je",   "jg",   "jge",  "jl",   "jle",  "jmp",  "jne",  "jnz",  "jz",
    "ldp",  "ldr",  "lea",  "leave","lsl",  "lsr",  "mov",  "movl", "movq", "mul",  "nop",  "or",
    "orr",  "pop",  "push", "ret",  "sar",  "shl",  "shr",  "stp",  "str",  "sub",  "svc",  "syscall",
};

[[nodiscard]] bool is_asm_register(std::string_view w) noexcept {
  if (!w.empty() && w[0] == '%') w.remove_prefix(1);
  if (w.size() < 2 || w.size() > 5) return false;
  const std::string low = to_ascii_lower(w);
  constexpr std::array<std::string_view, 22> kRegs = {
      "eax", "ebp", "ebx", "ecx", "edi", "edx", "eip", "esi", "esp", "fp",  "lr",
      "pc",  "rax", "rbp", "rbx", "rcx", "rdi", "rdx", "rip", "rsi", "rsp", "sp",
  };
  if (in_sorted(kRegs, low)) return true;
  if ((low[0] == 'r' || low[0] == 'x' || low[0] == 'w' || low[0] == 'v' || low[0] == 'q' ||
       low[0] == 'd' || low[0] == 's') &&
      std::isdigit(static_cast<unsigned char>(low[1])) != 0) {
    return true;
  }
  return low.starts_with("xmm") || low.starts_with("ymm") || low.starts_with("zmm");
}

struct MarkdownLexState {
  bool in_fence = false;
  char fence_char = '`';
  size_t fence_len = 0;
  bool in_html_comment = false;
};

[[nodiscard]] bool is_md_word_char(char c) noexcept {
  const auto uc = static_cast<unsigned char>(c);
  return std::isalnum(uc) != 0 || c == '_';
}

void lex_markdown_inline(std::string_view line,
                         size_t start_pos,
                         MarkdownLexState& state,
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
        state.in_html_comment = true;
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
      if (close != std::string_view::npos && line.substr(i + 1, close - i - 1).find(' ') == std::string_view::npos) {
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
    if ((c == '*' || c == '_') && i + 1 < n && line[i + 1] == c && i + 2 < n && line[i + 2] != ' ' &&
        line[i + 2] != c) {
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

    // Italic: *text* or _text_ (strict word-boundary guard for _ so my_var_name never matches)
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

void lex_markdown_line(std::string_view line,
                       MarkdownLexState& state,
                       std::vector<HighlightSpan>& out) {
  out.clear();
  if (line.empty()) return;

  const size_t n = line.size();
  auto push = [&](size_t s, size_t len, TokenKind k, uint8_t flags = HighlightStyle::None) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k, flags});
  };

  size_t pos = 0;

  // 1. Continuation of multi-line HTML comment
  if (state.in_html_comment) {
    const size_t close = line.find("-->");
    if (close == std::string_view::npos) {
      push(0, n, TokenKind::Comment, HighlightStyle::Italic);
      return;
    }
    push(0, close + 3, TokenKind::Comment, HighlightStyle::Italic);
    state.in_html_comment = false;
    pos = close + 3;
    if (pos >= n) return;
    lex_markdown_inline(line, pos, state, out);
    return;
  }

  // Count leading spaces
  size_t indent = 0;
  while (indent < n && line[indent] == ' ') ++indent;

  // 2. Fenced code block open/close/body (``` or ~~~)
  if (indent <= 3 && indent < n && (line[indent] == '`' || line[indent] == '~')) {
    const char fc = line[indent];
    size_t run = 0;
    while (indent + run < n && line[indent + run] == fc) ++run;
    if (run >= 3) {
      const std::string_view rest = line.substr(indent + run);
      if (state.in_fence) {
        const bool only_ws = std::all_of(rest.begin(), rest.end(), [](char ch) {
          return ch == ' ' || ch == '\t' || ch == '\r';
        });
        if (fc == state.fence_char && run >= state.fence_len && only_ws) {
          push(indent, run, TokenKind::Preprocessor);
          state.in_fence = false;
          state.fence_len = 0;
          return;
        }
      } else if (fc == '~' || rest.find('`') == std::string_view::npos) {
        push(indent, run, TokenKind::Preprocessor);
        size_t info_s = indent + run;
        while (info_s < n && (line[info_s] == ' ' || line[info_s] == '\t')) ++info_s;
        if (info_s < n) {
          size_t info_e = n;
          while (info_e > info_s && (line[info_e - 1] == ' ' || line[info_e - 1] == '\t' || line[info_e - 1] == '\r')) {
            --info_e;
          }
          push(info_s, info_e - info_s, TokenKind::Type, HighlightStyle::Bold);
        }
        state.in_fence = true;
        state.fence_char = fc;
        state.fence_len = run;
        return;
      }
    }
  }

  if (state.in_fence) {
    push(0, n, TokenKind::String);
    return;
  }

  // 3. Horizontal rule: ---, ***, ___ (3+ matching markers, only spaces/tabs between)
  if (indent <= 3 && indent < n && (line[indent] == '-' || line[indent] == '*' || line[indent] == '_')) {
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

  // 4. ATX Headings: # through ###### followed by space/tab or EOL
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

  // 5. Blockquotes: > ...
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

  // 6. Unordered lists (- , * , + ), Ordered lists (1. , 1) ), and Task checkboxes (- [ ] / - [x])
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
    if (d + 1 < n && (line[d] == '.' || line[d] == ')') && (line[d + 1] == ' ' || line[d + 1] == '\t')) {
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

  // 7. Inline Markdown formatting
  lex_markdown_inline(line, pos, state, out);
}

void lex_line(std::string_view line,
              EditorLanguage lang,
              bool& in_block_comment,
              std::vector<HighlightSpan>& out) {
  out.clear();
  if (lang == EditorLanguage::PlainText || line.empty()) return;

  const size_t n = line.size();
  size_t i = 0;
  auto push = [&](size_t s, size_t len, TokenKind k) {
    if (len > 0) out.push_back(HighlightSpan{s, len, k});
  };
  auto consume_block = [&](size_t start, size_t body, std::string_view closer) -> bool {
    const size_t close = line.find(closer, body);
    if (close == std::string_view::npos) {
      push(start, n - start, TokenKind::Comment);
      in_block_comment = true;
      return true;
    }
    i = close + closer.size();
    push(start, i - start, TokenKind::Comment);
    in_block_comment = false;
    return false;
  };

  if (in_block_comment && consume_block(0, 0, lang == EditorLanguage::Lua ? "]]" : "*/")) return;

  while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
  if ((lang == EditorLanguage::C || lang == EditorLanguage::Cpp || lang == EditorLanguage::Assembly) &&
      i < n && line[i] == '#') {
    const size_t start = i++;
    while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
    const size_t word_start = i;
    while (i < n && is_ident_char(line[i])) ++i;
    const std::string_view dir = line.substr(word_start, i - word_start);
    const bool isAsmPreproc =
        (lang != EditorLanguage::Assembly) ||
        dir == "include" || dir == "define" || dir == "undef" || dir == "if" || dir == "ifdef" ||
        dir == "ifndef" || dir == "elif" || dir == "else" || dir == "endif" || dir == "pragma";
    if (isAsmPreproc) {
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
  } else if (lang == EditorLanguage::Assembly && i < n && line[i] == '.') {
    const size_t start = i++;
    while (i < n && (is_ident_char(line[i]) || line[i] == '.')) ++i;
    push(start, i - start, TokenKind::Preprocessor);
  }

  const bool c_like_comments =
      (lang == EditorLanguage::C || lang == EditorLanguage::Cpp || lang == EditorLanguage::Assembly);
  while (i < n) {
    const char c = line[i];
    if (c == ' ' || c == '\t' || c == '\r') {
      ++i;
      continue;
    }
    if (c_like_comments && i + 1 < n && c == '/' && line[i + 1] == '/') {
      push(i, n - i, TokenKind::Comment);
      return;
    }
    if (c_like_comments && i + 1 < n && c == '/' && line[i + 1] == '*') {
      if (consume_block(i, i + 2, "*/")) return;
      continue;
    }
    if (lang == EditorLanguage::Fortran && c == '!') {
      push(i, n - i, TokenKind::Comment);
      return;
    }
    if (lang == EditorLanguage::Assembly && (c == ';' || c == '#')) {
      if (c == '#' && i + 1 < n && std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0) {
        const size_t s = i++;
        while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == 'x'))
          ++i;
        push(s, i - s, TokenKind::Number);
        continue;
      }
      push(i, n - i, TokenKind::Comment);
      return;
    }
    if (lang == EditorLanguage::Lua && i + 1 < n && c == '-' && line[i + 1] == '-') {
      if (i + 3 < n && line[i + 2] == '[' && line[i + 3] == '[') {
        if (consume_block(i, i + 4, "]]")) return;
        continue;
      }
      push(i, n - i, TokenKind::Comment);
      return;
    }
    if (c == '"' || c == '\'') {
      const char q = c;
      const size_t s = i++;
      while (i < n) {
        if (line[i] == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        if (line[i++] == q) break;
      }
      push(s, i - s, TokenKind::String);
      continue;
    }
    if (lang == EditorLanguage::Assembly && c == '%' && i + 1 < n && is_ident_char(line[i + 1])) {
      const size_t s = i++;
      while (i < n && is_ident_char(line[i])) ++i;
      push(s, i - s, TokenKind::Register);
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(c)) != 0 ||
        (lang == EditorLanguage::Assembly && c == '$' && i + 1 < n &&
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
      const std::string_view w = line.substr(s, i - s);
      size_t lk = i;
      while (lk < n && (line[lk] == ' ' || line[lk] == '\t')) ++lk;
      const bool call = (lk < n && line[lk] == '(');
      if (lang == EditorLanguage::C || lang == EditorLanguage::Cpp) {
        if (in_sorted(kCppKeywords, w)) push(s, w.size(), TokenKind::Keyword);
        else if (in_sorted(kCTypes, w) || (w.size() > 2 && w.ends_with("_t")))
          push(s, w.size(), TokenKind::Type);
        else if (call) push(s, w.size(), TokenKind::Function);
      } else if (lang == EditorLanguage::Lua) {
        if (in_sorted(kLuaKeywords, w)) push(s, w.size(), TokenKind::Keyword);
        else if (call) push(s, w.size(), TokenKind::Function);
      } else if (lang == EditorLanguage::Fortran) {
        const std::string low = to_ascii_lower(w);
        if (in_sorted(kFortranKeywords, low)) push(s, w.size(), TokenKind::Keyword);
        else if (in_sorted(kFortranTypes, low)) push(s, w.size(), TokenKind::Type);
        else if (call) push(s, w.size(), TokenKind::Function);
      } else if (lang == EditorLanguage::Assembly) {
        const std::string low = to_ascii_lower(w);
        if (in_sorted(kAsmMnemonics, low)) push(s, w.size(), TokenKind::Keyword);
        else if (is_asm_register(w)) push(s, w.size(), TokenKind::Register);
      }
      continue;
    }
    if (std::string_view("+-*/=<>!&|^~:?").find(c) != std::string_view::npos)
      push(i, 1, TokenKind::Operator);
    ++i;
  }
}

[[nodiscard]] int utf8_to_u16(std::string_view utf8, size_t target_byte) noexcept {
  const size_t clamped = (std::min)(target_byte, utf8.size());
  size_t pos = 0;
  int u16 = 0;
  while (pos < utf8.size() && pos < clamped) {
    size_t next = 0;
    const uint32_t cp = core::editor::utf8::decode_next(utf8, pos, &next);
    if (next > clamped) break;
    u16 += (cp >= 0x10000u) ? 2 : 1;
    pos = next;
  }
  return u16;
}

}  // namespace

TreeSitterService::TreeSitterService(QObject* parent)
    : QObject(parent), m_worker([this](std::stop_token st) { worker_loop(st); }) {}

TreeSitterService::~TreeSitterService() {
  detach();
  m_worker.request_stop();
  m_cv.notify_all();
}

EditorLanguage TreeSitterService::detect_from_filename(std::string_view path) noexcept {
  const size_t slash = path.find_last_of("/\\");
  const std::string_view base = (slash == std::string_view::npos) ? path : path.substr(slash + 1);
  const size_t dot = base.rfind('.');
  if (dot == std::string_view::npos) return EditorLanguage::PlainText;
  const std::string_view ext = base.substr(dot);
  auto ieq = [&](std::string_view lit) noexcept {
    if (ext.size() != lit.size()) return false;
    for (size_t i = 0; i < ext.size(); ++i) {
      char c = ext[i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      if (c != lit[i]) return false;
    }
    return true;
  };
  if (ieq(".c")) return EditorLanguage::C;
  if (ieq(".cpp") || ieq(".cxx") || ieq(".cc") || ieq(".c++") || ieq(".hpp") ||
      ieq(".hxx") || ieq(".hh") || ieq(".h") || ieq(".cu") || ieq(".cuh"))
    return EditorLanguage::Cpp;
  if (ieq(".f") || ieq(".for") || ieq(".f77") || ieq(".f90") || ieq(".f95") ||
      ieq(".f03") || ieq(".f08"))
    return EditorLanguage::Fortran;
  if (ieq(".lua")) return EditorLanguage::Lua;
  if (ieq(".s") || ieq(".asm") || ieq(".inc")) return EditorLanguage::Assembly;
  if (ieq(".md") || ieq(".markdown") || ieq(".mdx") || ieq(".mkd")) return EditorLanguage::Markdown;
  return EditorLanguage::PlainText;
}

std::string_view TreeSitterService::language_display_name(EditorLanguage lang) noexcept {
  switch (lang) {
    case EditorLanguage::C: return "C";
    case EditorLanguage::Cpp: return "C++";
    case EditorLanguage::Fortran: return "Fortran";
    case EditorLanguage::Lua: return "Lua";
    case EditorLanguage::Assembly: return "Assembly";
    case EditorLanguage::Markdown: return "Markdown";
    case EditorLanguage::PlainText:
    default: return "Plain Text";
  }
}

void TreeSitterService::attach(core::editor::BufferEngine* buffer,
                               ui::editor::EditorViewport* viewport) {
  detach();
  m_buffer = buffer;
  m_viewport = viewport;
  m_appliedLineSpans.clear();
  m_sparseLineSpans.clear();
  if (m_viewport != nullptr && m_viewport->verticalScrollBar() != nullptr) {
    m_scrollConn = connect(m_viewport->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
      if (m_buffer != nullptr && m_largeFileMode.load(std::memory_order_acquire)) {
        enqueue_snapshot();
      }
    });
  }
  if (m_buffer != nullptr) {
    m_listenerId = m_buffer->add_change_listener(
        [this](const core::editor::BufferChangeEvent&) { enqueue_snapshot(); });
    enqueue_snapshot();
  }
}

void TreeSitterService::detach() {
  if (m_scrollConn) {
    QObject::disconnect(m_scrollConn);
    m_scrollConn = {};
  }
  if (m_buffer != nullptr && m_listenerId != 0) {
    (void)m_buffer->remove_change_listener(m_listenerId);
    m_listenerId = 0;
  }
  { std::scoped_lock lock(m_mutex); m_pendingJob.reset(); }
  m_buffer = nullptr;
  m_viewport = nullptr;
  m_appliedLineSpans.clear();
  m_sparseLineSpans.clear();
  m_largeFileMode.store(false, std::memory_order_release);
  m_lastAppliedRevision.store(UINT64_MAX, std::memory_order_release);
}

void TreeSitterService::set_large_file_threshold(size_t bytes) {
  if (m_largeFileThreshold == bytes) return;
  m_largeFileThreshold = bytes;
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::set_language(EditorLanguage language) {
  if (m_language == language) return;
  m_language = language;
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::set_syntax_palette(const SyntaxPalette& palette) {
  m_palette = palette;
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::rehighlight() {
  if (m_buffer != nullptr) enqueue_snapshot();
}

void TreeSitterService::set_worker_paused(bool paused) {
  {
    std::scoped_lock lock(m_mutex);
    m_workerPaused = paused;
  }
  if (!paused) m_cv.notify_one();
}

std::vector<HighlightSpan> TreeSitterService::spans_for_line(size_t line) const {
  if (m_largeFileMode.load(std::memory_order_acquire)) {
    const auto it = m_sparseLineSpans.find(line);
    return (it != m_sparseLineSpans.end()) ? it->second : std::vector<HighlightSpan>{};
  }
  return (line < m_appliedLineSpans.size()) ? m_appliedLineSpans[line] : std::vector<HighlightSpan>{};
}

void TreeSitterService::enqueue_snapshot() {
  if (m_buffer == nullptr) return;
  const uint64_t rev = m_buffer->revision();
  core::editor::PieceTable::Snapshot snap = m_buffer->snapshot();
  const size_t line_cnt = snap.line_count();
  const bool large = (snap.byte_length() >= m_largeFileThreshold);
  m_largeFileMode.store(large, std::memory_order_release);

  size_t winFirst = 0;
  size_t winLast = (line_cnt > 0) ? (line_cnt - 1) : 0;
  if (large && line_cnt > 0) {
    size_t visFirst = 0;
    size_t visLast = (std::min)(line_cnt - 1, size_t{200});
    if (m_viewport != nullptr) {
      visFirst = m_viewport->first_visible_line();
      visLast = (std::max)(visFirst + 120, m_viewport->last_visible_line());
    }
    winFirst = (visFirst > 64) ? (visFirst - 64) : 0;
    winLast = (std::min)(line_cnt - 1, visLast + 64);
  }

  const uint64_t req_seq = m_latestRequestSeq.fetch_add(1, std::memory_order_acq_rel) + 1;
  m_latestRequestedRevision.store(rev, std::memory_order_release);
  {
    std::scoped_lock lock(m_mutex);
    if (!m_pendingJob.has_value()) m_pendingJob.emplace();
    m_pendingJob->revision = rev;
    m_pendingJob->request_seq = req_seq;
    m_pendingJob->language = m_language;
    m_pendingJob->snapshot = std::move(snap);
    m_pendingJob->windowed = large;
    m_pendingJob->first_line = winFirst;
    m_pendingJob->last_line = winLast;
  }
  m_cv.notify_one();
}

void TreeSitterService::worker_loop(std::stop_token stop_token) {
  while (!stop_token.stop_requested()) {
    std::optional<ParseJob> job = std::nullopt;
    {
      std::unique_lock lock(m_mutex);
      m_cv.wait(lock, stop_token, [this]() { return !m_workerPaused && m_pendingJob.has_value(); });
      if (stop_token.stop_requested()) break;
      job = std::move(m_pendingJob);
      m_pendingJob.reset();
    }
    if (!job.has_value()) continue;

    const size_t line_cnt = job->snapshot.line_count();
    const size_t first_ln = (line_cnt > 0) ? (std::min)(job->first_line, line_cnt - 1) : 0;
    const size_t last_ln = (line_cnt > 0) ? (std::min)(job->last_line, line_cnt - 1) : 0;
    const size_t span_cnt = (line_cnt > 0 && last_ln >= first_ln) ? (last_ln - first_ln + 1) : 0;
    HighlightBatch batch = {job->revision, job->request_seq, job->language, first_ln, last_ln, {}};
    batch.line_spans.resize(span_cnt);
    bool in_block = false;
    MarkdownLexState md_state;
    for (size_t i = 0; i < span_cnt; ++i) {
      if (job->language == EditorLanguage::Markdown) {
        lex_markdown_line(job->snapshot.line_text(first_ln + i), md_state, batch.line_spans[i]);
      } else {
        lex_line(job->snapshot.line_text(first_ln + i), job->language, in_block, batch.line_spans[i]);
      }
    }

    m_completedParseCount.fetch_add(1, std::memory_order_relaxed);
    if (job->request_seq < m_latestRequestSeq.load(std::memory_order_acquire) ||
        job->revision < m_latestRequestedRevision.load(std::memory_order_acquire)) {
      continue;
    }

    QPointer<TreeSitterService> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, b = std::move(batch)]() mutable {
          if (self != nullptr) self->apply_batch_on_ui_thread(std::move(b));
        },
        Qt::QueuedConnection);
  }
}

void TreeSitterService::apply_batch_on_ui_thread(HighlightBatch batch) {
  if (m_buffer == nullptr || batch.revision != m_buffer->revision() ||
      batch.language != m_language ||
      batch.request_seq < m_latestRequestSeq.load(std::memory_order_acquire)) {
    return;
  }
  const std::array<QColor, 9> colors = {
      m_palette.keyword,    m_palette.type,         m_palette.function,
      m_palette.string_lit, m_palette.number,       m_palette.comment,
      m_palette.preprocessor, m_palette.reg,        m_palette.op,
  };
  const bool large = m_largeFileMode.load(std::memory_order_acquire);
  const size_t docLineCount = m_buffer->line_count();
  if (large) {
    m_appliedLineSpans.clear();
    if (batch.revision != m_lastAppliedRevision.load(std::memory_order_acquire) ||
        m_sparseLineSpans.size() > 4096) {
      m_sparseLineSpans.clear();
    }
  } else {
    m_sparseLineSpans.clear();
    const size_t targetLines = (std::max)(docLineCount, batch.first_line + batch.line_spans.size());
    if (m_appliedLineSpans.size() != targetLines) {
      m_appliedLineSpans.resize(targetLines);
    }
  }
  for (size_t i = 0; i < batch.line_spans.size(); ++i) {
    const size_t ln = batch.first_line + i;
    if (large) {
      m_sparseLineSpans[ln] = batch.line_spans[i];
    } else {
      m_appliedLineSpans[ln] = batch.line_spans[i];
    }
    if (m_viewport != nullptr && ln < m_buffer->line_count()) {
      const std::string line_utf8 = m_buffer->line_text(ln);
      QList<QTextLayout::FormatRange> formats;
      formats.reserve(static_cast<qsizetype>(batch.line_spans[i].size()));
      for (const auto& sp : batch.line_spans[i]) {
        const int u16_s = utf8_to_u16(line_utf8, sp.byte_start);
        const int u16_e = utf8_to_u16(line_utf8, sp.byte_start + sp.byte_len);
        if (u16_e > u16_s) {
          QTextCharFormat fmt;
          fmt.setForeground(colors[static_cast<size_t>(sp.kind)]);
          if (sp.style_flags & HighlightStyle::Bold) {
            fmt.setFontWeight(QFont::Bold);
          } else if (sp.kind == TokenKind::Keyword) {
            fmt.setFontWeight(QFont::DemiBold);
          }
          if (sp.style_flags & HighlightStyle::Italic) fmt.setFontItalic(true);
          if (sp.style_flags & HighlightStyle::Underline) fmt.setFontUnderline(true);
          if (sp.style_flags & HighlightStyle::StrikeOut) fmt.setFontStrikeOut(true);
          formats.push_back(QTextLayout::FormatRange{u16_s, u16_e - u16_s, fmt});
        }
      }
      m_viewport->layout_cache().set_line_formats(ln, std::move(formats));
    }
  }
  if (m_viewport != nullptr) m_viewport->viewport()->update();
  m_lastAppliedRevision.store(batch.revision, std::memory_order_release);
  emit highlightBatchApplied(batch.revision, batch.first_line, batch.last_line);
}

}  // namespace gridlock::services::editor
