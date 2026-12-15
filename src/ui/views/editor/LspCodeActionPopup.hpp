/**
 * @file LspCodeActionPopup.hpp
 * @brief Compact keyboard-navigable quick-fix and code-action menu grouped by
 *        `Quick Fix`, `Refactor`, and `Source Action` with preview tooltips.
 */

#pragma once

#include <QFrame>
#include <QPoint>
#include <QVector>

#include "../../../core/lsp/WorkspaceEditApplier.hpp"

class QKeyEvent;
class QLabel;
class QListWidget;
class QListWidgetItem;

namespace gridlock::ui {

/**
 * @class LspCodeActionPopup
 * @brief Floating LSP Code Action menu opened via `Alt+Enter`, Vim `ga`, Command Palette, or gutter lightbulb.
 */
class LspCodeActionPopup : public QFrame {
  Q_OBJECT

 public:
  explicit LspCodeActionPopup(QWidget* parent = nullptr);
  ~LspCodeActionPopup() override = default;

  /// @brief Populates grouped `Quick Fix`, `Refactor`, and `Source Action` entries and selects the first preferred item.
  void setActions(const QVector<core::LspCodeActionItem>& actions);

  /// @brief Returns the currently populated selectable actions.
  [[nodiscard]] const QVector<core::LspCodeActionItem>& actions() const noexcept {
    return m_actions;
  }

  /// @brief Returns the index into `actions()` of the currently highlighted row, or `-1`.
  [[nodiscard]] int selectedActionIndex() const;

  /// @brief Returns the total number of rows in the internal list (including section headers).
  [[nodiscard]] int totalRowCount() const;

  /// @brief Moves selection to the next actionable item (wrapping around and skipping group headers).
  void selectNext();

  /// @brief Moves selection to the previous actionable item (wrapping around and skipping group headers).
  void selectPrevious();

  /// @brief Emits `actionTriggered` for the currently highlighted item and hides the popup.
  bool triggerCurrent();

  /// @brief Positions and clamps the popup near `globalAnchor` on the target screen.
  void popupAt(const QPoint& globalAnchor);

  /// @brief Re-applies active workstation theme colors and icon tints.
  void reloadStyle();

 signals:
  void actionTriggered(const gridlock::core::LspCodeActionItem& action);

 protected:
  void keyPressEvent(QKeyEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void moveSelectableRow(int delta);
  void updatePreviewFooter();

  QVector<core::LspCodeActionItem> m_actions;
  QListWidget* m_listWidget = nullptr;
  QLabel* m_previewLabel = nullptr;
};

}  // namespace gridlock::ui
