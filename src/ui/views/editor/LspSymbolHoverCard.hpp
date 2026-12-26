/**
 * @file LspSymbolHoverCard.hpp
 * @brief Non-activating, theme-aware, AT-SPI2-accessible LSP symbol hover card.
 */

#pragma once

#include <QFrame>
#include <QPoint>
#include <QString>

#include "../../../core/managers/ThemeManager.hpp"

class QLabel;
class QPaintEvent;

namespace gridlock::ui {

/**
 * @class LspSymbolHoverCard
 * @brief Floating symbol hover tooltip rendering HTML-escaped LSP Markdown/plaintext
 *        documentation (`MarkupContent` / `MarkedString`) using the active workstation palette.
 *
 * Uses `Qt::ToolTip | Qt::FramelessWindowHint` (never `Qt::Popup`) so AT-SPI2 exposes child
 * widgets and hovering never steals focus or grabs the pointer.
 */
class LspSymbolHoverCard : public QFrame {
  Q_OBJECT

 public:
  explicit LspSymbolHoverCard(QWidget* parent = nullptr);
  ~LspSymbolHoverCard() override = default;

  /// @brief Renders @p markdown (HTML-escaped) and displays the card anchored near @p globalAnchor.
  ///        Hides the card immediately if @p markdown is empty or whitespace-only.
  void showHoverMarkdown(const QString& markdown, const QPoint& globalAnchor);

  /// @brief Re-applies active workstation palette colors and re-renders current hover content.
  void reloadStyle();

  /// @brief Converts LSP hover Markdown/plaintext into strictly HTML-escaped safe rich text.
  [[nodiscard]] static QString formatHoverMarkdownToSafeHtml(
      const QString& markdown,
      const core::ThemeManager::ThemePalette& pal);

  /// @brief Produces clean plain text (fences stripped, no HTML tags) for accessible descriptions.
  [[nodiscard]] static QString extractHoverPlainText(const QString& markdown);

  [[nodiscard]] QLabel* contentLabel() const noexcept { return m_contentLabel; }
  [[nodiscard]] const QString& renderedPlainText() const noexcept { return m_plainText; }
  [[nodiscard]] const QString& renderedRichHtml() const noexcept { return m_richHtml; }

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QLabel* m_contentLabel = nullptr;
  QString m_rawMarkdown;
  QString m_plainText;
  QString m_richHtml;
};

}  // namespace gridlock::ui
