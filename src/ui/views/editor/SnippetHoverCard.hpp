/**
 * @file SnippetHoverCard.hpp
 * @brief Neovim-style non-activating rounded floating preview card for snippet hover in
 *        `SourceCodeView` and `WhichKeyPopup`.
 */

#pragma once

#include "../../../core/editor/SnippetRegistry.hpp"

#include <QFrame>
#include <QPoint>
#include <QString>

class QLabel;
class QTextEdit;

namespace gridlock::ui {

class SnippetSyntaxHighlighter;

class SnippetHoverCard : public QFrame {
  Q_OBJECT

 public:
  explicit SnippetHoverCard(QWidget* parent = nullptr);
  ~SnippetHoverCard() override = default;

  /// @brief Renders `snippet` metadata and syntax-tinted expanded code preview near `globalAnchor`.
  void showSnippet(const core::editor::SnippetTemplate& snippet, const QPoint& globalAnchor);

  /// @brief Formats the expanded preview text (with default placeholder values resolved).
  [[nodiscard]] static QString formatExpandedPreviewText(const QString& rawBody);

  [[nodiscard]] QString currentPrefix() const noexcept { return m_currentPrefix; }
  [[nodiscard]] QString renderedPreviewPlainText() const;
  [[nodiscard]] QString headerTitleText() const;

 protected:
  void paintEvent(QPaintEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

 private:
  void applyThemeChrome();

  QLabel* m_titleLabel = nullptr;
  QLabel* m_badgesLabel = nullptr;
  QFrame* m_div1 = nullptr;
  QLabel* m_descLabel = nullptr;
  QFrame* m_div2 = nullptr;
  QTextEdit* m_codePreview = nullptr;
  SnippetSyntaxHighlighter* m_syntaxHighlighter = nullptr;
  QString m_currentPrefix;
};

}  // namespace gridlock::ui
