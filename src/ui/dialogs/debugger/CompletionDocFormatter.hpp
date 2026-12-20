/**
 * @file CompletionDocFormatter.hpp
 * @brief Pure HTML formatter for LSP completion documentation (Doxygen tags and code spans),
 *        snippet preview expansion, and `LspCompletionPreviewDrawer`.
 */

#pragma once

#include "../../../core/lsp/ClangdLspClient.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QFont>
#include <QFrame>
#include <QString>

class QLabel;
class QPaintEvent;
class QTextEdit;

namespace gridlock::ui {

class SnippetSyntaxHighlighter;

inline constexpr Qt::WindowFlags kCompletionPopupWindowFlags =
    (Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus |
     Qt::NoDropShadowWindowHint) &
    ~Qt::WindowStaysOnTopHint;

/**
 * @brief Formats raw LSP completion documentation (including Doxygen `@tag` / `\tag` blocks,
 *        inline code spans, and fenced code blocks) into theme-aware HTML for `QTextEdit`.
 *
 * Ordinary prose sentences are rendered with `uiFont` and never syntax-highlighted as C++ code;
 * monospace `codeFont` styling is applied only to identifiers, inline code spans, and code blocks.
 */
[[nodiscard]] QString formatCompletionDocHtml(
    const QString& rawDoc,
    const core::managers::ThemeManager::ThemePalette& palette,
    const QFont& uiFont,
    const QFont& codeFont);

/**
 * @brief Expands a snippet body into human-readable preview text with a trailing tab-stop summary.
 */
[[nodiscard]] QString formatExpandedSnippetPreview(const QString& rawBody);

/**
 * @class LspCompletionPreviewDrawer
 * @brief Floating side-by-side snippet and Doxygen documentation card paired with `LspCompletionPopup`.
 */
class LspCompletionPreviewDrawer final : public QFrame {
 public:
  explicit LspCompletionPreviewDrawer(QWidget* parent = nullptr);
  ~LspCompletionPreviewDrawer() override;

  void reloadChrome();
  void setSnippetContent(const core::ClangdLspClient::LspCompletionItem& item);
  void setSymbolContent(const core::ClangdLspClient::LspCompletionItem& item, bool resolving);

  [[nodiscard]] QString titleText() const;
  [[nodiscard]] QString metaText() const;
  [[nodiscard]] QString bodyText() const;
  [[nodiscard]] QString bodyHtml() const;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QLabel* m_titleLabel = nullptr;
  QLabel* m_metaLabel = nullptr;
  QFrame* m_divider = nullptr;
  QLabel* m_descLabel = nullptr;
  QTextEdit* m_bodyView = nullptr;
  SnippetSyntaxHighlighter* m_syntaxHighlighter = nullptr;
  core::ClangdLspClient::LspCompletionItem m_lastItem;
  bool m_hasContent = false;
  bool m_showingSnippet = false;
  bool m_lastResolving = false;
};

}  // namespace gridlock::ui
