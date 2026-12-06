/**
 * @file BreakpointsDockWidget.hpp
 * @brief Breakpoints dock pane supporting file:line and symbolic pending C++ function breakpoints.
 */

#pragma once

#include "../../core/managers/ConfigManager.hpp"

#include <QLineEdit>
#include <QList>
#include <QPushButton>
#include <QTreeWidget>
#include <QWidget>

namespace gridlock::ui {

/**
 * @class BreakpointsDockWidget
 * @brief Displays active line and symbolic function breakpoints with inline add/toggle/remove controls.
 */
class BreakpointsDockWidget : public QWidget {
  Q_OBJECT

 public:
  explicit BreakpointsDockWidget(QWidget* parent = nullptr);
  ~BreakpointsDockWidget() override = default;

  void setSymbolicBreakpoints(const QList<core::BreakpointConfig>& symbolic);
  void setLineBreakpoints(const QList<core::BreakpointConfig>& lineBreakpoints);

  QLineEdit* functionInputEdit() const noexcept { return m_symbolEdit; }
  QPushButton* addFunctionButton() const noexcept { return m_addBtn; }
  QTreeWidget* breakpointsTree() const noexcept { return m_tree; }

 public slots:
  void reloadStyle();
  void promptAddFunctionBreakpoint();
  void promptAddLogpoint();

 signals:
  void symbolicBreakpointAddRequested(const QString& symbol);
  void logpointAddRequested(const QString& targetOrFile, int line, const QString& logTemplate);
  void symbolicBreakpointRemoveRequested(const QString& symbol);
  void symbolicBreakpointToggled(const QString& symbol, bool enabled);
  void lineBreakpointNavigateRequested(const QString& file, int line);
  void lineBreakpointRemoveRequested(const QString& file, int line);
  void lineBreakpointToggled(const QString& file, int line, bool enabled);

 private:
  void rebuildTree();
  void submitSymbolInput();
  void showContextMenu(const QPoint& pos);

  QLineEdit* m_symbolEdit = nullptr;
  QPushButton* m_addBtn = nullptr;
  QTreeWidget* m_tree = nullptr;
  QList<core::BreakpointConfig> m_symbolic;
  QList<core::BreakpointConfig> m_lineBps;
  bool m_rebuilding = false;
};

}  // namespace gridlock::ui
