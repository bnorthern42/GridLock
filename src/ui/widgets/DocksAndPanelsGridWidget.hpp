/**
 * @file DocksAndPanelsGridWidget.hpp
 * @brief Multi-column checkable icon-button grid hosted inside `View -> Docks & Panels` via `QWidgetAction`.
 */

#pragma once

#include <QAction>
#include <QPointer>
#include <QString>
#include <QToolButton>
#include <QVector>
#include <QWidget>

class QFrame;
class QGridLayout;
class QHBoxLayout;
class QLabel;

namespace gridlock::ui {

/**
 * @class DocksAndPanelsGridWidget
 * @brief Compact 3-column panel switcher for `View -> Docks & Panels` with depressed/bold active state.
 */
class DocksAndPanelsGridWidget final : public QWidget {
  Q_OBJECT

 public:
  struct PanelItemSpec {
    QString actionObjectName;
    QString label;
    QString iconKind;
    QString tooltip;
    QPointer<QAction> action;
  };

  explicit DocksAndPanelsGridWidget(QWidget* parent = nullptr);
  ~DocksAndPanelsGridWidget() override = default;

  /// @brief Appends a titled vertical category column to the multi-column grid.
  void addColumn(const QString& title, const QVector<PanelItemSpec>& items);

  /// @brief Populates the bottom utility footer (`Show Active Session Panels` / `Reset Default Layout`).
  void setFooterActions(QAction* showActiveAction, QAction* resetLayoutAction);

  /// @brief Synchronizes every button's checked state, bold weight, shaded style, and theme-tinted icon.
  void syncStatesAndTheme();

  /// @brief Returns all panel toggle buttons in grid insertion order.
  [[nodiscard]] const QVector<QToolButton*>& panelButtons() const noexcept { return m_buttons; }

  /// @brief Returns all non-null footer action buttons in insertion order.
  [[nodiscard]] QVector<QToolButton*> footerButtons() const;

  /// @brief Finds a panel toggle button by its bound `QAction` `objectName()`.
  [[nodiscard]] QToolButton* buttonForActionName(const QString& actionObjectName) const;

  /// @brief Finds a footer action button by its bound `QAction` `objectName()`.
  [[nodiscard]] QToolButton* footerButtonForActionName(const QString& actionObjectName) const;

 public slots:
  /// @brief Re-applies theme-aware scoped QSS and font-metric button heights on theme changes.
  void reloadStyle();

 private:
  struct ButtonBinding {
    QPointer<QToolButton> button;
    QPointer<QAction> action;
    QString iconKind;
    QString actionObjectName;
  };

  [[nodiscard]] int computeButtonHeight() const;
  void applyButtonVisualState(const ButtonBinding& binding) const;

  QGridLayout* m_columnsGrid = nullptr;
  QFrame* m_footerDivider = nullptr;
  QHBoxLayout* m_footerLayout = nullptr;
  QVector<QLabel*> m_columnHeaders;
  QVector<QToolButton*> m_buttons;
  QVector<ButtonBinding> m_bindings;
  QVector<QPointer<QToolButton>> m_footerButtons;
  QString m_appliedStyleSheet;
  int m_nextColumn = 0;
};

}  // namespace gridlock::ui
