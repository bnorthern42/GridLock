/**
 * @file SnippetSyntaxHighlighter.cpp
 * @brief Implementation of GridLock's shared full language-aware `SnippetSyntaxHighlighter`.
 */

#include "SnippetSyntaxHighlighter.hpp"

#include "../../../core/managers/ThemeManager.hpp"
#include "../../../services/editor/TreeSitterService.hpp"

#include <QRegularExpression>

namespace gridlock::ui {

SnippetSyntaxHighlighter::SnippetSyntaxHighlighter(QTextDocument* doc, const QString& language)
    : QSyntaxHighlighter(doc), m_language(language.trimmed().toLower()) {
  if (m_language.isEmpty()) m_language = QStringLiteral("cpp");
  refreshColors();
}

void SnippetSyntaxHighlighter::setLanguage(const QString& language) {
  const QString norm = language.trimmed().toLower();
  const QString next = norm.isEmpty() ? QStringLiteral("cpp") : norm;
  if (m_language == next) return;
  m_language = next;
  rehighlight();
}

void SnippetSyntaxHighlighter::refreshColors() {
  const auto pal = core::managers::ThemeManager::activePalette();
  services::editor::SyntaxPalette syn;
  if (!pal.isDark) {
    syn.keyword = QColor(QStringLiteral("#7c3aed"));
    syn.type = QColor(QStringLiteral("#b45309"));
    syn.function = QColor(QStringLiteral("#1d4ed8"));
    syn.string_lit = QColor(QStringLiteral("#15803d"));
    syn.number = QColor(QStringLiteral("#c2410c"));
    syn.comment = QColor(QStringLiteral("#6b7280"));
    syn.preprocessor = QColor(QStringLiteral("#0e7490"));
    syn.reg = QColor(QStringLiteral("#be123c"));
    syn.op = QColor(pal.textHex);
  }

  m_keywordFmt = QTextCharFormat();
  m_keywordFmt.setForeground(syn.keyword);
  m_keywordFmt.setFontWeight(QFont::DemiBold);

  m_typeFmt = QTextCharFormat();
  m_typeFmt.setForeground(syn.type);

  m_functionFmt = QTextCharFormat();
  m_functionFmt.setForeground(syn.function);

  m_macroFmt = QTextCharFormat();
  m_macroFmt.setForeground(syn.number);
  m_macroFmt.setFontWeight(QFont::DemiBold);

  m_numberFmt = QTextCharFormat();
  m_numberFmt.setForeground(syn.number);

  m_stringFmt = QTextCharFormat();
  m_stringFmt.setForeground(syn.string_lit);

  m_commentFmt = QTextCharFormat();
  m_commentFmt.setForeground(syn.comment);
  m_commentFmt.setFontItalic(true);

  m_preprocFmt = QTextCharFormat();
  m_preprocFmt.setForeground(syn.preprocessor);
  m_preprocFmt.setFontWeight(QFont::DemiBold);

  m_registerFmt = QTextCharFormat();
  m_registerFmt.setForeground(syn.reg);

  m_placeholderFmt = QTextCharFormat();
  m_placeholderFmt.setForeground(QColor(pal.warningHex));
  m_placeholderFmt.setFontWeight(QFont::Bold);

  rehighlight();
}

void SnippetSyntaxHighlighter::highlightBlock(const QString& text) {
  if (text.isEmpty()) return;

  const bool isFortran =
      (m_language == QLatin1String("fortran") || m_language == QLatin1String("f90") ||
       m_language == QLatin1String("f77"));
  const bool isLua = (m_language == QLatin1String("lua"));
  const bool isAsm =
      (m_language == QLatin1String("asm") || m_language == QLatin1String("x86") ||
       m_language == QLatin1String("x86_64") || m_language == QLatin1String("arm") ||
       m_language == QLatin1String("arm64") || m_language == QLatin1String("aarch64"));
  const bool isMarkdown =
      (m_language == QLatin1String("markdown") || m_language == QLatin1String("md") ||
       m_language == QLatin1String("mdx") || m_language == QLatin1String("mkd"));

  auto applyRe = [this, &text](const QRegularExpression& re, const QTextCharFormat& fmt,
                               int group = 0) {
    auto it = re.globalMatch(text);
    while (it.hasNext()) {
      const auto m = it.next();
      const int start = static_cast<int>(m.capturedStart(group));
      const int len = static_cast<int>(m.capturedLength(group));
      if (start >= 0 && len > 0) setFormat(start, len, fmt);
    }
  };

  if (isMarkdown) {
    static const QRegularExpression kFenceRe(QStringLiteral("^\\s{0,3}(`{3,}|~{3,})(.*)$"));
    static const QRegularExpression kPlaceholderRe(
        QStringLiteral("\\$\\{[0-9]+(?::[^}]*|\\|[^}]*\\|)?\\}|\\$[0-9]+"));
    const int prevState = previousBlockState();
    const bool inFence = (prevState == 1);
    const auto fenceMatch = kFenceRe.match(text);
    if (fenceMatch.hasMatch()) {
      setFormat(static_cast<int>(fenceMatch.capturedStart(1)),
                static_cast<int>(fenceMatch.capturedLength(1)), m_preprocFmt);
      if (!inFence && fenceMatch.capturedLength(2) > 0) {
        setFormat(static_cast<int>(fenceMatch.capturedStart(2)),
                  static_cast<int>(fenceMatch.capturedLength(2)), m_typeFmt);
      }
      setCurrentBlockState(inFence ? 0 : 1);
      applyRe(kPlaceholderRe, m_placeholderFmt);
      return;
    }
    setCurrentBlockState(inFence ? 1 : 0);
    if (inFence) {
      setFormat(0, static_cast<int>(text.size()), m_stringFmt);
      applyRe(kPlaceholderRe, m_placeholderFmt);
      return;
    }
    static const QRegularExpression kHeadingRe(QStringLiteral("^\\s{0,3}(#{1,6})(\\s+.*)?$"));
    if (const auto hm = kHeadingRe.match(text); hm.hasMatch()) {
      setFormat(static_cast<int>(hm.capturedStart(1)), static_cast<int>(hm.capturedLength(1)),
                m_commentFmt);
      if (hm.capturedLength(2) > 0) {
        setFormat(static_cast<int>(hm.capturedStart(2)), static_cast<int>(hm.capturedLength(2)),
                  hm.capturedLength(1) <= 2 ? m_keywordFmt : m_functionFmt);
      }
      applyRe(kPlaceholderRe, m_placeholderFmt);
      return;
    }
    static const QRegularExpression kQuoteRe(QStringLiteral("^\\s{0,3}>.*$"));
    if (kQuoteRe.match(text).hasMatch()) {
      setFormat(0, static_cast<int>(text.size()), m_commentFmt);
      applyRe(kPlaceholderRe, m_placeholderFmt);
      return;
    }
    static const QRegularExpression kListRe(QStringLiteral("^\\s*(?:[-*+]|\\d+[.)])\\s+(\\[[ xX]\\])?"));
    if (const auto lm = kListRe.match(text); lm.hasMatch()) {
      setFormat(0, static_cast<int>(lm.capturedLength(0)), m_keywordFmt);
      if (lm.capturedLength(1) > 0) {
        setFormat(static_cast<int>(lm.capturedStart(1)), static_cast<int>(lm.capturedLength(1)),
                  m_stringFmt);
      }
    }
    static const QRegularExpression kLinkRe(QStringLiteral("!?\\[([^\\]]+)\\]\\(([^)]+)\\)"));
    applyRe(kLinkRe, m_functionFmt, 1);
    applyRe(kLinkRe, m_stringFmt, 2);
    static const QRegularExpression kInlineCodeRe(QStringLiteral("`[^`]+`"));
    applyRe(kInlineCodeRe, m_stringFmt);
    applyRe(kPlaceholderRe, m_placeholderFmt);
    return;
  }

  // 1. Numbers (hex, binary, float, int)
  static const QRegularExpression kNumberRe(
      QStringLiteral("\\b(?:0[xX][0-9A-Fa-f_]+|0[bB][01_]+|[0-9]+(?:\\.[0-9]+)?(?:[eEdD][+-]?[0-9]+)?[uUlLfF]*)\\b"));
  applyRe(kNumberRe, m_numberFmt);

  // 2. Macros / ALL_CAPS constants (e.g. MPI_COMM_WORLD, MPI_DOUBLE, NULL, OPENMP)
  static const QRegularExpression kMacroRe(
      QStringLiteral("\\b[A-Z][A-Z0-9_]{2,}\\b"));
  applyRe(kMacroRe, m_macroFmt);

  // 3. Function calls (`ident(`) and Fortran `call ident`
  static const QRegularExpression kFuncCallRe(
      QStringLiteral("\\b([A-Za-z_][A-Za-z0-9_]*)\\s*(?=\\()"));
  applyRe(kFuncCallRe, m_functionFmt, 1);
  if (isFortran || m_language == QLatin1String("all")) {
    static const QRegularExpression kFortranCallRe(
        QStringLiteral("\\b(?:call|subroutine|function)\\s+([A-Za-z_][A-Za-z0-9_]*)"),
        QRegularExpression::CaseInsensitiveOption);
    applyRe(kFortranCallRe, m_functionFmt, 1);
  }

  // 4. Language-specific types & keywords
  if (isFortran) {
    static const QRegularExpression kFortTypeRe(
        QStringLiteral("\\b(integer|real|double\\s+precision|complex|logical|character|type|class|"
                       "intent|in|out|inout|allocatable|dimension|parameter|target|pointer)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kFortKwRe(
        QStringLiteral("\\b(program|module|subroutine|function|contains|implicit|none|use|only|"
                       "do|end\\s*do|end\\s*subroutine|end\\s*function|end\\s*module|end\\s*if|"
                       "end|if|then|else|elseif|call|return|allocate|deallocate|select|case|stop)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    applyRe(kFortTypeRe, m_typeFmt);
    applyRe(kFortKwRe, m_keywordFmt);
  } else if (isLua) {
    static const QRegularExpression kLuaKwRe(QStringLiteral(
        "\\b(local|function|end|if|then|else|elseif|for|in|do|while|repeat|until|return|break|"
        "and|or|not|nil|true|false)\\b"));
    applyRe(kLuaKwRe, m_keywordFmt);
  } else if (isAsm) {
    static const QRegularExpression kAsmKwRe(
        QStringLiteral("\\b(mov|movq|movl|add|sub|mul|imul|div|lea|push|pop|call|ret|jmp|je|jne|"
                       "jg|jl|cmp|test|nop|ldr|str|stp|ldp|adrp|bl|blr|cbz|cbnz|b|fmadd|fadd|fmul|"
                       "vaddpd|vmulpd|vfmadd231pd|syscall|svc)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kAsmRegRe(
        QStringLiteral("\\b(?:r(?:[abcd]x|[sb]p|[sd]i|[0-9]|1[0-5])[dwb]?|e(?:[abcd]x|[sb]p|[sd]i)|"
                       "[xyz]mm(?:[0-9]|[12][0-9]|3[01])|[xwv](?:[0-9]|[12][0-9]|3[01])|sp|lr|pc|fpcr|fpsr)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    applyRe(kAsmKwRe, m_keywordFmt);
    applyRe(kAsmRegRe, m_registerFmt);
  } else {
    // C / C++ / All
    static const QRegularExpression kCppTypeRe(QStringLiteral(
        "\\b(void|bool|char|short|int|long|float|double|unsigned|signed|size_t|ptrdiff_t|"
        "int8_t|int16_t|int32_t|int64_t|uint8_t|uint16_t|uint32_t|uint64_t|uintptr_t|"
        "MPI_Comm|MPI_Request|MPI_Status|MPI_Datatype|MPI_Op|MPI_Win|MPI_Info|"
        "QString|QVector|QList|QHash|QColor|std|vector|string|string_view|span|optional)\\b"));
    static const QRegularExpression kCppKwRe(QStringLiteral(
        "\\b(auto|const|constexpr|consteval|static|inline|extern|virtual|override|final|"
        "struct|class|enum|union|namespace|using|typename|template|public|private|protected|"
        "for|while|do|if|else|switch|case|default|break|continue|return|try|catch|throw|"
        "new|delete|noexcept|explicit|mutable|volatile|nullptr|true|false|sizeof|alignas|"
        "subroutine|function|module|implicit|none|end|local|then)\\b"));
    applyRe(kCppTypeRe, m_typeFmt);
    applyRe(kCppKwRe, m_keywordFmt);
  }

  // 5. Preprocessor & OpenMP directives (`#include`, `#pragma omp ...`, `!$omp ...`)
  static const QRegularExpression kPreprocRe(
      QStringLiteral("^\\s*(?:#\\s*[A-Za-z_][A-Za-z0-9_]*|!\\$omp\\b[^\\n]*)"),
      QRegularExpression::CaseInsensitiveOption);
  applyRe(kPreprocRe, m_preprocFmt);

  // 6. Strings & `#include <...>` headers
  static const QRegularExpression kIncludeAngleRe(
      QStringLiteral("#\\s*include\\s*(<[^>]+>)"));
  applyRe(kIncludeAngleRe, m_stringFmt, 1);
  static const QRegularExpression kStringRe(
      QStringLiteral("\"([^\"\\\\]|\\\\.)*\"|'([^'\\\\]|\\\\.)*'"));
  applyRe(kStringRe, m_stringFmt);

  // 7. Snippet placeholders (`$1`, `${1:default}`, `${2|a,b|}`, `$0`)
  static const QRegularExpression kPlaceholderRe(
      QStringLiteral("\\$\\{[0-9]+(?::[^}]*|\\|[^}]*\\|)?\\}|\\$[0-9]+"));
  applyRe(kPlaceholderRe, m_placeholderFmt);

  // 8. Comments (applied last so comments override tokens inside them)
  if (isFortran) {
    static const QRegularExpression kFortCommentRe(QStringLiteral("!(?!\\$omp).*$"),
                                                   QRegularExpression::CaseInsensitiveOption);
    applyRe(kFortCommentRe, m_commentFmt);
  } else if (isLua) {
    static const QRegularExpression kLuaCommentRe(QStringLiteral("--.*$"));
    applyRe(kLuaCommentRe, m_commentFmt);
  } else if (isAsm) {
    static const QRegularExpression kAsmCommentRe(QStringLiteral("(?:;|//).*$"));
    applyRe(kAsmCommentRe, m_commentFmt);
  } else {
    static const QRegularExpression kCppLineCommentRe(QStringLiteral("//.*$"));
    static const QRegularExpression kCppBlockCommentRe(QStringLiteral("/\\*.*?\\*/"));
    applyRe(kCppLineCommentRe, m_commentFmt);
    applyRe(kCppBlockCommentRe, m_commentFmt);
  }
}

}  // namespace gridlock::ui
