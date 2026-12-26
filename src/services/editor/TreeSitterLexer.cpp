/**
 * @file TreeSitterLexer.cpp
 * @brief Cluster-safe lexical syntax highlighters for C/C++, Fortran, Lua, Assembly, and Markdown.
 */

#include "TreeSitterService.hpp"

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
constexpr std::array<std::string_view, 29> kOdinKeywords = {
    "auto_cast", "bit_set", "break", "case", "cast", "context", "continue", "defer", "distinct",
    "do", "else", "enum", "fallthrough", "for", "foreign", "if", "import", "in", "map", "package",
    "proc", "return", "struct", "switch", "transmute", "union", "using", "when", "where",
};
constexpr std::array<std::string_view, 25> kOdinTypes = {
    "any", "b16", "b32", "b64", "b8", "bool", "byte", "cstring", "f16", "f32", "f64", "i16",
    "i32", "i64", "i8", "int", "rawptr", "rune", "string", "u16", "u32", "u64", "u8", "uint", "uintptr",
};
constexpr std::array<std::string_view, 37> kZigKeywords = {
    "align", "and", "asm", "async", "await", "break", "catch", "comptime", "const", "continue",
    "defer", "else", "enum", "errdefer", "error", "export", "extern", "false", "fn", "for", "if",
    "inline", "null", "or", "orelse", "packed", "pub", "return", "struct", "switch", "test",
    "true", "try", "undefined", "union", "var", "while",
};
constexpr std::array<std::string_view, 23> kZigTypes = {
    "anyerror", "anyframe", "anyopaque", "anytype", "bool", "comptime_float", "comptime_int",
    "f16", "f32", "f64", "i16", "i32", "i64", "i8", "isize", "noreturn", "type", "u16", "u32",
    "u64", "u8", "usize", "void",
};
constexpr std::array<std::string_view, 37> kRustKeywords = {
    "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum",
    "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move",
    "mut", "pub", "ref", "return", "self", "static", "struct", "super", "trait", "true", "type",
    "unsafe", "use", "where", "while",
};
constexpr std::array<std::string_view, 22> kRustTypes = {
    "Option", "Result", "Self", "String", "Vec", "bool", "char", "f32", "f64", "i128", "i16",
    "i32", "i64", "i8", "isize", "str", "u128", "u16", "u32", "u64", "u8", "usize",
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
      (lang == EditorLanguage::C || lang == EditorLanguage::Cpp || lang == EditorLanguage::Assembly ||
       lang == EditorLanguage::Odin || lang == EditorLanguage::Zig || lang == EditorLanguage::Rust);
  const bool block_comments = (c_like_comments && lang != EditorLanguage::Zig);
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
    if (block_comments && i + 1 < n && c == '/' && line[i + 1] == '*') {
      if (consume_block(i, i + 2, "*/")) return;
      continue;
    }
    if (lang == EditorLanguage::Zig && c == '@' && i + 1 < n && is_ident_start(line[i + 1])) {
      const size_t s = i++;
      while (i < n && is_ident_char(line[i])) ++i;
      push(s, i - s, TokenKind::Preprocessor);
      continue;
    }
    if (lang == EditorLanguage::Odin && c == '#' && i + 1 < n && is_ident_start(line[i + 1])) {
      const size_t s = i++;
      while (i < n && is_ident_char(line[i])) ++i;
      push(s, i - s, TokenKind::Preprocessor);
      continue;
    }
    if (lang == EditorLanguage::Rust && c == '#' && i + 1 < n && (line[i + 1] == '[' || line[i + 1] == '!')) {
      const size_t s = i++;
      while (i < n && line[i] != ']') ++i;
      if (i < n) ++i;
      push(s, i - s, TokenKind::Preprocessor);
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
      } else if (lang == EditorLanguage::Odin) {
        if (in_sorted(kOdinKeywords, w)) push(s, w.size(), TokenKind::Keyword);
        else if (in_sorted(kOdinTypes, w)) push(s, w.size(), TokenKind::Type);
        else if (call) push(s, w.size(), TokenKind::Function);
      } else if (lang == EditorLanguage::Zig) {
        if (in_sorted(kZigKeywords, w)) push(s, w.size(), TokenKind::Keyword);
        else if (in_sorted(kZigTypes, w)) push(s, w.size(), TokenKind::Type);
        else if (call) push(s, w.size(), TokenKind::Function);
      } else if (lang == EditorLanguage::Rust) {
        if (in_sorted(kRustKeywords, w)) push(s, w.size(), TokenKind::Keyword);
        else if (in_sorted(kRustTypes, w)) push(s, w.size(), TokenKind::Type);
        else if (call) push(s, w.size(), TokenKind::Function);
      }
      continue;
    }
    if (std::string_view("+-*/=<>!&|^~:?").find(c) != std::string_view::npos)
      push(i, 1, TokenKind::Operator);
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
    if (c == '#') { push(i, n - i, TokenKind::Comment); return; }
    if (c == '"' || c == '\'') {
      const char q = c;
      const size_t s = i++;
      while (i < n) {
        if (q == '"' && line[i] == '\\' && i + 1 < n) { i += 2; continue; }
        if (line[i++] == q) break;
      }
      push(s, i - s, TokenKind::String);
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(c)) != 0 ||
        ((c == '-' || c == '+') && i + 1 < n && std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0)) {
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

void lex_toml_line(std::string_view line, std::vector<HighlightSpan>& out) {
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
                              ? ((endBracket + 1 < n && line[endBracket + 1] == ']') ? endBracket + 2 : endBracket + 1)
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
      if (ch == '\\' && qChar == '"' && k + 1 < n) { ++k; continue; }
      if (ch == qChar) inQ = false;
      continue;
    }
    if (ch == '"' || ch == '\'') { inQ = true; qChar = ch; continue; }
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
      while (trimmedEnd > vPos && (line[trimmedEnd - 1] == ' ' || line[trimmedEnd - 1] == '\t')) --trimmedEnd;
      const std::string_view val = line.substr(vPos, trimmedEnd - vPos);
      if (!val.empty()) {
        if (val == "true" || val == "false" || val == "null" || val == "~" || val == "yes" || val == "no") {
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
      if (vEnd < n) out.push_back(HighlightSpan{vEnd, n - vEnd, TokenKind::Comment, HighlightStyle::None});
    }
    return;
  }
  lex_toml_value_tokens(line, i, out);
}

void lex_csv_line(std::string_view line, size_t line_idx, std::vector<HighlightSpan>& out) {
  const size_t n = line.size();
  if (n == 0) return;
  const char delim = (line.find('\t') != std::string_view::npos && line.find(',') == std::string_view::npos)
                         ? '\t'
                         : ',';
  constexpr std::array<TokenKind, 5> kColPalette = {
      TokenKind::Function, TokenKind::String, TokenKind::Number, TokenKind::Type, TokenKind::Preprocessor};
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

}  // namespace

namespace detail {

void lex_nasm_line(std::string_view line, std::vector<HighlightSpan>& out);

void lex_snapshot_range(const core::editor::PieceTable::Snapshot& snapshot,
                        EditorLanguage language,
                        size_t first_ln,
                        size_t span_cnt,
                        std::vector<std::vector<HighlightSpan>>& line_spans) {
  bool in_block = false;
  MarkdownLexState md_state;
  for (size_t i = 0; i < span_cnt; ++i) {
    const size_t ln = first_ln + i;
    if (language == EditorLanguage::Markdown) {
      lex_markdown_line(snapshot.line_text(ln), md_state, line_spans[i]);
    } else if (language == EditorLanguage::Toml) {
      lex_toml_line(snapshot.line_text(ln), line_spans[i]);
    } else if (language == EditorLanguage::Yaml) {
      lex_yaml_line(snapshot.line_text(ln), line_spans[i]);
    } else if (language == EditorLanguage::Csv) {
      lex_csv_line(snapshot.line_text(ln), ln, line_spans[i]);
    } else if (language == EditorLanguage::Nasm) {
      lex_nasm_line(snapshot.line_text(ln), line_spans[i]);
    } else {
      lex_line(snapshot.line_text(ln), language, in_block, line_spans[i]);
    }
  }
}

void lex_snippet_for_language(std::string_view snippet_utf8,
                              EditorLanguage language,
                              std::vector<std::vector<HighlightSpan>>& line_spans) {
  line_spans.clear();
  if (snippet_utf8.empty() || language == EditorLanguage::PlainText) return;
  bool in_block = false;
  MarkdownLexState md_state;
  size_t pos = 0;
  size_t line_idx = 0;
  while (pos <= snippet_utf8.size()) {
    const size_t nl = snippet_utf8.find('\n', pos);
    std::string_view line =
        (nl == std::string_view::npos) ? snippet_utf8.substr(pos) : snippet_utf8.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    std::vector<HighlightSpan> spans;
    if (language == EditorLanguage::Markdown) {
      lex_markdown_line(line, md_state, spans);
    } else if (language == EditorLanguage::Toml) {
      lex_toml_line(line, spans);
    } else if (language == EditorLanguage::Yaml) {
      lex_yaml_line(line, spans);
    } else if (language == EditorLanguage::Csv) {
      lex_csv_line(line, line_idx, spans);
    } else if (language == EditorLanguage::Nasm) {
      lex_nasm_line(line, spans);
    } else {
      lex_line(line, language, in_block, spans);
    }
    line_spans.push_back(std::move(spans));
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
    ++line_idx;
  }
}

}  // namespace detail

}  // namespace gridlock::services::editor
