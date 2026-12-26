/**
 * @file MainWindowDocksPanelsMenu.cpp
 * @brief Unified 3-column `View -> Docks & Panels` grid menu registration, population,
 *        check-state synchronization, and theme-aware icon refresh for `MainWindow`.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include "../../core/managers/ThemeManager.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../utils/DockPanelIcons.hpp"
#include "../widgets/DocksAndPanelsGridWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"

#include <QAction>
#include <QDockWidget>
#include <QPointer>
#include <QSignalBlocker>

#include <algorithm>
#include <functional>
#include <utility>

namespace gridlock::ui {

namespace {

constexpr const char* kIconKindProp = "gl_panel_icon_kind";
constexpr const char* kPanelColumnProp = "gl_panel_column";
constexpr const char* kPanelGridActionProp = "gl_panel_grid_action";

}  // namespace

void MainWindow::syncViewMenuCheckStates() {
  if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
  for (auto it = m_state->chrome.viewMenuCheckBindings.begin(); it != m_state->chrome.viewMenuCheckBindings.end();) {
    if (!it->action) {
      it = m_state->chrome.viewMenuCheckBindings.erase(it);
      continue;
    }
    if (it->isChecked) {
      const bool nowChecked = it->isChecked();
      const QSignalBlocker blocker(it->action.data());
      it->action->setChecked(nowChecked);
    }
    ++it;
  }
  if (auto* grid = qobject_cast<DocksAndPanelsGridWidget*>(m_state->zen.docksAndPanelsGrid.data())) {
    grid->syncStatesAndTheme();
  }
  if (m_state->chrome.toggleDisassemblySplitAction) {
    const QSignalBlocker blocker(m_state->chrome.toggleDisassemblySplitAction);
    m_state->chrome.toggleDisassemblySplitAction->setChecked(m_state->zen.disassemblySplitPinned);
  }
  if (m_state->chrome.zenModeAction) {
    const QSignalBlocker blocker(m_state->chrome.zenModeAction);
    m_state->chrome.zenModeAction->setChecked(m_state->zen.zenModeActive);
  }
}

void MainWindow::registerDocksAndPanelsActions() {
  for (QAction* oldAct : findChildren<QAction*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (oldAct && oldAct->property(kPanelGridActionProp).toBool()) {
      removeAction(oldAct);
      delete oldAct;
    }
  }
  m_state->chrome.viewMenuCheckBindings.erase(
      std::remove_if(m_state->chrome.viewMenuCheckBindings.begin(), m_state->chrome.viewMenuCheckBindings.end(),
                     [](const ViewMenuCheckBinding& b) { return b.action.isNull(); }),
      m_state->chrome.viewMenuCheckBindings.end());

  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QColor iconColor(pal.textHex);

  auto registerToggle = [&](int colIdx, const QString& objName, const QString& label,
                            const char* iconKind, const QString& tip,
                            std::function<bool()> isCheckedFn,
                            std::function<void(bool)> onToggleFn) {
    const bool initialChecked = isCheckedFn ? isCheckedFn() : false;
    auto* act = new QAction(makeDockPanelIcon(QString::fromLatin1(iconKind), iconColor), label, this);
    act->setObjectName(objName);
    act->setCheckable(true);
    act->setChecked(initialChecked);
    act->setProperty(kIconKindProp, QString::fromLatin1(iconKind));
    act->setProperty(kPanelColumnProp, colIdx);
    act->setProperty(kPanelGridActionProp, true);
    act->setToolTip(tip);
    addAction(act);
    connect(act, &QAction::triggered, this, [this, onToggleFn = std::move(onToggleFn)](bool checked) {
      if (onToggleFn) onToggleFn(checked);
      syncViewMenuCheckStates();
    });
    m_state->chrome.viewMenuCheckBindings.append({QPointer<QAction>(act), std::move(isCheckedFn)});
  };

  auto registerDock = [&](int colIdx, const QString& dockObjName, const QString& label,
                          const char* iconKind, const QString& tip) {
    QDockWidget* dock = findChild<QDockWidget*>(dockObjName);
    if (!dock) return;
    dock->setWindowIcon(makeDockPanelIcon(QString::fromLatin1(iconKind), iconColor));
    if (QAction* rawAct = dock->toggleViewAction()) {
      rawAct->setProperty(kIconKindProp, QString::fromLatin1(iconKind));
    }
    const QPointer<QDockWidget> dockGuard(dock);
    if (!dock->property("gl_dock_vis_tracked").toBool()) {
      dock->setProperty("gl_dock_vis_tracked", true);
      connect(dock, &QDockWidget::visibilityChanged, this, [this](bool) {
        syncViewMenuCheckStates();
      });
    }
    registerToggle(
        colIdx, QStringLiteral("actionDockToggle_") + dockObjName, label, iconKind, tip,
        [this, dockGuard]() { return isDockTrulyVisible(dockGuard.data()); },
        [dockGuard](bool on) {
          if (!dockGuard) return;
          dockGuard->setVisible(on);
          if (on) dockGuard->raise();
        });
  };

  // --- Column 1 (index 0): Core & Side Docks ---
  registerDock(0, QStringLiteral("ProjectExplorerDock"), tr("Project / Files"), "project_files",
               tr("Toggle the Project & Workspace File Explorer dock"));
  registerDock(0, QStringLiteral("VariablesDock"), tr("Variables"), "variables",
               tr("Toggle the Locals, OpenMP unpacked variables, and DWARF Variables dock"));
  registerDock(0, QStringLiteral("WatchExpressionsDock"), tr("Watch"), "watch",
               tr("Toggle the Watch Expressions dock"));
  registerDock(0, QStringLiteral("CallStackDock"), tr("Call Stack"), "call_stack",
               tr("Toggle the Single / Merged Parallel Call Stack dock"));
  registerDock(0, QStringLiteral("BreakpointsDock"), tr("Breakpoints"), "breakpoints",
               tr("Toggle the Line, Conditional, and Symbolic Breakpoints dock"));
  registerDock(0, QStringLiteral("SymbolsDock"), tr("Symbols"), "symbols",
               tr("Toggle the ELF Symbols & Strings dock"));
  registerToggle(
      0, QStringLiteral("actionPanelToggleHierarchyDock"), tr("Call & Type Hierarchy"), "symbols",
      tr("Toggle the LSP Call Hierarchy & Type Hierarchy dock"),
      [this]() { return isDockTrulyVisible(m_state->chrome.hierarchyDock); },
      [this](bool on) {
        if (on) {
          (void)m_state->lazyRegistry->ensureHierarchyExplorerWidget();
          if (QDockWidget* d = m_state->chrome.hierarchyDock) {
            d->setVisible(true);
            d->raise();
          }
        } else if (m_state->chrome.hierarchyDock) {
          m_state->chrome.hierarchyDock->setVisible(false);
        }
      });
  registerDock(0, QStringLiteral("ServerRackDock"), tr("Server Rack"), "server_rack",
               tr("Toggle the MPI Server Rack rank blade & Cartesian topology dock"));

  // --- Column 2 (index 1): Code, Memory & Low-Level ---
  registerToggle(
      1, QStringLiteral("actionPanelToggleDisassemblyCfg"), tr("Disassembly / CFG"), "disassembly_cfg",
      tr("Toggle the Disassembly & Control Flow Graph split pane"),
      [this]() { return isDisassemblyPanelTrulyVisible(); },
      [this](bool on) {
        if (on) {
          setDisassemblySplitVisible(true);
        } else {
          if (m_state->zen.disassemblySplitPinned) setDisassemblySplitVisible(false);
          if (m_state->zen.editorViewMode != EditorViewMode::SourceOnly) setEditorViewMode(EditorViewMode::SourceOnly);
        }
      });
  registerDock(1, QStringLiteral("RegisterViewDock"), tr("Registers & SIMD"), "registers_simd",
               tr("Toggle the CPU Registers, FP Traps & AVX/NEON SIMD Vector dock"));
  registerToggle(
      1, QStringLiteral("actionPanelToggleMemoryView"), tr("Memory View"), "memory_view",
      tr("Show or hide the Hex Memory View & Rank Diff tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("MemViewDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("MemViewDock"), QStringLiteral("Debug"), on); });
  registerToggle(
      1, QStringLiteral("actionPanelToggleGdbConsole"), tr("GDB / LLDB Console"), "gdb_console",
      tr("Show or hide the interactive GDB / LLDB multi-rank console tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("GdbConsoleWidget")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("GdbConsoleWidget"), QStringLiteral("Debug"), on); });
  registerToggle(
      1, QStringLiteral("actionPanelToggleEvaluator"), tr("Evaluator"), "variables",
      tr("Show or hide the Multi-Rank Expression Evaluator tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("ExpressionEvaluatorDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("ExpressionEvaluatorDock"), QStringLiteral("Debug"), on); });
  registerToggle(
      1, QStringLiteral("actionPanelToggleDifferentialGrid"), tr("Differential Grid"), "differential_grid",
      tr("Show or hide the cross-rank Differential Grid in the Watch dock"),
      [this]() { return isDockTrulyVisible(findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))); },
      [this](bool on) {
        if (auto* d = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))) {
          d->setVisible(on);
          if (on) d->raise();
        }
      });

  // --- Column 3 (index 2): Runtimes & Output ---
  registerToggle(
      2, QStringLiteral("actionPanelToggleMpiDiagnostics"), tr("MPI Diagnostics"), "mpi_diagnostics",
      tr("Show or hide the MPI Deadlock Analyzer & RMA Audit tab"),
      [this]() {
        return isBottomTabCurrentlyShown(QStringLiteral("MpiDiagnosticsWidget")) &&
               (!m_state->chrome.mpiDiagnosticsWidget ||
                m_state->chrome.mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::DeadlockAnalyzer);
      },
      [this](bool on) {
        if (on) {
          if (auto* mpi = m_state->lazyRegistry->ensureMpiDiagnosticsWidget()) {
            mpi->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::DeadlockAnalyzer);
          }
        }
        setBottomTabVisibleByName(QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI"), on);
      });
  registerToggle(
      2, QStringLiteral("actionPanelToggleMpiMessageQueue"), tr("MPI Message Queue"), "mpi_message_queue",
      tr("Show or hide the MPI Message Queue & Derived Datatype Preview"),
      [this]() {
        return m_state->chrome.mpiDiagnosticsWidget && isBottomTabCurrentlyShown(QStringLiteral("MpiDiagnosticsWidget")) &&
               m_state->chrome.mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues;
      },
      [this](bool on) {
        if (on) {
          if (auto* mpi = m_state->lazyRegistry->ensureMpiDiagnosticsWidget()) {
            mpi->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues);
          }
        }
        setBottomTabVisibleByName(QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI"), on);
      });
  registerToggle(
      2, QStringLiteral("actionPanelToggleCollectiveAlignment"), tr("Collective Alignment"), "collective_alignment",
      tr("Show or hide the MPI Collective Alignment Matrix & Semantic Validator"),
      [this]() {
        return m_state->chrome.mpiDiagnosticsWidget && isBottomTabCurrentlyShown(QStringLiteral("MpiDiagnosticsWidget")) &&
               m_state->chrome.mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment;
      },
      [this](bool on) {
        if (on) {
          if (auto* mpi = m_state->lazyRegistry->ensureMpiDiagnosticsWidget()) {
            mpi->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment);
          }
        }
        setBottomTabVisibleByName(QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI"), on);
      });
  registerToggle(
      2, QStringLiteral("actionPanelToggleOpenMpInspector"), tr("OpenMP Inspector"), "openmp_inspector",
      tr("Show or hide the OpenMP Teams & Barriers, Tasks & DAG, ICV Scopes, and CPU/NUMA Inspector"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("OpenMpInspectorWidget")); },
      [this](bool on) { setOpenMpInspectorDockVisible(on); });
  registerToggle(
      2, QStringLiteral("actionPanelToggleCaliperReport"), tr("Caliper Report"), "openmp_inspector",
      tr("Show or hide the LLNL Caliper (cali-query) performance report viewer tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("CaliperReportWidget")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("CaliperReportWidget"), QStringLiteral("MPI"), on); });
  registerToggle(
      2, QStringLiteral("actionPanelTogglePackageManager"), tr("Package Manager"), "project_files",
      tr("Show or hide the Spack / HPC Package Manager tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("HpcConsoleDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("HpcConsoleDock"), QStringLiteral("Docs"), on); });
  registerToggle(
      2, QStringLiteral("actionPanelToggleBuildOutput"), tr("Build Output"), "build_output",
      tr("Show or hide the Build Output & Compiler Diagnostics tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("BuildDiagnosticsDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("BuildDiagnosticsDock"), QStringLiteral("Build"), on); });
  registerToggle(
      2, QStringLiteral("actionPanelToggleCodeDiagnostics"), tr("Code Diagnostics"), "code_diagnostics",
      tr("Show or hide the live LSP Code Diagnostics panel"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("CodeDiagnosticsDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("CodeDiagnosticsDock"), QStringLiteral("Build"), on); });
  registerToggle(
      2, QStringLiteral("actionPanelToggleProgramOutput"), tr("Program Output"), "program_output",
      tr("Show or hide the target Program Output console tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("ProgramOutputDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("ProgramOutputDock"), QStringLiteral("Build"), on); });
  registerToggle(
      2, QStringLiteral("actionPanelToggleFindInFiles"), tr("Find in Files"), "find_in_files",
      tr("Show or hide the workspace Find & Replace in Files tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("FindInFilesDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("FindInFilesDock"), QStringLiteral("Build"), on); });
  registerToggle(
      2, QStringLiteral("actionPanelToggleTerminal"), tr("Terminal"), "terminal",
      tr("Show or hide the interactive PTY shell Terminal tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("TerminalDock")); },
      [this](bool on) {
        setBottomTabVisibleByName(QStringLiteral("TerminalDock"), QStringLiteral("Terminal"), on);
        if (on) {
          if (TerminalDockWidget* term = m_state->lazyRegistry->ensureTerminalDock()) term->ensureShellStarted();
        }
      });
  registerToggle(
      2, QStringLiteral("actionPanelToggleGit"), tr("Git"), "git",
      tr("Show or hide the Git Notes, Staging, History, Bisect, and Worktrees tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("GitDockWidget")); },
      [this](bool on) {
        setBottomTabVisibleByName(QStringLiteral("GitDockWidget"), QStringLiteral("Git"), on);
      });
  registerToggle(
      2, QStringLiteral("actionPanelToggleReferenceManual"), tr("Reference Manual"), "reference_manual",
      tr("Show or hide the offline Reference Manual & Docset viewer tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("ReferenceManualWidget")); },
      [this](bool on) {
        setBottomTabVisibleByName(QStringLiteral("ReferenceManualWidget"), QStringLiteral("Docs"), on);
        if (on) {
          if (ReferenceManualWidget* ref = m_state->lazyRegistry->ensureReferenceManualWidget()) ref->ensureDocsetsInitialized();
        }
      });

  // --- Footer Actions ---
  auto* showActiveAct = new QAction(makeDockPanelIcon(u"active_panels", iconColor),
                                    tr("Show Active Session Panels"), this);
  showActiveAct->setObjectName(QStringLiteral("actionShowActiveSessionPanels"));
  showActiveAct->setProperty(kPanelGridActionProp, true);
  showActiveAct->setProperty(kPanelColumnProp, -1);
  showActiveAct->setToolTip(tr("Reveal the core panels relevant to the current single-rank or MPI session"));
  addAction(showActiveAct);
  connect(showActiveAct, &QAction::triggered, this, &MainWindow::showActiveSessionPanels);

  auto* resetAct = new QAction(makeDockPanelIcon(u"reset_layout", iconColor),
                               tr("Reset Default Layout"), this);
  resetAct->setObjectName(QStringLiteral("actionDocksResetDefaultLayout"));
  resetAct->setProperty(kPanelGridActionProp, true);
  resetAct->setProperty(kPanelColumnProp, -1);
  resetAct->setToolTip(tr("Restore default dock placement and hide optional runtime panels"));
  addAction(resetAct);
  connect(resetAct, &QAction::triggered, this, &MainWindow::resetDefaultWindowLayout);
}

void MainWindow::populateDocksAndPanelsGrid(DocksAndPanelsGridWidget* gridWidget) {
  if (!gridWidget) return;
  if (!findChild<QAction*>(QStringLiteral("actionDockToggle_ProjectExplorerDock"), Qt::FindDirectChildrenOnly)) {
    registerDocksAndPanelsActions();
  }
  syncViewMenuCheckStates();

  QVector<DocksAndPanelsGridWidget::PanelItemSpec> cols[3];
  for (QAction* act : findChildren<QAction*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (!act || !act->property(kPanelGridActionProp).toBool()) continue;
    const int colIdx = act->property(kPanelColumnProp).toInt();
    if (colIdx < 0 || colIdx > 2) continue;
    cols[colIdx].append(DocksAndPanelsGridWidget::PanelItemSpec{
        act->objectName(),
        act->text(),
        act->property(kIconKindProp).toString(),
        act->toolTip(),
        QPointer<QAction>(act),
    });
  }

  gridWidget->addColumn(tr("Core & Side Docks"), cols[0]);
  gridWidget->addColumn(tr("Code, Memory & Low-Level"), cols[1]);
  gridWidget->addColumn(tr("Runtimes & Output"), cols[2]);
  gridWidget->setFooterActions(
      findChild<QAction*>(QStringLiteral("actionShowActiveSessionPanels"), Qt::FindDirectChildrenOnly),
      findChild<QAction*>(QStringLiteral("actionDocksResetDefaultLayout"), Qt::FindDirectChildrenOnly));
  m_state->zen.docksAndPanelsGrid = gridWidget;
  syncViewMenuCheckStates();
}

void MainWindow::refreshDockPanelMenuIcons() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QColor iconColor(pal.textHex);
  if (auto* grid = qobject_cast<DocksAndPanelsGridWidget*>(m_state->zen.docksAndPanelsGrid.data())) {
    grid->syncStatesAndTheme();
  }
  const QList<QDockWidget*> docks = findChildren<QDockWidget*>();
  for (QDockWidget* dock : docks) {
    if (!dock) continue;
    const QString kind = dock->toggleViewAction()->property(kIconKindProp).toString();
    if (!kind.isEmpty()) {
      dock->setWindowIcon(makeDockPanelIcon(kind, iconColor));
    }
  }
}

}  // namespace gridlock::ui
