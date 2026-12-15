/**
 * @file SnippetSyntaxHighlighter.hpp
 * @brief Full language-aware syntax highlighter (C/C++, Fortran, Lua, x86/ARM Assembly)
 *        for snippet previews (`SnippetHoverCard`, `LspCompletionPopup` drawer, and
 *        `Preferences -> Snippets`) using GridLock's `SyntaxPalette` and `ThemeManager` tokens.
 */

#pragma once

#include <QSyntaxHighlighter>
#include <QString>
#include <QTextCharFormat>

namespace gridlock::ui {

class SnippetSyntaxHighlighter final : public QSyntaxHighlighter {
  Q_OBJECT

 public:
  explicit SnippetSyntaxHighlighter(QTextDocument* doc,
                                    const QString& language = QStringLiteral("cpp"));

  /// @brief Switches language rules (`"cpp"`, `"c"`, `"fortran"`, `"lua"`, `"asm"`, `"x86"`, `"arm"`, `"all"`).
  void setLanguage(const QString& language);

  /// @brief Rebuilds token formats from the active Dark/Light `ThemeManager` palette.
  void refreshColors();

 protected:
  void highlightBlock(const QString& text) override;

 private:
  QString m_language = QStringLiteral("cpp");
  QTextCharFormat m_keywordFmt;
  QTextCharFormat m_typeFmt;
  QTextCharFormat m_functionFmt;
  QTextCharFormat m_macroFmt;
  QTextCharFormat m_numberFmt;
  QTextCharFormat m_stringFmt;
  QTextCharFormat m_commentFmt;
  QTextCharFormat m_preprocFmt;
  QTextCharFormat m_registerFmt;
  QTextCharFormat m_placeholderFmt;
};

}  // namespace gridlock::ui
