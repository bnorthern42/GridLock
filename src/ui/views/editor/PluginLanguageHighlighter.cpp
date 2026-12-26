/**
 * @file PluginLanguageHighlighter.cpp
 * @brief Implementation of theme-derived ABI v2.2 semantic token mapping and nested injection lexing.
 */

#include "PluginLanguageHighlighter.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

#include <QFont>

namespace gridlock::services::editor {

namespace detail {

void lex_snippet_for_language(std::string_view snippet_utf8,
                              EditorLanguage language,
                              std::vector<std::vector<HighlightSpan>>& line_spans);

}  // namespace detail

namespace {

[[nodiscard]] std::string toAsciiLower(std::string_view sv) {
  std::string out(sv);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

[[nodiscard]] bool isIdentStart(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalpha(u) != 0 || c == '_' || u >= 0x80u;
}

[[nodiscard]] bool isIdentChar(char c) noexcept {
  const auto u = static_cast<unsigned char>(c);
  return std::isalnum(u) != 0 || c == '_' || u >= 0x80u;
}

template <size_t N>
[[nodiscard]] bool inSorted(const std::array<std::string_view, N>& arr, std::string_view w) noexcept {
  return std::binary_search(arr.begin(), arr.end(), w);
}

[[nodiscard]] int utf8ToUtf16(std::string_view utf8, size_t targetByte) noexcept {
  const size_t clamped = (std::min)(targetByte, utf8.size());
  size_t pos = 0u;
  int u16 = 0;
  while (pos < utf8.size() && pos < clamped) {
    size_t next = 0u;
    const uint32_t cp = core::editor::utf8::decode_next(utf8, pos, &next);
    if (next > clamped) break;
    u16 += (cp >= 0x10000u) ? 2 : 1;
    pos = next;
  }
  return u16;
}

[[nodiscard]] EditorLanguage resolveBuiltinInjectionLang(std::string_view lowerLang) noexcept {
  if (lowerLang == "c") return EditorLanguage::C;
  if (lowerLang == "cpp" || lowerLang == "c++" || lowerLang == "cxx" || lowerLang == "cc" ||
      lowerLang == "hpp" || lowerLang == "h" || lowerLang == "cuda" || lowerLang == "cu") {
    return EditorLanguage::Cpp;
  }
  if (lowerLang == "fortran" || lowerLang == "f90" || lowerLang == "f95" ||
      lowerLang == "f03" || lowerLang == "f08" || lowerLang == "f77" || lowerLang == "f") {
    return EditorLanguage::Fortran;
  }
  if (lowerLang == "lua") return EditorLanguage::Lua;
  if (lowerLang == "asm" || lowerLang == "assembly" || lowerLang == "s") return EditorLanguage::Assembly;
  if (lowerLang == "nasm") return EditorLanguage::Nasm;
  if (lowerLang == "markdown" || lowerLang == "md") return EditorLanguage::Markdown;
  if (lowerLang == "odin") return EditorLanguage::Odin;
  if (lowerLang == "zig" || lowerLang == "zon") return EditorLanguage::Zig;
  if (lowerLang == "rust" || lowerLang == "rs") return EditorLanguage::Rust;
  if (lowerLang == "toml") return EditorLanguage::Toml;
  if (lowerLang == "yaml" || lowerLang == "yml") return EditorLanguage::Yaml;
  if (lowerLang == "csv" || lowerLang == "tsv") return EditorLanguage::Csv;
  return EditorLanguage::PlainText;
}

constexpr std::array<std::string_view, 35> kPythonKeywords = {
    "False", "None", "True", "and", "as", "assert", "async", "await", "break", "class",
    "continue", "def", "del", "elif", "else", "except", "finally", "for", "from", "global",
    "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise",
    "return", "try", "while", "with", "yield",
};
constexpr std::array<std::string_view, 14> kPythonTypes = {
    "bool", "bytes", "dict", "float", "int", "list", "object", "range", "set", "str",
    "tuple", "type", "Any", "Optional",
};
constexpr std::array<std::string_view, 22> kShellKeywords = {
    "case", "do", "done", "elif", "else", "esac", "export", "fi", "for", "function",
    "if", "in", "local", "readonly", "return", "select", "set", "then", "until", "while",
    "true", "false",
};
constexpr std::array<std::string_view, 18> kSqlKeywords = {
    "and", "as", "by", "create", "delete", "from", "group", "insert", "into", "join",
    "limit", "not", "null", "or", "order", "select", "update", "where",
};
constexpr std::array<std::string_view, 16> kCmakeKeywords = {
    "add_custom_target", "add_executable", "add_library", "cmake_minimum_required",
    "else", "elseif", "endforeach", "endif", "find_package", "foreach", "if",
    "include", "option", "project", "set", "target_link_libraries",
};

void lexLightweightScriptLine(std::string_view line,
                              std::string_view lowerLang,
                              std::vector<HighlightSpan>& out) {
  const bool isPython = (lowerLang == "python" || lowerLang == "py");
  const bool isShell = (lowerLang == "sh" || lowerLang == "bash" || lowerLang == "shell" || lowerLang == "zsh");
  const bool isJson = (lowerLang == "json");
  const bool isSql = (lowerLang == "sql");
  const bool isCmake = (lowerLang == "cmake");

  const size_t n = line.size();
  size_t i = 0u;
  while (i < n) {
    const char c = line[i];
    if (c == ' ' || c == '\t' || c == '\r') {
      ++i;
      continue;
    }
    if ((isPython || isShell || isCmake) && c == '#') {
      out.push_back(HighlightSpan{i, n - i, TokenKind::Comment, HighlightStyle::None});
      return;
    }
    if (isSql && c == '-' && i + 1 < n && line[i + 1] == '-') {
      out.push_back(HighlightSpan{i, n - i, TokenKind::Comment, HighlightStyle::None});
      return;
    }
    if (isPython && c == '@') {
      const size_t start = i++;
      while (i < n && (isIdentChar(line[i]) || line[i] == '.')) ++i;
      out.push_back(HighlightSpan{start, i - start, TokenKind::Preprocessor, HighlightStyle::None});
      continue;
    }
    if (isShell && c == '$') {
      const size_t start = i++;
      if (i < n && line[i] == '{') {
        while (i < n && line[i] != '}') ++i;
        if (i < n) ++i;
      } else {
        while (i < n && isIdentChar(line[i])) ++i;
      }
      out.push_back(HighlightSpan{start, i - start, TokenKind::Register, HighlightStyle::None});
      continue;
    }
    if (c == '"' || c == '\'') {
      const char q = c;
      const size_t start = i++;
      while (i < n) {
        if (line[i] == '\\' && i + 1 < n) {
          i += 2;
          continue;
        }
        if (line[i] == q) {
          ++i;
          break;
        }
        ++i;
      }
      TokenKind tk = TokenKind::String;
      if (isJson) {
        size_t look = i;
        while (look < n && (line[look] == ' ' || line[look] == '\t')) ++look;
        if (look < n && line[look] == ':') tk = TokenKind::Function;
      }
      out.push_back(HighlightSpan{start, i - start, tk, HighlightStyle::None});
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
      const size_t start = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == '.' || line[i] == '_')) {
        ++i;
      }
      out.push_back(HighlightSpan{start, i - start, TokenKind::Number, HighlightStyle::None});
      continue;
    }
    if (isIdentStart(c)) {
      const size_t start = i++;
      while (i < n && isIdentChar(line[i])) ++i;
      const std::string_view word = line.substr(start, i - start);
      if (isPython) {
        if (inSorted(kPythonKeywords, word)) {
          out.push_back(HighlightSpan{start, i - start, TokenKind::Keyword, HighlightStyle::None});
        } else if (inSorted(kPythonTypes, word)) {
          out.push_back(HighlightSpan{start, i - start, TokenKind::Type, HighlightStyle::None});
        } else {
          size_t look = i;
          while (look < n && line[look] == ' ') ++look;
          if (look < n && line[look] == '(') {
            out.push_back(HighlightSpan{start, i - start, TokenKind::Function, HighlightStyle::None});
          }
        }
      } else if (isShell) {
        if (inSorted(kShellKeywords, word)) {
          out.push_back(HighlightSpan{start, i - start, TokenKind::Keyword, HighlightStyle::None});
        }
      } else if (isJson) {
        if (word == "true" || word == "false" || word == "null") {
          out.push_back(HighlightSpan{start, i - start, TokenKind::Keyword, HighlightStyle::None});
        }
      } else if (isSql) {
        const std::string lw = toAsciiLower(word);
        if (inSorted(kSqlKeywords, lw)) {
          out.push_back(HighlightSpan{start, i - start, TokenKind::Keyword, HighlightStyle::None});
        }
      } else if (isCmake) {
        const std::string lw = toAsciiLower(word);
        if (inSorted(kCmakeKeywords, lw)) {
          out.push_back(HighlightSpan{start, i - start, TokenKind::Function, HighlightStyle::None});
        }
      }
      continue;
    }
    ++i;
  }
}

[[nodiscard]] QTextCharFormat formatForBuiltinToken(TokenKind kind,
                                                    uint8_t styleFlags,
                                                    const SyntaxPalette& palette) {
  const std::array<QColor, 9> colors = {
      palette.keyword,      palette.type,   palette.function,
      palette.string_lit,   palette.number, palette.comment,
      palette.preprocessor, palette.reg,    palette.op,
  };
  QTextCharFormat fmt;
  fmt.setForeground(colors[static_cast<size_t>(kind)]);
  if ((styleFlags & HighlightStyle::Bold) != 0u) {
    fmt.setFontWeight(QFont::Bold);
  } else if (kind == TokenKind::Keyword) {
    fmt.setFontWeight(QFont::DemiBold);
  }
  if ((styleFlags & HighlightStyle::Italic) != 0u) fmt.setFontItalic(true);
  if ((styleFlags & HighlightStyle::Underline) != 0u) fmt.setFontUnderline(true);
  if ((styleFlags & HighlightStyle::StrikeOut) != 0u) fmt.setFontStrikeOut(true);
  return fmt;
}

struct LineSlice {
  size_t startByte = 0u;
  size_t contentEndByte = 0u;  // Excludes trailing '\n' and optional '\r'.
  size_t fullEndByte = 0u;     // Includes '\n' if present.
};

[[nodiscard]] std::vector<LineSlice> indexLines(std::string_view text) {
  std::vector<LineSlice> lines;
  if (text.empty()) {
    lines.push_back(LineSlice{0u, 0u, 0u});
    return lines;
  }
  size_t pos = 0u;
  while (pos <= text.size()) {
    const size_t nl = text.find('\n', pos);
    const size_t lineEnd = (nl == std::string_view::npos) ? text.size() : nl;
    size_t contentEnd = lineEnd;
    if (contentEnd > pos && text[contentEnd - 1] == '\r') --contentEnd;
    const size_t fullEnd = (nl == std::string_view::npos) ? text.size() : (nl + 1u);
    lines.push_back(LineSlice{pos, contentEnd, fullEnd});
    if (nl == std::string_view::npos) break;
    pos = nl + 1u;
  }
  return lines;
}

[[nodiscard]] size_t findLineForByte(const std::vector<LineSlice>& lines, size_t byteOff) noexcept {
  auto it = std::upper_bound(
      lines.begin(), lines.end(), byteOff,
      [](size_t off, const LineSlice& ls) { return off < ls.startByte; });
  if (it == lines.begin()) return 0u;
  return static_cast<size_t>(std::distance(lines.begin(), it) - 1);
}

}  // namespace

QTextCharFormat PluginLanguageHighlighter::formatForSemanticToken(
    uint16_t tokenKind,
    uint16_t styleFlags,
    const SyntaxPalette& palette,
    const QColor& defaultForeground) {
  QTextCharFormat fmt;
  QColor fg = defaultForeground.isValid() ? defaultForeground : palette.op;

  switch (tokenKind) {
    case GRIDLOCK_SEM_PLAIN:
      fg = defaultForeground.isValid() ? defaultForeground : palette.op;
      break;
    case GRIDLOCK_SEM_COMMENT:
      fg = palette.comment;
      break;
    case GRIDLOCK_SEM_DOC_COMMENT:
      fg = palette.comment;
      fmt.setFontItalic(true);
      break;
    case GRIDLOCK_SEM_KEYWORD:
      fg = palette.keyword;
      fmt.setFontWeight(QFont::DemiBold);
      break;
    case GRIDLOCK_SEM_DIRECTIVE:
      fg = palette.preprocessor;
      break;
    case GRIDLOCK_SEM_TYPE:
      fg = palette.type;
      break;
    case GRIDLOCK_SEM_FUNCTION:
      fg = palette.function;
      break;
    case GRIDLOCK_SEM_VARIABLE:
      fg = defaultForeground.isValid() ? defaultForeground : palette.op;
      break;
    case GRIDLOCK_SEM_CONSTANT:
    case GRIDLOCK_SEM_NUMBER:
      fg = palette.number;
      break;
    case GRIDLOCK_SEM_STRING:
      fg = palette.string_lit;
      break;
    case GRIDLOCK_SEM_VERBATIM:
      fg = palette.string_lit;
      break;
    case GRIDLOCK_SEM_OPERATOR:
    case GRIDLOCK_SEM_PUNCTUATION:
      fg = palette.op;
      break;
    case GRIDLOCK_SEM_HEADING_1:
      fg = palette.function;
      fmt.setFontWeight(QFont::Bold);
      break;
    case GRIDLOCK_SEM_HEADING_2:
      fg = palette.keyword;
      fmt.setFontWeight(QFont::Bold);
      break;
    case GRIDLOCK_SEM_HEADING_3:
      fg = palette.type;
      fmt.setFontWeight(QFont::Bold);
      break;
    case GRIDLOCK_SEM_HEADING_4:
      fg = palette.preprocessor;
      fmt.setFontWeight(QFont::Bold);
      break;
    case GRIDLOCK_SEM_HEADING_5:
      fg = palette.string_lit;
      fmt.setFontWeight(QFont::Bold);
      break;
    case GRIDLOCK_SEM_HEADING_6:
      fg = palette.number;
      fmt.setFontWeight(QFont::Bold);
      break;
    case GRIDLOCK_SEM_EMPHASIS_BOLD:
      fg = defaultForeground.isValid() ? defaultForeground : palette.op;
      fmt.setFontWeight(QFont::Bold);
      break;
    case GRIDLOCK_SEM_EMPHASIS_ITALIC:
      fg = defaultForeground.isValid() ? defaultForeground : palette.op;
      fmt.setFontItalic(true);
      break;
    case GRIDLOCK_SEM_EMPHASIS_UNDERLINE:
      fg = defaultForeground.isValid() ? defaultForeground : palette.op;
      fmt.setFontUnderline(true);
      break;
    case GRIDLOCK_SEM_EMPHASIS_STRIKE:
      fg = palette.comment;
      fmt.setFontStrikeOut(true);
      break;
    case GRIDLOCK_SEM_LINK:
      fg = palette.function;
      fmt.setFontUnderline(true);
      break;
    case GRIDLOCK_SEM_TIMESTAMP:
      fg = palette.preprocessor;
      break;
    case GRIDLOCK_SEM_TAG:
      fg = palette.number;
      break;
    case GRIDLOCK_SEM_PROPERTY_KEY:
      fg = palette.type;
      break;
    case GRIDLOCK_SEM_TABLE_BORDER:
      fg = palette.comment;
      break;
    case GRIDLOCK_SEM_DIAG_ERROR:
      fg = palette.reg;
      break;
    case GRIDLOCK_SEM_DIAG_WARN:
      fg = palette.type;
      break;
    case GRIDLOCK_SEM_DIAG_INFO:
      fg = palette.preprocessor;
      break;
    default:
      fg = defaultForeground.isValid() ? defaultForeground : palette.op;
      break;
  }

  fmt.setForeground(fg);
  if ((styleFlags & GRIDLOCK_SPAN_FLAG_BOLD) != 0u) fmt.setFontWeight(QFont::Bold);
  if ((styleFlags & GRIDLOCK_SPAN_FLAG_ITALIC) != 0u) fmt.setFontItalic(true);
  if ((styleFlags & GRIDLOCK_SPAN_FLAG_UNDERLINE) != 0u) fmt.setFontUnderline(true);
  if ((styleFlags & GRIDLOCK_SPAN_FLAG_STRIKE) != 0u) fmt.setFontStrikeOut(true);
  return fmt;
}

std::vector<std::vector<HighlightSpan>> PluginLanguageHighlighter::lexEmbeddedSnippet(
    std::string_view snippetUtf8,
    std::string_view langId) {
  std::vector<std::vector<HighlightSpan>> out;
  if (snippetUtf8.empty() || langId.empty()) return out;

  const std::string lower = toAsciiLower(langId);
  const EditorLanguage builtin = resolveBuiltinInjectionLang(lower);
  if (builtin != EditorLanguage::PlainText) {
    detail::lex_snippet_for_language(snippetUtf8, builtin, out);
    return out;
  }

  if (lower == "python" || lower == "py" || lower == "sh" || lower == "bash" ||
      lower == "shell" || lower == "zsh" || lower == "json" || lower == "sql" ||
      lower == "cmake") {
    size_t pos = 0u;
    while (pos <= snippetUtf8.size()) {
      const size_t nl = snippetUtf8.find('\n', pos);
      std::string_view line =
          (nl == std::string_view::npos) ? snippetUtf8.substr(pos) : snippetUtf8.substr(pos, nl - pos);
      if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
      std::vector<HighlightSpan> spans;
      lexLightweightScriptLine(line, lower, spans);
      out.push_back(std::move(spans));
      if (nl == std::string_view::npos) break;
      pos = nl + 1u;
    }
  }
  return out;
}

std::vector<QList<QTextLayout::FormatRange>> PluginLanguageHighlighter::buildLineFormats(
    std::string_view utf8Text,
    const core::plugins::PluginDocumentDataResult& result,
    const SyntaxPalette& palette,
    const QColor& defaultForeground,
    bool enableInjections) {
  const std::vector<LineSlice> lines = indexLines(utf8Text);
  std::vector<QList<QTextLayout::FormatRange>> perLine(lines.size());
  if (!result.ok) return perLine;

  auto appendDocRange = [&](size_t startByte, size_t endByte, const QTextCharFormat& fmt) {
    if (startByte >= endByte || startByte >= utf8Text.size()) return;
    const size_t clampedEnd = (std::min)(endByte, utf8Text.size());
    size_t ln = findLineForByte(lines, startByte);
    while (ln < lines.size() && lines[ln].startByte < clampedEnd) {
      const auto& ls = lines[ln];
      const size_t segStart = (std::max)(startByte, ls.startByte);
      const size_t segEnd = (std::min)(clampedEnd, ls.contentEndByte);
      if (segEnd > segStart) {
        const std::string_view lineView = utf8Text.substr(ls.startByte, ls.contentEndByte - ls.startByte);
        const int u16s = utf8ToUtf16(lineView, segStart - ls.startByte);
        const int u16e = utf8ToUtf16(lineView, segEnd - ls.startByte);
        if (u16e > u16s) {
          perLine[ln].push_back(QTextLayout::FormatRange{u16s, u16e - u16s, fmt});
        }
      }
      ++ln;
    }
  };

  // 1. Apply host-validated plugin semantic spans first.
  for (const auto& sp : result.spans) {
    const QTextCharFormat fmt =
        formatForSemanticToken(sp.tokenKind, sp.flags, palette, defaultForeground);
    appendDocRange(sp.startByte, sp.endByte, fmt);
  }

  // 2. Layer nested language injections strictly inside `[inj.startByte, inj.endByte)`.
  if (enableInjections) {
    for (const auto& inj : result.injections) {
      if (inj.startByte >= inj.endByte || inj.startByte >= utf8Text.size()) continue;
      const size_t injStart = inj.startByte;
      const size_t injEnd = (std::min)(static_cast<size_t>(inj.endByte), utf8Text.size());
      const std::string_view snippet = utf8Text.substr(injStart, injEnd - injStart);
      const auto embeddedLines = lexEmbeddedSnippet(snippet, inj.langId);
      if (embeddedLines.empty()) continue;

      size_t subLineOffset = 0u;
      for (size_t subIdx = 0u; subIdx < embeddedLines.size() && subLineOffset <= snippet.size(); ++subIdx) {
        const size_t nl = snippet.find('\n', subLineOffset);
        const size_t subLineEnd = (nl == std::string_view::npos) ? snippet.size() : nl;
        for (const auto& hsp : embeddedLines[subIdx]) {
          const size_t absStart = injStart + subLineOffset + hsp.byte_start;
          const size_t absEnd =
              (std::min)(injStart + subLineOffset + hsp.byte_start + hsp.byte_len, injStart + subLineEnd);
          if (absStart < injStart || absEnd > injEnd || absStart >= absEnd) continue;
          appendDocRange(absStart, absEnd, formatForBuiltinToken(hsp.kind, hsp.style_flags, palette));
        }
        if (nl == std::string_view::npos) break;
        subLineOffset = nl + 1u;
      }
    }
  }

  return perLine;
}

bool PluginLanguageAstOutlineAdapter::matches(std::string_view filePath,
                                              std::string_view languageId) const {
  if (!m_registry || filePath.empty()) return false;
  const QString qFile = QString::fromUtf8(filePath.data(), static_cast<qsizetype>(filePath.size()));
  const QString qLang = QString::fromLatin1(languageId.data(), static_cast<qsizetype>(languageId.size()));
  return m_registry->hasOutlineProviderFor(qFile, qLang) ||
         m_registry->hasHighlightProviderFor(qFile, qLang);
}

std::vector<core::editor::AstSymbol> PluginLanguageAstOutlineAdapter::extractSymbols(
    const core::editor::PieceTable& table,
    std::string_view utf8Text,
    std::string_view languageId,
    std::string_view filePath) const {
  if (!m_registry || filePath.empty()) return {};
  const QString qFile = QString::fromUtf8(filePath.data(), static_cast<qsizetype>(filePath.size()));
  const QString qLang = QString::fromLatin1(languageId.data(), static_cast<qsizetype>(languageId.size()));
  if (!m_registry->hasOutlineProviderFor(qFile, qLang)) return {};
  const auto outRes = m_registry->evaluateOutline(qFile, qLang, utf8Text, 0u);
  if (!outRes.matched || !outRes.ok) return {};

  std::vector<core::editor::AstSymbol> syms;
  syms.reserve(outRes.entries.size());
  const size_t lineCount = table.line_count();
  for (const auto& entry : outRes.entries) {
    if (entry.label.isEmpty() || lineCount == 0u) continue;
    const size_t sLn = (std::min)(static_cast<size_t>(entry.startLine), lineCount - 1u);
    const size_t eLn = (std::min)(static_cast<size_t>(entry.endLine), lineCount - 1u);
    const size_t selLn = (std::min)(static_cast<size_t>(entry.selectionLine), lineCount - 1u);
    core::editor::AstSymbolKind kind = core::editor::AstSymbolKind::Function;
    switch (entry.kind) {
      case GRIDLOCK_OUTLINE_METHOD: kind = core::editor::AstSymbolKind::Method; break;
      case GRIDLOCK_OUTLINE_CLASS: kind = core::editor::AstSymbolKind::Class; break;
      case GRIDLOCK_OUTLINE_STRUCT: kind = core::editor::AstSymbolKind::Struct; break;
      case GRIDLOCK_OUTLINE_NAMESPACE:
      case GRIDLOCK_OUTLINE_HEADING:
      case GRIDLOCK_OUTLINE_SECTION: kind = core::editor::AstSymbolKind::Namespace; break;
      default: kind = core::editor::AstSymbolKind::Function; break;
    }
    syms.push_back(core::editor::AstSymbol{
        entry.label.toStdString(), kind, selLn,
        table.line_range(sLn).start_byte,
        table.line_range((std::max)(sLn, eLn)).end_byte,
    });
  }
  return syms;
}

std::vector<core::editor::FoldSpan> PluginLanguageAstOutlineAdapter::extractFoldSpans(
    const core::editor::PieceTable& table,
    std::string_view utf8Text,
    std::string_view languageId,
    std::string_view filePath) const {
  (void)table;
  if (!m_registry || filePath.empty()) return {};
  const QString qFile = QString::fromUtf8(filePath.data(), static_cast<qsizetype>(filePath.size()));
  const QString qLang = QString::fromLatin1(languageId.data(), static_cast<qsizetype>(languageId.size()));
  if (!m_registry->hasHighlightProviderFor(qFile, qLang)) return {};
  const auto docRes = m_registry->evaluateDocument(qFile, qLang, utf8Text, 0u);
  if (!docRes.matched || !docRes.ok) return {};
  return docRes.folds;
}

}  // namespace gridlock::services::editor
