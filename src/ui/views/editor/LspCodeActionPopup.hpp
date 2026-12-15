/**
 * @file LspCodeActionPopup.hpp
 * @brief Compact keyboard-navigable quick-fix and code-action menu grouped by
 *        `Quick Fix`, `Refactor`, and `Source Action` with preview tooltips.
 */

#pragma once

#include <QFrame>
#include <QPoint>
#include <QVector>

#include <optional>

#include "../../../core/lsp/WorkspaceEditApplier.hpp"

class QHideEvent;
class QKeyEvent;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPaintEvent;
class QShowEvent;
class QToolButton;
class QWidget;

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
  void setActions(const QVector<core::LspCodeActionItem>& actions,
                  std::optional<core::LspCodeActionCategory> initialFilter = std::nullopt);

  /// @brief Filters visible popup rows to `filter` (`std::nullopt` shows all categories).
  void setCategoryFilter(std::optional<core::LspCodeActionCategory> filter);

  [[nodiscard]] std::optional<core::LspCodeActionCategory> categoryFilter() const noexcept {
    return m_categoryFilter;
  }

  [[nodiscard]] QToolButton* allFilterButton() const noexcept { return m_filterAllBtn; }
  [[nodiscard]] QToolButton* quickFixFilterButton() const noexcept { return m_filterQuickFixBtn; }
  [[nodiscard]] QToolButton* refactorFilterButton() const noexcept { return m_filterRefactorBtn; }
  [[nodiscard]] bool isFilterBarVisible() const noexcept {
    return m_filterBar != nullptr && m_filterBar->isVisible();
  }
  [[nodiscard]] QListWidget* actionListWidget() const noexcept { return m_listWidget; }
  [[nodiscard]] QString previewFooterText() const;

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
  void refactorQueryRequested(const QPoint& anchorGlobalPos);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void rebuildListRows();
  void syncFilterButtonChecks();
  void moveSelectableRow(int delta);
  void updatePreviewFooter();

  QVector<core::LspCodeActionItem> m_actions;
  QWidget* m_filterBar = nullptr;
  QListWidget* m_listWidget = nullptr;
  QLabel* m_previewLabel = nullptr;
  QToolButton* m_filterAllBtn = nullptr;
  QToolButton* m_filterQuickFixBtn = nullptr;
  QToolButton* m_filterRefactorBtn = nullptr;
  std::optional<core::LspCodeActionCategory> m_categoryFilter{};
  bool m_appFilterInstalled = false;
};

}  // namespace gridlock::ui
