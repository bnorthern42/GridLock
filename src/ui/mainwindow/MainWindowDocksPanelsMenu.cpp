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
#include "../utils/DockPanelIcons.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"

#include <QAction>
#include <QDockWidget>
#include <QMenu>
#include <QPointer>
#include <QSettings>
#include <QTabWidget>

#include <functional>
#include <utility>

namespace gridlock::ui {

namespace {

constexpr const char* kIconKindProp = "gl_panel_icon_kind";

}  // namespace

void MainWindow::setOpenMpInspectorDockVisible(bool visible) {
  if (m_openMpInspectorDock) {
    if (visible) (void)ensureOpenMpInspectorWidget();
    m_openMpInspectorDock->setVisible(visible);
    if (visible) m_openMpInspectorDock->raise();
  }
  QSettings s(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
  s.setValue(QStringLiteral("MainWindow/OpenMpInspectorVisible"), visible);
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
}

void MainWindow::populateDocksAndPanelsMenu(QMenu* docksMenu) {
  if (!docksMenu) return;
  docksMenu->clear();
  docksMenu->setTitle(tr("&Docks && Panels"));
  docksMenu->setObjectName(QStringLiteral("menuViewDocks"));
  docksMenu->setToolTipsVisible(true);

  const QColor iconColor(gridlock::core::ThemeManager::activePalette().textHex);

  auto addDockAction = [&](const QString& dockObjName, const QString& label, const char* iconKind,
                           const QString& tip) {
    QDockWidget* dock = findChild<QDockWidget*>(dockObjName);
    if (!dock) return;
    QAction* act = dock->toggleViewAction();
    act->setText(label);
    act->setIcon(makeDockPanelIcon(QString::fromLatin1(iconKind), iconColor));
    act->setProperty(kIconKindProp, QString::fromLatin1(iconKind));
    act->setToolTip(tip);
    dock->setWindowIcon(act->icon());
    docksMenu->addAction(act);
  };

  auto addCustomToggle = [&](const QString& objName, const QString& label, const char* iconKind,
                             const QString& tip, std::function<bool()> isCheckedFn,
                             std::function<void(bool)> onToggleFn) {
    auto* act = new QAction(makeDockPanelIcon(QString::fromLatin1(iconKind), iconColor), label, docksMenu);
    act->setObjectName(objName);
    act->setCheckable(true);
    act->setChecked(isCheckedFn ? isCheckedFn() : false);
    act->setProperty(kIconKindProp, QString::fromLatin1(iconKind));
    act->setToolTip(tip);
    connect(act, &QAction::triggered, this, [onToggleFn = std::move(onToggleFn)](bool checked) {
      if (onToggleFn) onToggleFn(checked);
    });
    connect(docksMenu, &QMenu::aboutToShow, act, [act, isCheckedFn = std::move(isCheckedFn)]() {
      if (isCheckedFn) act->setChecked(isCheckedFn());
    });
    docksMenu->addAction(act);
  };

  auto isBottomPageActive = [this](QWidget* page) -> bool {
    auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    if (!page || !m_bottomTabs || !bottomContainer || !bottomContainer->isVisible()) return false;
    return m_bottomTabs->currentWidget() == page;
  };

  auto toggleBottomPage = [this](QWidget* page, const QString& group, bool checked) {
    auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    if (!page || !m_bottomTabs) return;
    if (checked) {
      if (bottomContainer) bottomContainer->setVisible(true);
      if (!group.isEmpty()) selectBottomToolGroup(group);
      activateBottomTab(page);
    } else if (bottomContainer && m_bottomTabs->currentWidget() == page) {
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
      [this, isBottomPageActive]() { return isBottomPageActive(m_memView); },
      [this, toggleBottomPage](bool on) { toggleBottomPage(on ? ensureMemView() : m_memView, QStringLiteral("Debug"), on); });
  addCustomToggle(
      QStringLiteral("actionPanelToggleGdbConsole"), tr("GDB / LLDB Console"), "gdb_console",
      tr("Show or hide the interactive GDB / LLDB multi-rank console"),
      [this, isBottomPageActive]() { return isBottomPageActive(m_gdbConsoleWidget); },
      [this, toggleBottomPage](bool on) { toggleBottomPage(on ? ensureGdbConsoleWidget() : m_gdbConsoleWidget, QStringLiteral("Debug"), on); });

  // --- Group 3: Parallel & HPC Runtimes ---
  docksMenu->addSection(tr("Parallel && HPC Runtimes"));
  addDockAction(QStringLiteral("ServerRackDock"), tr("Server Rack"), "server_rack",
                tr("Toggle the MPI Server Rack rank blade & Cartesian topology dock"));
  addCustomToggle(
      QStringLiteral("actionPanelToggleMpiDiagnostics"), tr("MPI Diagnostics"), "mpi_diagnostics",
      tr("Show or hide the MPI Deadlock Analyzer panel"),
      [this, isBottomPageActive]() {
        return m_mpiDiagnosticsWidget && isBottomPageActive(m_mpiDiagnosticsWidget) &&
               m_mpiDiagnosticsWidget->activeSubView() == MpiDiagnosticsWidget::DiagnosticsSubView::DeadlockAnalyzer;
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
      [this, isBottomPageActive]() {
        return m_mpiDiagnosticsWidget && isBottomPageActive(m_mpiDiagnosticsWidget) &&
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
      [this, isBottomPageActive]() {
        return m_mpiDiagnosticsWidget && isBottomPageActive(m_mpiDiagnosticsWidget) &&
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
      [this]() {
        auto* d = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
        return d && d->isVisible();
      },
      [this](bool on) {
        if (auto* d = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"))) {
          d->setVisible(on);
          if (on) d->raise();
        }
      });
  addDockAction(QStringLiteral("OpenMpInspectorDock"), tr("OpenMP Inspector"), "openmp_inspector",
                tr("Toggle the OpenMP Teams & Barriers, Tasks & DAG, ICV Scopes, and CPU/NUMA Inspector dock"));

  // --- Group 4: Build & Output ---
  docksMenu->addSection(tr("Build && Output"));
  addCustomToggle(
      QStringLiteral("actionPanelToggleBuildOutput"), tr("Build Output"), "build_output",
      tr("Show or hide the Build Output & Compiler Diagnostics panel"),
      [this, isBottomPageActive]() { return isBottomPageActive(m_buildDiagnosticsDock); },
      [this, toggleBottomPage](bool on) { toggleBottomPage(m_buildDiagnosticsDock, QStringLiteral("Build"), on); });
  addCustomToggle(
      QStringLiteral("actionPanelToggleProgramOutput"), tr("Program Output"), "program_output",
      tr("Show or hide the target Program Output console"),
      [this, isBottomPageActive]() {
        return isBottomPageActive(findChild<QWidget*>(QStringLiteral("ProgramOutputDock")));
      },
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
      [this, isBottomPageActive]() { return isBottomPageActive(m_findInFilesDock); },
      [this, toggleBottomPage](bool on) { toggleBottomPage(on ? ensureFindInFilesDock() : m_findInFilesDock, QStringLiteral("Debug"), on); });

  // --- Utility Footer ---
  docksMenu->addSeparator();
  auto* showActiveAct = docksMenu->addAction(
      makeDockPanelIcon(u"active_panels", iconColor), tr("Show Active Session Panels"),
      this, &MainWindow::showActiveSessionPanels);
  showActiveAct->setObjectName(QStringLiteral("actionShowActiveSessionPanels"));
  showActiveAct->setProperty(kIconKindProp, QStringLiteral("active_panels"));
  showActiveAct->setToolTip(tr("Reveal the core panels relevant to the current single-rank or MPI session"));

  auto* resetAct = docksMenu->addAction(
      makeDockPanelIcon(u"reset_layout", iconColor), tr("Reset Default Layout"),
      this, &MainWindow::resetDefaultWindowLayout);
  resetAct->setObjectName(QStringLiteral("actionDocksResetDefaultLayout"));
  resetAct->setProperty(kIconKindProp, QStringLiteral("reset_layout"));
  resetAct->setToolTip(tr("Restore default dock placement and hide optional runtime panels"));
}

void MainWindow::refreshDockPanelMenuIcons() {
  const QColor iconColor(gridlock::core::ThemeManager::activePalette().textHex);
  if (auto* docksMenu = findChild<QMenu*>(QStringLiteral("menuViewDocks"))) {
    const QList<QAction*> menuActions = docksMenu->actions();
    for (QAction* act : menuActions) {
      if (!act || act->isSeparator()) continue;
      const QString kind = act->property(kIconKindProp).toString();
      if (!kind.isEmpty()) {
        act->setIcon(makeDockPanelIcon(kind, iconColor));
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

}  // namespace gridlock::ui
