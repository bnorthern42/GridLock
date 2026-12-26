/**
 * @file MainWindowLazyRegistry.hpp
 * @brief Non-QObject collaborator managing on-demand materialization of lazy docks and bottom tabs.
 */

#pragma once

#include "MainWindowFwd.hpp"

namespace gridlock::ui {

/** @brief Owns the 17 lazy widget ensure/build factories and tab/dock materialization lookups. */
class MainWindowLazyRegistry {
 public:
  MainWindowLazyRegistry(MainWindow& mw, MainWindowState& state) noexcept
      : m_mw(mw), m_state(state) {}

  [[nodiscard]] bool isDockMaterialized(const QString& dockObjectName) const;
  [[nodiscard]] bool isBottomTabMaterialized(const QString& tabObjectName) const;
  QWidget* materializeBottomTabAt(int index);
  QWidget* materializeBottomTabByName(const QString& targetObjectName);
  void bindMaterializedBottomTabHost(QWidget* created);
  void harmonizeMaterializedTabChrome(QWidget* page);
  void materializeVisibleLazyDocksAfterRestore();

  RegisterView* ensureRegisterView();
  QWidget* buildLazyRegisterView();
  SymbolsDockWidget* ensureSymbolsDockWidget();
  QWidget* buildLazySymbolsDockWidget();
  HierarchyExplorerWidget* ensureHierarchyExplorerWidget();
  ReferencesResultsWidget* ensureReferencesResultsWidget();
  ServerRackView* ensureServerRackView();
  QWidget* buildLazyServerRackContainer();
  OpenMpInspectorWidget* ensureOpenMpInspectorWidget();
  QWidget* buildLazyOpenMpInspectorWidget();
  OsThreadsView* ensureOsThreadsView();
  QWidget* buildLazyOsThreadsView();
  CaliperReportWidget* ensureCaliperReportWidget();
  QWidget* buildLazyCaliperReportWidget();
  DisassemblyView* ensureDisassemblyView();
  FindInFilesDockWidget* ensureFindInFilesDock();
  QWidget* buildLazyFindInFilesDock();
  GdbConsoleWidget* ensureGdbConsoleWidget();
  QWidget* buildLazyGdbConsoleWidget();
  MemView* ensureMemView();
  QWidget* buildLazyMemView();
  ExpressionEvaluatorWidget* ensureExpressionEvaluatorWidget();
  QWidget* buildLazyExpressionEvaluatorWidget();
  MpiDiagnosticsWidget* ensureMpiDiagnosticsWidget();
  QWidget* buildLazyMpiDiagnosticsWidget();
  SpackManager* ensureHpcConsoleWidget();
  QWidget* buildLazyHpcConsoleWidget();
  TerminalDockWidget* ensureTerminalDock();
  QWidget* buildLazyTerminalDock();
  GitDockWidget* ensureGitDockWidget();
  QWidget* buildLazyGitDockWidget();
  ReferenceManualWidget* ensureReferenceManualWidget();
  QWidget* buildLazyReferenceManualWidget();

 private:
  [[nodiscard]] QWidget* materializeAndBindBottomTab(LazyTabPlaceholder* ph);

  MainWindow& m_mw;
  MainWindowState& m_state;
};

}  // namespace gridlock::ui
