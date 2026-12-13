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
  /// @brief Constructs the Breakpoints dock widget.
  explicit BreakpointsDockWidget(QWidget* parent = nullptr);
  /// @brief Default virtual destructor.
  ~BreakpointsDockWidget() override = default;

  /// @brief Replaces symbolic function breakpoints displayed in the tree.
  void setSymbolicBreakpoints(const QList<core::BreakpointConfig>& symbolic);
  /// @brief Replaces `file:line` breakpoints displayed in the tree.
  void setLineBreakpoints(const QList<core::BreakpointConfig>& lineBreakpoints);

  /// @brief Returns the symbolic function breakpoint input field.
  QLineEdit* functionInputEdit() const noexcept { return m_symbolEdit; }
  /// @brief Returns the Add breakpoint button.
  QPushButton* addFunctionButton() const noexcept { return m_addBtn; }
  /// @brief Returns the breakpoint tree widget.
  QTreeWidget* breakpointsTree() const noexcept { return m_tree; }

 public slots:
  /// @brief Re-applies active `ThemeManager` colors and font metrics.
  void reloadStyle();
  /// @brief Prompts for and installs a symbolic function breakpoint.
  void promptAddFunctionBreakpoint();
  /// @brief Prompts for and installs a source logpoint.
  void promptAddLogpoint();

 signals:
  /// @brief Emitted when a symbolic breakpoint is requested.
  void symbolicBreakpointAddRequested(const QString& symbol);
  /// @brief Emitted when a logpoint is requested at `targetOrFile:line`.
  void logpointAddRequested(const QString& targetOrFile, int line, const QString& logTemplate);
  /// @brief Emitted when a symbolic breakpoint is removed.
  void symbolicBreakpointRemoveRequested(const QString& symbol);
  /// @brief Emitted when a symbolic breakpoint is enabled or disabled.
  void symbolicBreakpointToggled(const QString& symbol, bool enabled);
  /// @brief Emitted when the user activates a `file:line` breakpoint to jump to source.
  void lineBreakpointNavigateRequested(const QString& file, int line);
  /// @brief Emitted when a `file:line` breakpoint is removed.
  void lineBreakpointRemoveRequested(const QString& file, int line);
  /// @brief Emitted when a `file:line` breakpoint is enabled or disabled.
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
