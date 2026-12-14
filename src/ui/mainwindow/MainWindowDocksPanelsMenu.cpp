/**
 * @file MainWindowDocksPanelsMenu.cpp
 * @brief ParaView-style grouped `View -> Docks & Panels` submenu with theme-tinted vector icons,
 *        user-driven `OpenMP Inspector` dock toggling (hidden by default), and active-session layout helpers.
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
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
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
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>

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

void MainWindow::setOpenMpInspectorDockVisible(bool visible) {
  auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
  if (visible) {
    if (bottomContainer) bottomContainer->setVisible(true);
    if (OpenMpInspectorWidget* omp = ensureOpenMpInspectorWidget()) {
      activateBottomTab(omp);
    }
  } else if (bottomContainer && m_bottomTabs &&
             effectiveTabObjectName(m_bottomTabs->currentWidget()) == QLatin1String("OpenMpInspectorWidget")) {
    bottomContainer->setVisible(false);
  }
  QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("MainWindow/OpenMpInspectorVisible"), visible);
  syncViewMenuCheckStates();
}

void MainWindow::syncViewMenuCheckStates() {
  if (m_isShuttingDown || m_isClosing) return;
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QColor iconColor(pal.textHex);
  const QColor accentColor(pal.accentHex);
  const QColor checkFg(pal.accentTextHex);
  const QColor borderColor(pal.borderHex);
  for (auto it = m_viewMenuCheckBindings.begin(); it != m_viewMenuCheckBindings.end();) {
    if (!it->action) {
      it = m_viewMenuCheckBindings.erase(it);
      continue;
    }
    if (it->isChecked) {
      const bool nowChecked = it->isChecked();
      const QSignalBlocker blocker(it->action.data());
      it->action->setChecked(nowChecked);
      const QString kind = it->action->property(kIconKindProp).toString();
      if (!kind.isEmpty()) {
        it->action->setIcon(makeCheckableDockPanelIcon(
            kind, /*checkable=*/true, nowChecked, iconColor, accentColor, checkFg, borderColor));
      }
    }
    ++it;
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
  docksMenu->setTitle(tr("&Docks && Panels"));
  docksMenu->setObjectName(QStringLiteral("menuViewDocks"));
  docksMenu->setToolTipsVisible(true);

  connect(docksMenu, &QMenu::aboutToShow, this, &MainWindow::syncViewMenuCheckStates, Qt::UniqueConnection);

  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QColor iconColor(pal.textHex);
  const QColor accentColor(pal.accentHex);
  const QColor checkFg(pal.accentTextHex);
  const QColor borderColor(pal.borderHex);
  docksMenu->setStyleSheet(QStringLiteral(
      "QMenu#menuViewDocks::icon:checked { background: transparent; border: none; }"
      "QMenu#menuViewDocks::indicator { width: 0px; height: 0px; }"));

  auto addCustomToggle = [&](const QString& objName, const QString& label, const char* iconKind,
                             const QString& tip, std::function<bool()> isCheckedFn,
                             std::function<void(bool)> onToggleFn) {
    const bool initialChecked = isCheckedFn ? isCheckedFn() : false;
    auto* act = new QAction(
        makeCheckableDockPanelIcon(QString::fromLatin1(iconKind), /*checkable=*/true, initialChecked,
                                   iconColor, accentColor, checkFg, borderColor),
        label, docksMenu);
    act->setObjectName(objName);
    act->setCheckable(true);
    act->setChecked(initialChecked);
    act->setProperty(kIconKindProp, QString::fromLatin1(iconKind));
    act->setToolTip(tip);
    connect(act, &QAction::triggered, this, [this, onToggleFn = std::move(onToggleFn)](bool checked) {
      if (onToggleFn) onToggleFn(checked);
      syncViewMenuCheckStates();
    });
    m_viewMenuCheckBindings.append({QPointer<QAction>(act), std::move(isCheckedFn)});
    docksMenu->addAction(act);
  };

  auto addDockAction = [&](const QString& dockObjName, const QString& label, const char* iconKind,
                           const QString& tip) {
    QDockWidget* dock = findChild<QDockWidget*>(dockObjName);
    if (!dock) return;
    const QIcon ic = makeDockPanelIcon(QString::fromLatin1(iconKind), iconColor);
    dock->setWindowIcon(ic);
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
    addCustomToggle(
        QStringLiteral("actionDockToggle_") + dockObjName, label, iconKind, tip,
        [dockGuard]() { return isDockEffectivelyVisible(dockGuard.data()); },
        [dockGuard](bool on) {
          if (!dockGuard) return;
          if (on) {
            dockGuard->setVisible(true);
            dockGuard->raise();
            dockGuard->setProperty(kDockShownProp, true);
          } else {
            dockGuard->setVisible(false);
            dockGuard->setProperty(kDockShownProp, false);
          }
        });
  };

  auto isBottomPageActiveByName = [this](const QString& targetObjName) -> bool {
    auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    if (targetObjName.isEmpty() || !m_bottomTabs || !bottomContainer || !bottomContainer->isVisible()) return false;
    return effectiveTabObjectName(m_bottomTabs->currentWidget()) == targetObjName;
  };

  auto toggleBottomPage = [this](QWidget* page, const QString& group, bool checked) {
    auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    if (!m_bottomTabs) return;
    if (checked) {
      if (!page) return;
      if (bottomContainer) bottomContainer->setVisible(true);
      if (!group.isEmpty()) selectBottomToolGroup(group);
      activateBottomTab(page);
    } else if (bottomContainer && page && m_bottomTabs->currentWidget() == page) {
      bottomContainer->setVisible(false);
    }
  };

  // --- Group 1: Core Debugging ---
  docksMenu->addSection(tr("Core Debugging"));
  addDockAction(QStringLiteral("ProjectExplorerDock"), tr("Project / Files"), "project_files",
                tr("Toggle the Project & Workspace File Explorer dock"));
  addDockAction(QStringLiteral("VariablesDock"), tr("Variables"), "variables",
                tr("Toggle the Locals, OpenMP unpacked variables, and DWARF Variables dock"));
  addDockAction(QStringLiteral("WatchExpressionsDock"), tr("Watch"), "watch",
                tr("Toggle the Watch Expressions & Differential Grid dock"));
  addDockAction(QStringLiteral("CallStackDock"), tr("Call Stack"), "call_stack",
                tr("Toggle the Single / Merged Parallel Call Stack dock"));
  addDockAction(QStringLiteral("BreakpointsDock"), tr("Breakpoints"), "breakpoints",
                tr("Toggle the Line, Conditional, and Symbolic Breakpoints dock"));
  addDockAction(QStringLiteral("SymbolsDock"), tr("Symbols"), "symbols",
                tr("Toggle the ELF Symbols & Strings dock"));

  // --- Group 2: Low-Level & Memory ---
  docksMenu->addSection(tr("Low-Level && Memory"));
  addCustomToggle(
      QStringLiteral("actionPanelToggleDisassemblyCfg"), tr("Disassembly / CFG"), "disassembly_cfg",
      tr("Toggle the Disassembly & Control Flow Graph split pane"),
      [this]() { return m_disassemblyView && !m_disassemblyView->isHidden(); },
      [this](bool on) { setDisassemblySplitVisible(on); });
  addDockAction(QStringLiteral("RegisterViewDock"), tr("Registers && SIMD"), "registers_simd",
                tr("Toggle the CPU Registers & AVX/NEON SIMD Vector dock"));
  addCustomToggle(
      QStringLiteral("actionPanelToggleMemoryView"), tr("Memory View"), "memory_view",
      tr("Show or hide the Hex Memory View & Rank Diff panel"),
      [isBottomPageActiveByName]() { return isBottomPageActiveByName(QStringLiteral("MemViewDock")); },
      [this, toggleBottomPage](bool on) { toggleBottomPage(on ? ensureMemView() : m_memView, QStringLiteral("Debug"), on); });
  addCustomToggle(
      QStringLiteral("actionPanelToggleGdbConsole"), tr("GDB / LLDB Console"), "gdb_console",
      tr("Show or hide the interactive GDB / LLDB multi-rank console"),
      [isBottomPageActiveByName]() { return isBottomPageActiveByName(QStringLiteral("GdbConsoleWidget")); },
      [this, toggleBottomPage](bool on) { toggleBottomPage(on ? ensureGdbConsoleWidget() : m_gdbConsoleWidget, QStringLiteral("Debug"), on); });

  // --- Group 3: Parallel & HPC Runtimes ---
  docksMenu->addSection(tr("Parallel && HPC Runtimes"));
  addDockAction(QStringLiteral("ServerRackDock"), tr("Server Rack"), "server_rack",
                tr("Toggle the MPI Server Rack rank blade & Cartesian topology dock"));
  addCustomToggle(
      QStringLiteral("actionPanelToggleMpiDiagnostics"), tr("MPI Diagnostics"), "mpi_diagnostics",
      tr("Show or hide the MPI Deadlock Analyzer panel"),
      [this, isBottomPageActiveByName]() {
        return isBottomPageActiveByName(QStringLiteral("MpiDiagnosticsWidget")) &&
               (!m_mpiDiagnosticsWidget ||
                m_mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::DeadlockAnalyzer);
      },
      [this, toggleBottomPage](bool on) {
        MpiDiagnosticsWidget* mpi = on ? ensureMpiDiagnosticsWidget() : m_mpiDiagnosticsWidget;
        if (on && mpi) {
          mpi->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::DeadlockAnalyzer);
        }
        toggleBottomPage(mpi, QStringLiteral("MPI"), on);
      });
  addCustomToggle(
      QStringLiteral("actionPanelToggleMpiMessageQueue"), tr("MPI Message Queue"), "mpi_message_queue",
      tr("Show or hide the MPI Message Queue, Derived Datatype Preview, and MPI_Request Inspector"),
      [this, isBottomPageActiveByName]() {
        return m_mpiDiagnosticsWidget && isBottomPageActiveByName(QStringLiteral("MpiDiagnosticsWidget")) &&
               m_mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues;
      },
      [this, toggleBottomPage](bool on) {
        MpiDiagnosticsWidget* mpi = on ? ensureMpiDiagnosticsWidget() : m_mpiDiagnosticsWidget;
        if (on && mpi) {
          mpi->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues);
        }
        toggleBottomPage(mpi, QStringLiteral("MPI"), on);
      });
  addCustomToggle(
      QStringLiteral("actionPanelToggleCollectiveAlignment"), tr("Collective Alignment"), "collective_alignment",
      tr("Show or hide the MPI Collective Alignment Matrix & Semantic Validator"),
      [this, isBottomPageActiveByName]() {
        return m_mpiDiagnosticsWidget && isBottomPageActiveByName(QStringLiteral("MpiDiagnosticsWidget")) &&
               m_mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment;
      },
      [this, toggleBottomPage](bool on) {
        MpiDiagnosticsWidget* mpi = on ? ensureMpiDiagnosticsWidget() : m_mpiDiagnosticsWidget;
        if (on && mpi) {
          mpi->setActiveSubView(MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment);
        }
        toggleBottomPage(mpi, QStringLiteral("MPI"), on);
      });
  addCustomToggle(
      QStringLiteral("actionPanelToggleDifferentialGrid"), tr("Differential Grid"), "differential_grid",
      tr("Show or hide the cross-rank Differential Grid in the Watch dock"),
      [this]() { return isDockEffectivelyVisible(findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))); },
      [this](bool on) {
        if (auto* d = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))) {
          d->setVisible(on);
          if (on) d->raise();
          d->setProperty(kDockShownProp, on);
        }
      });
  addCustomToggle(
      QStringLiteral("actionPanelToggleOpenMpInspector"), tr("OpenMP Inspector"), "openmp_inspector",
      tr("Show or hide the OpenMP Teams & Barriers, Tasks & DAG, ICV Scopes, and CPU/NUMA Inspector"),
      [isBottomPageActiveByName]() { return isBottomPageActiveByName(QStringLiteral("OpenMpInspectorWidget")); },
      [this](bool on) { setOpenMpInspectorDockVisible(on); });

  // --- Group 4: Build & Output ---
  docksMenu->addSection(tr("Build && Output"));
  addCustomToggle(
      QStringLiteral("actionPanelToggleBuildOutput"), tr("Build Output"), "build_output",
      tr("Show or hide the Build Output & Compiler Diagnostics panel"),
      [isBottomPageActiveByName]() { return isBottomPageActiveByName(QStringLiteral("BuildDiagnosticsDock")); },
      [this, toggleBottomPage](bool on) { toggleBottomPage(m_buildDiagnosticsDock, QStringLiteral("Debug"), on); });
  addCustomToggle(
      QStringLiteral("actionPanelToggleProgramOutput"), tr("Program Output"), "program_output",
      tr("Show or hide the target Program Output console"),
      [isBottomPageActiveByName]() { return isBottomPageActiveByName(QStringLiteral("ProgramOutputDock")); },
      [this, toggleBottomPage](bool on) {
        QWidget* progTab = findChild<QWidget*>(QStringLiteral("ProgramOutputDock"));
        if (!progTab && m_bottomTabs) {
          for (int i = 0; i < m_bottomTabs->count(); ++i) {
            if (m_bottomTabs->tabText(i).contains(QStringLiteral("Program Output"), Qt::CaseInsensitive)) {
              progTab = m_bottomTabs->widget(i);
              break;
            }
          }
        }
        toggleBottomPage(progTab, QStringLiteral("Debug"), on);
      });
  addCustomToggle(
      QStringLiteral("actionPanelToggleFindInFiles"), tr("Find in Files"), "find_in_files",
      tr("Show or hide the workspace Find & Replace in Files panel"),
      [isBottomPageActiveByName]() { return isBottomPageActiveByName(QStringLiteral("FindInFilesDock")); },
      [this, toggleBottomPage](bool on) { toggleBottomPage(on ? ensureFindInFilesDock() : m_findInFilesDock, QStringLiteral("Debug"), on); });
  addCustomToggle(
      QStringLiteral("actionPanelToggleTerminal"), tr("Terminal"), "terminal",
      tr("Show or hide the interactive PTY shell Terminal panel"),
      [isBottomPageActiveByName]() { return isBottomPageActiveByName(QStringLiteral("TerminalDock")); },
      [this, toggleBottomPage](bool on) {
        TerminalDockWidget* term = on ? ensureTerminalDock() : m_terminalDock;
        toggleBottomPage(term, QStringLiteral("Terminal"), on);
        if (on && term) term->ensureShellStarted();
      });
  addCustomToggle(
      QStringLiteral("actionPanelToggleReferenceManual"), tr("Reference Manual"), "reference_manual",
      tr("Show or hide the offline Reference Manual & Docset viewer"),
      [isBottomPageActiveByName]() { return isBottomPageActiveByName(QStringLiteral("ReferenceManualWidget")); },
      [this, toggleBottomPage](bool on) {
        ReferenceManualWidget* ref = on ? ensureReferenceManualWidget() : m_referenceManualWidget;
        toggleBottomPage(ref, QStringLiteral("Docs"), on);
        if (on && ref) ref->ensureDocsetsInitialized();
      });

  // --- Utility Footer ---
  docksMenu->addSeparator();
  auto* showActiveAct = docksMenu->addAction(
      makeCheckableDockPanelIcon(u"active_panels", /*checkable=*/false, false,
                                 iconColor, accentColor, checkFg, borderColor),
      tr("Show Active Session Panels"),
      this, &MainWindow::showActiveSessionPanels);
  showActiveAct->setObjectName(QStringLiteral("actionShowActiveSessionPanels"));
  showActiveAct->setProperty(kIconKindProp, QStringLiteral("active_panels"));
  showActiveAct->setToolTip(tr("Reveal the core panels relevant to the current single-rank or MPI session"));

  auto* resetAct = docksMenu->addAction(
      makeCheckableDockPanelIcon(u"reset_layout", /*checkable=*/false, false,
                                 iconColor, accentColor, checkFg, borderColor),
      tr("Reset Default Layout"),
      this, &MainWindow::resetDefaultWindowLayout);
  resetAct->setObjectName(QStringLiteral("actionDocksResetDefaultLayout"));
  resetAct->setProperty(kIconKindProp, QStringLiteral("reset_layout"));
  resetAct->setToolTip(tr("Restore default dock placement and hide optional runtime panels"));

  syncViewMenuCheckStates();
}

void MainWindow::refreshDockPanelMenuIcons() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QColor iconColor(pal.textHex);
  const QColor accentColor(pal.accentHex);
  const QColor checkFg(pal.accentTextHex);
  const QColor borderColor(pal.borderHex);
  if (auto* docksMenu = findChild<QMenu*>(QStringLiteral("menuViewDocks"))) {
    const QList<QAction*> menuActions = docksMenu->actions();
    for (QAction* act : menuActions) {
      if (!act || act->isSeparator()) continue;
      const QString kind = act->property(kIconKindProp).toString();
      if (!kind.isEmpty()) {
        act->setIcon(makeCheckableDockPanelIcon(
            kind, act->isCheckable(), act->isChecked(), iconColor, accentColor, checkFg, borderColor));
      }
    }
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
