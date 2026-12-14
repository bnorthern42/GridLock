/**
 * @file MainWindowDocksPanelsMenu.cpp
 * @brief Unified 3-column `View -> Docks & Panels` grid menu with depressed/bold active state,
 *        per-tab bottom workspace show/hide, and Suckless ZEN Editing Mode snapshot/restore.
 */

#include "MainWindow.hpp"

#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../utils/DockPanelIcons.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/DocksAndPanelsGridWidget.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../../include/gridlock/plugin_api.h"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QWidgetAction>

#include <functional>
#include <utility>

namespace gridlock::ui {

namespace {

constexpr const char* kIconKindProp = "gl_panel_icon_kind";
constexpr const char* kDockShownProp = "gl_dock_shown";

bool isDockEffectivelyVisible(const QDockWidget* dock) {
  if (!dock || dock->isHidden()) return false;
  const QVariant tracked = dock->property(kDockShownProp);
  return tracked.isValid() ? tracked.toBool() : dock->isVisible();
}

}  // namespace

void MainWindow::selectBottomToolGroup(const QString& groupName) {
  if (!m_bottomTabs || m_syncingBottomToolGroup) return;
  QString resolvedGroup;
  for (const QString& g : bottomToolGroups()) {
    if (g.compare(groupName.trimmed(), Qt::CaseInsensitive) == 0) { resolvedGroup = g; break; }
  }
  if (resolvedGroup.isEmpty()) return;

  m_syncingBottomToolGroup = true;
  m_activeBottomToolGroup = resolvedGroup;

  for (auto it = m_bottomRailButtons.cbegin(); it != m_bottomRailButtons.cend(); ++it) {
    if (it.value()) it.value()->setChecked(it.key() == resolvedGroup);
  }

  int firstTabInGroup = -1;
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    const QString objName = effectiveTabObjectName(m_bottomTabs->widget(i));
    const bool match = (bottomToolGroupForTabIndex(i) == resolvedGroup) &&
                       !m_hiddenBottomTabs.contains(objName);
    m_bottomTabs->setTabVisible(i, match);
    if (match && firstTabInGroup < 0) firstTabInGroup = i;
  }
  const int curIdx = m_bottomTabs->currentIndex();
  if (firstTabInGroup >= 0 &&
      (bottomToolGroupForTabIndex(curIdx) != resolvedGroup || !m_bottomTabs->isTabVisible(curIdx))) {
    m_bottomTabs->setCurrentIndex(firstTabInGroup);
  }
  m_syncingBottomToolGroup = false;
}

void MainWindow::activateBottomTab(QWidget* page) {
  if (!m_bottomTabs || !page) return;
  int idx = m_bottomTabs->indexOf(page);
  if (idx < 0) return;
  page = materializeBottomTabAt(idx);
  if (!page) return;
  idx = m_bottomTabs->indexOf(page);
  if (idx < 0) return;
  if (auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
    bottomContainer->show();
  }
  if (auto* mainVertSplitter = findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
      mainVertSplitter && mainVertSplitter->count() >= 2) {
    const QList<int> sizes = mainVertSplitter->sizes();
    const int bottomH = sizes.value(1);
    if (bottomH < 180) {
      const int totalH = (std::max)(mainVertSplitter->height(), sizes.value(0) + bottomH);
      const int targetBottom = (std::max)(260, totalH * 32 / 100);
      const int targetTop = (std::max)(240, totalH - targetBottom);
      mainVertSplitter->setSizes({targetTop, targetBottom});
    }
  }
  const QString targetObj = effectiveTabObjectName(page);
  if (!targetObj.isEmpty()) m_hiddenBottomTabs.remove(targetObj);
  const QString grp = bottomToolGroupForTabIndex(idx);
  if (!grp.isEmpty()) selectBottomToolGroup(grp);
  m_bottomTabs->setTabVisible(idx, true);
  m_bottomTabs->setCurrentWidget(page);
  syncViewMenuCheckStates();
}

void MainWindow::setOpenMpInspectorDockVisible(bool visible) {
  setBottomTabVisibleByName(QStringLiteral("OpenMpInspectorWidget"), QStringLiteral("Threading"), visible);
  QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("MainWindow/OpenMpInspectorVisible"), visible);
  syncViewMenuCheckStates();
}

bool MainWindow::isBottomTabCurrentlyShown(const QString& targetObjName) const {
  auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
  if (targetObjName.isEmpty() || !m_bottomTabs || !bottomContainer || bottomContainer->isHidden()) {
    return false;
  }
  if (m_hiddenBottomTabs.contains(targetObjName)) {
    return false;
  }
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    if (effectiveTabObjectName(m_bottomTabs->widget(i)) == targetObjName) {
      return m_bottomTabs->isTabVisible(i);
    }
  }
  return false;
}

void MainWindow::setBottomTabVisibleByName(const QString& targetObjName,
                                           const QString& group,
                                           bool visible) {
  auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
  if (targetObjName.isEmpty() || !m_bottomTabs) return;

  if (visible) {
    m_hiddenBottomTabs.remove(targetObjName);
    QWidget* page = materializeBottomTabByName(targetObjName);
    if (!page) {
      for (int i = 0; i < m_bottomTabs->count(); ++i) {
        if (effectiveTabObjectName(m_bottomTabs->widget(i)) == targetObjName) {
          page = m_bottomTabs->widget(i);
          break;
        }
      }
    }
    if (bottomContainer) bottomContainer->setVisible(true);
    if (!group.isEmpty()) selectBottomToolGroup(group);
    if (page) {
      activateBottomTab(page);
    }
    syncViewMenuCheckStates();
    return;
  }

  // Hide ONLY this single bottom tab; keep bottom workspace open while any other tab remains open.
  m_hiddenBottomTabs.insert(targetObjName);
  int hiddenIdx = -1;
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    if (effectiveTabObjectName(m_bottomTabs->widget(i)) == targetObjName) {
      hiddenIdx = i;
      m_bottomTabs->setTabVisible(i, false);
      break;
    }
  }

  // 1. Prefer an adjacent already-visible tab in the current bottom rail group.
  int fallbackIdx = -1;
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    if (i != hiddenIdx && m_bottomTabs->isTabVisible(i)) {
      fallbackIdx = i;
      break;
    }
  }
  if (fallbackIdx >= 0) {
    m_bottomTabs->setCurrentIndex(fallbackIdx);
    syncViewMenuCheckStates();
    return;
  }

  // 2. Otherwise switch to any remaining non-hidden tab in another rail group.
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    const QString obj = effectiveTabObjectName(m_bottomTabs->widget(i));
    if (!obj.isEmpty() && !m_hiddenBottomTabs.contains(obj)) {
      const QString otherGrp = bottomToolGroupForTabIndex(i);
      if (!otherGrp.isEmpty()) selectBottomToolGroup(otherGrp);
      m_bottomTabs->setTabVisible(i, true);
      m_bottomTabs->setCurrentIndex(i);
      syncViewMenuCheckStates();
      return;
    }
  }

  // 3. Only collapse the outer bottom workspace container when zero bottom tabs remain open.
  if (bottomContainer) bottomContainer->setVisible(false);
  syncViewMenuCheckStates();
}

void MainWindow::syncViewMenuCheckStates() {
  if (m_isShuttingDown || m_isClosing) return;
  for (auto it = m_viewMenuCheckBindings.begin(); it != m_viewMenuCheckBindings.end();) {
    if (!it->action) {
      it = m_viewMenuCheckBindings.erase(it);
      continue;
    }
    if (it->isChecked) {
      const bool nowChecked = it->isChecked();
      const QSignalBlocker blocker(it->action.data());
      it->action->setChecked(nowChecked);
    }
    ++it;
  }
  if (auto* grid = qobject_cast<DocksAndPanelsGridWidget*>(m_docksAndPanelsGrid.data())) {
    grid->syncStatesAndTheme();
  }
  if (m_toggleDisassemblySplitAction) {
    const QSignalBlocker blocker(m_toggleDisassemblySplitAction);
    m_toggleDisassemblySplitAction->setChecked(m_disassemblySplitPinned);
  }
  if (m_zenModeAction) {
    const QSignalBlocker blocker(m_zenModeAction);
    m_zenModeAction->setChecked(m_zenModeActive);
  }
}

void MainWindow::showActiveSessionPanels() {
  m_hiddenBottomTabs.clear();
  const bool multiRank = (m_coordinator && m_coordinator->processCount() > 1) ||
                         (configuredRankCount() > 1);
  if (auto* varsDock = findChild<QDockWidget*>(QStringLiteral("VariablesDock"))) {
    varsDock->setVisible(true);
    varsDock->raise();
  }
  if (auto* csDock = findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
    csDock->setVisible(true);
    csDock->raise();
  }
  if (auto* bpDock = findChild<QDockWidget*>(QStringLiteral("BreakpointsDock"))) {
    bpDock->setVisible(true);
  }
  if (auto* rackDock = findChild<QDockWidget*>(QStringLiteral("ServerRackDock"))) {
    rackDock->setVisible(multiRank);
  }
  if (auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) {
    bottomContainer->setVisible(true);
  }
  if (multiRank) {
    if (auto* mpi = ensureMpiDiagnosticsWidget()) {
      selectBottomToolGroup(QStringLiteral("MPI"));
      activateBottomTab(mpi);
    }
  } else if (auto* gdb = ensureGdbConsoleWidget()) {
    selectBottomToolGroup(QStringLiteral("Debug"));
    activateBottomTab(gdb);
  }
  syncViewMenuCheckStates();
}

void MainWindow::populateDocksAndPanelsMenu(QMenu* docksMenu) {
  if (!docksMenu) return;
  docksMenu->clear();
  for (QAction* oldAct : docksMenu->findChildren<QAction*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (oldAct && oldAct != docksMenu->menuAction() && oldAct->property("gl_panel_grid_action").toBool()) {
      delete oldAct;
    }
  }
  docksMenu->setTitle(tr("&Docks && Panels"));
  docksMenu->setObjectName(QStringLiteral("menuViewDocks"));
  docksMenu->setToolTipsVisible(true);
  m_docksAndPanelsGrid.clear();

  connect(docksMenu, &QMenu::aboutToShow, this, &MainWindow::syncViewMenuCheckStates, Qt::UniqueConnection);

  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QColor iconColor(pal.textHex);

  auto makeToggleSpec = [&](const QString& objName, const QString& label, const char* iconKind,
                            const QString& tip, std::function<bool()> isCheckedFn,
                            std::function<void(bool)> onToggleFn) -> DocksAndPanelsGridWidget::PanelItemSpec {
    const bool initialChecked = isCheckedFn ? isCheckedFn() : false;
    auto* act = new QAction(makeDockPanelIcon(QString::fromLatin1(iconKind), iconColor), label, docksMenu);
    act->setObjectName(objName);
    act->setCheckable(true);
    act->setChecked(initialChecked);
    act->setProperty(kIconKindProp, QString::fromLatin1(iconKind));
    act->setProperty("gl_panel_grid_action", true);
    act->setToolTip(tip);
    addAction(act);
    connect(act, &QAction::triggered, this, [this, onToggleFn = std::move(onToggleFn)](bool checked) {
      if (onToggleFn) onToggleFn(checked);
      syncViewMenuCheckStates();
    });
    m_viewMenuCheckBindings.append({QPointer<QAction>(act), std::move(isCheckedFn)});
    return DocksAndPanelsGridWidget::PanelItemSpec{objName, label, QString::fromLatin1(iconKind), tip,
                                                   QPointer<QAction>(act)};
  };

  auto appendDockSpec = [&](QVector<DocksAndPanelsGridWidget::PanelItemSpec>& col,
                            const QString& dockObjName, const QString& label, const char* iconKind,
                            const QString& tip) {
    QDockWidget* dock = findChild<QDockWidget*>(dockObjName);
    if (!dock) return;
    dock->setWindowIcon(makeDockPanelIcon(QString::fromLatin1(iconKind), iconColor));
    if (QAction* rawAct = dock->toggleViewAction()) {
      rawAct->setProperty(kIconKindProp, QString::fromLatin1(iconKind));
    }
    const QPointer<QDockWidget> dockGuard(dock);
    if (!dock->property("gl_dock_vis_tracked").toBool()) {
      dock->setProperty("gl_dock_vis_tracked", true);
      dock->setProperty(kDockShownProp, !dock->isHidden());
      connect(dock, &QDockWidget::visibilityChanged, this, [this, dockGuard](bool visible) {
        if (dockGuard) dockGuard->setProperty(kDockShownProp, visible);
        syncViewMenuCheckStates();
      });
    }
    col.append(makeToggleSpec(
        QStringLiteral("actionDockToggle_") + dockObjName, label, iconKind, tip,
        [dockGuard]() { return isDockEffectivelyVisible(dockGuard.data()); },
        [dockGuard](bool on) {
          if (!dockGuard) return;
          dockGuard->setVisible(on);
          if (on) dockGuard->raise();
          dockGuard->setProperty(kDockShownProp, on);
        }));
  };

  // --- Column 1: Core & Side Docks ---
  QVector<DocksAndPanelsGridWidget::PanelItemSpec> col1;
  appendDockSpec(col1, QStringLiteral("ProjectExplorerDock"), tr("Project / Files"), "project_files",
                 tr("Toggle the Project & Workspace File Explorer dock"));
  appendDockSpec(col1, QStringLiteral("VariablesDock"), tr("Variables"), "variables",
                 tr("Toggle the Locals, OpenMP unpacked variables, and DWARF Variables dock"));
  appendDockSpec(col1, QStringLiteral("WatchExpressionsDock"), tr("Watch"), "watch",
                 tr("Toggle the Watch Expressions dock"));
  appendDockSpec(col1, QStringLiteral("CallStackDock"), tr("Call Stack"), "call_stack",
                 tr("Toggle the Single / Merged Parallel Call Stack dock"));
  appendDockSpec(col1, QStringLiteral("BreakpointsDock"), tr("Breakpoints"), "breakpoints",
                 tr("Toggle the Line, Conditional, and Symbolic Breakpoints dock"));
  appendDockSpec(col1, QStringLiteral("SymbolsDock"), tr("Symbols"), "symbols",
                 tr("Toggle the ELF Symbols & Strings dock"));
  appendDockSpec(col1, QStringLiteral("ServerRackDock"), tr("Server Rack"), "server_rack",
                 tr("Toggle the MPI Server Rack rank blade & Cartesian topology dock"));

  // --- Column 2: Code, Memory & Low-Level ---
  QVector<DocksAndPanelsGridWidget::PanelItemSpec> col2;
  col2.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleDisassemblyCfg"), tr("Disassembly / CFG"), "disassembly_cfg",
      tr("Toggle the Disassembly & Control Flow Graph split pane"),
      [this]() { return m_disassemblyView && !m_disassemblyView->isHidden(); },
      [this](bool on) { setDisassemblySplitVisible(on); }));
  appendDockSpec(col2, QStringLiteral("RegisterViewDock"), tr("Registers & SIMD"), "registers_simd",
                 tr("Toggle the CPU Registers, FP Traps & AVX/NEON SIMD Vector dock"));
  col2.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleMemoryView"), tr("Memory View"), "memory_view",
      tr("Show or hide the Hex Memory View & Rank Diff tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("MemViewDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("MemViewDock"), QStringLiteral("Debug"), on); }));
  col2.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleGdbConsole"), tr("GDB / LLDB Console"), "gdb_console",
      tr("Show or hide the interactive GDB / LLDB multi-rank console tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("GdbConsoleWidget")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("GdbConsoleWidget"), QStringLiteral("Debug"), on); }));
  col2.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleEvaluator"), tr("Evaluator"), "variables",
      tr("Show or hide the Multi-Rank Expression Evaluator tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("ExpressionEvaluatorDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("ExpressionEvaluatorDock"), QStringLiteral("Debug"), on); }));
  col2.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleDifferentialGrid"), tr("Differential Grid"), "differential_grid",
      tr("Show or hide the cross-rank Differential Grid in the Watch dock"),
      [this]() { return isDockEffectivelyVisible(findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))); },
      [this](bool on) {
        if (auto* d = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))) {
          d->setVisible(on);
          if (on) d->raise();
          d->setProperty(kDockShownProp, on);
        }
      }));

  // --- Column 3: Runtimes & Output ---
  QVector<DocksAndPanelsGridWidget::PanelItemSpec> col3;
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleMpiDiagnostics"), tr("MPI Diagnostics"), "mpi_diagnostics",
      tr("Show or hide the MPI Deadlock Analyzer & RMA Audit tab"),
      [this]() {
        return isBottomTabCurrentlyShown(QStringLiteral("MpiDiagnosticsWidget")) &&
               (!m_mpiDiagnosticsWidget ||
                m_mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::DeadlockAnalyzer);
      },
      [this](bool on) {
        if (on) {
          if (auto* mpi = ensureMpiDiagnosticsWidget()) {
            mpi->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::DeadlockAnalyzer);
          }
        }
        setBottomTabVisibleByName(QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI"), on);
      }));
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleMpiMessageQueue"), tr("MPI Message Queue"), "mpi_message_queue",
      tr("Show or hide the MPI Message Queue & Derived Datatype Preview"),
      [this]() {
        return m_mpiDiagnosticsWidget && isBottomTabCurrentlyShown(QStringLiteral("MpiDiagnosticsWidget")) &&
               m_mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues;
      },
      [this](bool on) {
        if (on) {
          if (auto* mpi = ensureMpiDiagnosticsWidget()) {
            mpi->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues);
          }
        }
        setBottomTabVisibleByName(QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI"), on);
      }));
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleCollectiveAlignment"), tr("Collective Alignment"), "collective_alignment",
      tr("Show or hide the MPI Collective Alignment Matrix & Semantic Validator"),
      [this]() {
        return m_mpiDiagnosticsWidget && isBottomTabCurrentlyShown(QStringLiteral("MpiDiagnosticsWidget")) &&
               m_mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment;
      },
      [this](bool on) {
        if (on) {
          if (auto* mpi = ensureMpiDiagnosticsWidget()) {
            mpi->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment);
          }
        }
        setBottomTabVisibleByName(QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI"), on);
      }));
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleOpenMpInspector"), tr("OpenMP Inspector"), "openmp_inspector",
      tr("Show or hide the OpenMP Teams & Barriers, Tasks & DAG, ICV Scopes, and CPU/NUMA Inspector"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("OpenMpInspectorWidget")); },
      [this](bool on) { setOpenMpInspectorDockVisible(on); }));
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelTogglePackageManager"), tr("Package Manager"), "project_files",
      tr("Show or hide the Spack / HPC Package Manager tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("HpcConsoleDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("HpcConsoleDock"), QStringLiteral("Docs"), on); }));
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleBuildOutput"), tr("Build Output"), "build_output",
      tr("Show or hide the Build Output & Compiler Diagnostics tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("BuildDiagnosticsDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("BuildDiagnosticsDock"), QStringLiteral("Debug"), on); }));
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleProgramOutput"), tr("Program Output"), "program_output",
      tr("Show or hide the target Program Output console tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("ProgramOutputDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("ProgramOutputDock"), QStringLiteral("Debug"), on); }));
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleFindInFiles"), tr("Find in Files"), "find_in_files",
      tr("Show or hide the workspace Find & Replace in Files tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("FindInFilesDock")); },
      [this](bool on) { setBottomTabVisibleByName(QStringLiteral("FindInFilesDock"), QStringLiteral("Debug"), on); }));
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleTerminal"), tr("Terminal"), "terminal",
      tr("Show or hide the interactive PTY shell Terminal tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("TerminalDock")); },
      [this](bool on) {
        setBottomTabVisibleByName(QStringLiteral("TerminalDock"), QStringLiteral("Terminal"), on);
        if (on) {
          if (TerminalDockWidget* term = ensureTerminalDock()) term->ensureShellStarted();
        }
      }));
  col3.append(makeToggleSpec(
      QStringLiteral("actionPanelToggleReferenceManual"), tr("Reference Manual"), "reference_manual",
      tr("Show or hide the offline Reference Manual & Docset viewer tab"),
      [this]() { return isBottomTabCurrentlyShown(QStringLiteral("ReferenceManualWidget")); },
      [this](bool on) {
        setBottomTabVisibleByName(QStringLiteral("ReferenceManualWidget"), QStringLiteral("Docs"), on);
        if (on) {
          if (ReferenceManualWidget* ref = ensureReferenceManualWidget()) ref->ensureDocsetsInitialized();
        }
      }));

  // --- Footer Actions ---
  auto* showActiveAct = new QAction(makeDockPanelIcon(u"active_panels", iconColor),
                                    tr("Show Active Session Panels"), docksMenu);
  showActiveAct->setObjectName(QStringLiteral("actionShowActiveSessionPanels"));
  showActiveAct->setProperty("gl_panel_grid_action", true);
  showActiveAct->setToolTip(tr("Reveal the core panels relevant to the current single-rank or MPI session"));
  addAction(showActiveAct);
  connect(showActiveAct, &QAction::triggered, this, &MainWindow::showActiveSessionPanels);

  auto* resetAct = new QAction(makeDockPanelIcon(u"reset_layout", iconColor),
                               tr("Reset Default Layout"), docksMenu);
  resetAct->setObjectName(QStringLiteral("actionDocksResetDefaultLayout"));
  resetAct->setProperty("gl_panel_grid_action", true);
  resetAct->setToolTip(tr("Restore default dock placement and hide optional runtime panels"));
  addAction(resetAct);
  connect(resetAct, &QAction::triggered, this, &MainWindow::resetDefaultWindowLayout);

  auto* gridWidget = new DocksAndPanelsGridWidget(docksMenu);
  gridWidget->addColumn(tr("Core & Side Docks"), col1);
  gridWidget->addColumn(tr("Code, Memory & Low-Level"), col2);
  gridWidget->addColumn(tr("Runtimes & Output"), col3);
  gridWidget->setFooterActions(showActiveAct, resetAct);

  auto* widgetAction = new QWidgetAction(docksMenu);
  widgetAction->setObjectName(QStringLiteral("actionDocksAndPanelsGrid"));
  widgetAction->setDefaultWidget(gridWidget);
  docksMenu->addAction(widgetAction);
  m_docksAndPanelsGrid = gridWidget;

  syncViewMenuCheckStates();
}

void MainWindow::refreshDockPanelMenuIcons() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QColor iconColor(pal.textHex);
  if (auto* grid = qobject_cast<DocksAndPanelsGridWidget*>(m_docksAndPanelsGrid.data())) {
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

void MainWindow::setZenMode(bool enabled) {
  if (enabled == m_zenModeActive) return;

  if (enabled) {
    // Snapshot complete window chrome and dock state before stripping chrome.
    m_zenSavedWindowState = saveState();
    m_zenSavedToolbarVisibility.clear();
    const QList<QToolBar*> toolbars = findChildren<QToolBar*>();
    for (QToolBar* tb : toolbars) {
      if (!tb) continue;
      const QString key = tb->objectName().isEmpty()
                              ? QStringLiteral("toolbar_%1").arg(reinterpret_cast<quintptr>(tb), 0, 16)
                              : tb->objectName();
      m_zenSavedToolbarVisibility.insert(key, !tb->isHidden());
      tb->setVisible(false);
    }
    m_zenSavedMenuBarVisible = (menuBar() != nullptr) ? !menuBar()->isHidden() : true;
    m_zenSavedStatusBarVisible = (statusBar() != nullptr) ? !statusBar()->isHidden() : true;

    const QList<QDockWidget*> docks = findChildren<QDockWidget*>();
    for (QDockWidget* dock : docks) {
      if (dock) dock->setVisible(false);
    }
    if (menuBar()) menuBar()->setVisible(false);
    if (statusBar()) statusBar()->setVisible(false);

    m_zenModeActive = true;
    if (m_zenModeAction) {
      const QSignalBlocker blocker(m_zenModeAction);
      m_zenModeAction->setChecked(true);
    }
    if (SourceCodeView* sv = getSourceCodeView()) {
      sv->setFocus(Qt::OtherFocusReason);
    }
  } else {
    m_zenModeActive = false;
    if (menuBar()) menuBar()->setVisible(m_zenSavedMenuBarVisible);
    if (statusBar()) statusBar()->setVisible(m_zenSavedStatusBarVisible);
    if (!m_zenSavedWindowState.isEmpty()) {
      (void)restoreState(m_zenSavedWindowState);
    }
    const QList<QToolBar*> toolbars = findChildren<QToolBar*>();
    for (QToolBar* tb : toolbars) {
      if (!tb) continue;
      const QString key = tb->objectName().isEmpty()
                              ? QStringLiteral("toolbar_%1").arg(reinterpret_cast<quintptr>(tb), 0, 16)
                              : tb->objectName();
      if (m_zenSavedToolbarVisibility.contains(key)) {
        tb->setVisible(m_zenSavedToolbarVisibility.value(key));
      }
    }
    m_zenSavedWindowState.clear();
    m_zenSavedToolbarVisibility.clear();
    if (m_zenModeAction) {
      const QSignalBlocker blocker(m_zenModeAction);
      m_zenModeAction->setChecked(false);
    }
    syncViewMenuCheckStates();
    if (QWidget* fw = QApplication::focusWidget(); !fw || fw->isHidden()) {
      if (SourceCodeView* sv = getSourceCodeView()) {
        sv->setFocus(Qt::OtherFocusReason);
      } else {
        setFocus(Qt::OtherFocusReason);
      }
    }
  }
}

void MainWindow::toggleZenMode() {
  setZenMode(!m_zenModeActive);
}

bool MainWindow::shouldEscapeExitZenMode() const {
  if (!m_zenModeActive) return false;
  if (QApplication::activePopupWidget() != nullptr ||
      QApplication::activeModalWidget() != nullptr) {
    return false;
  }
  // Do not hijack Escape when an inline find bar or Vim Ex command bar holds focus.
  if (QWidget* fw = QApplication::focusWidget()) {
    for (QWidget* cur = fw; cur != nullptr; cur = cur->parentWidget()) {
      const QString obj = cur->objectName();
      if (obj.contains(QLatin1String("FindBar"), Qt::CaseInsensitive) ||
          obj.contains(QLatin1String("VimEx"), Qt::CaseInsensitive) ||
          cur->inherits("gridlock::ui::InlineFindBar") ||
          cur->inherits("gridlock::ui::VimExCommandBar")) {
        return false;
      }
    }
  }
  // Do not hijack Escape when Vim modal editing is in Insert / Visual / Command sub-state.
  if (const SourceCodeView* sv = getSourceCodeView()) {
    if (sv->isVimModeEnabled() && sv->editorMode() != GRIDLOCK_KEYMAP_MODE_NORMAL) {
      return false;
    }
  }
  return true;
}

}  // namespace gridlock::ui
