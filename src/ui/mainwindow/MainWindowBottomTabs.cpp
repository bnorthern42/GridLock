/**
 * @file MainWindowBottomTabs.cpp
 * @brief Lazy materialization builders for secondary bottom console tabs in `MainWindow`
 *        (Expression Evaluator, MPI Diagnostics, HPC Console, Terminal, Reference Manual).
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "MainWindowChromeStyles.hpp"

#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/TerminalSessionContainer.hpp"
#include "../docks/git/GitDockWidget.hpp"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/threads/OsThreadsView.hpp"
#include "../widgets/CaliperReportWidget.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/PaneLayoutController.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiMessageQueueWidget.hpp"
#include "../docks/PluginReportDockWidget.hpp"

#include <QDockWidget>
#include <QHBoxLayout>
#include <QMenu>
#include <QPointer>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

void MainWindow::registerManagedSidebarDock(QDockWidget* dock,
                                            const QString& paneId,
                                            const QString& title,
                                            bool defaultFloating) {
  if (!dock || paneId.trimmed().isEmpty() || !m_state->chrome.gitPaneLayoutController) return;
  if (auto* existing = qobject_cast<DetachablePaneHost*>(
          dock->property("gl_detachable_pane_host").value<QObject*>())) {
    m_state->chrome.gitPaneLayoutController->registerPane(existing);
    return;
  }
  const Qt::DockWidgetArea curArea = dockWidgetArea(dock);
  const PaneDockArea homeArea =
      defaultFloating
          ? PaneDockArea::Floating
          : (curArea == Qt::LeftDockWidgetArea
                 ? PaneDockArea::Left
                 : (curArea == Qt::BottomDockWidgetArea ? PaneDockArea::Bottom
                                                        : PaneDockArea::Right));
  auto* host = new DetachablePaneHost(paneId, title, dock->widget(), this);
  host->attachToManagedDockWidget(
      dock, homeArea, [this](QDockWidget* d, PaneDockArea target) -> bool {
        if (!d) return false;
        if (target == PaneDockArea::Floating) {
          if (!isDockFloating(d)) toggleDockFloating(d);
          d->show();
          d->raise();
          return true;
        }
        if (isDockFloating(d)) redockWidget(d);
        const Qt::DockWidgetArea wantArea =
            (target == PaneDockArea::Left)
                ? Qt::LeftDockWidgetArea
                : ((target == PaneDockArea::Bottom) ? Qt::BottomDockWidgetArea
                                                    : Qt::RightDockWidgetArea);
        if (dockWidgetArea(d) != wantArea) {
          removeDockWidget(d);
          addDockWidget(wantArea, d);
        }
        d->show();
        d->raise();
        syncDockHeaderVisibility();
        return true;
      });
  if (QWidget* hdr = dock->titleBarWidget()) {
    if (auto* floatBtn = hdr->findChild<QToolButton*>(QStringLiteral("dockFloatBtn"))) {
      DetachablePaneHost::syncPopOutButtonVisuals(floatBtn, isDockFloating(dock), title);
    }
  }
  dock->setProperty("gl_detachable_pane_host", QVariant::fromValue<QObject*>(host));
  m_state->chrome.gitPaneLayoutController->registerPane(host);
}

void MainWindow::syncBottomTabsCornerControls() {
  if (!m_state->chrome.bottomTabs || !m_state->chrome.bottomTabsPopOutBtn) return;
  QWidget* page = m_state->chrome.bottomTabs->currentWidget();
  DetachablePaneHost* activeHost = nullptr;
  const QList<DetachablePaneHost*> hosts =
      findChildren<DetachablePaneHost*>(QString(), Qt::FindDirectChildrenOnly);
  for (DetachablePaneHost* h : hosts) {
    if (h && !h->isManagedDock() && h->matchesTabWidgetPage(page)) {
      activeHost = h;
      break;
    }
  }
  if (!activeHost) {
    m_state->chrome.bottomTabsPopOutBtn->setEnabled(false);
    return;
  }
  m_state->chrome.bottomTabsPopOutBtn->setEnabled(true);
  DetachablePaneHost::syncPopOutButtonVisuals(m_state->chrome.bottomTabsPopOutBtn, activeHost->isFloating(),
                                              activeHost->title());

  // Prevent duplicate Pop Out icons when the docked active tab already renders its own inner
  // left-aligned Pop Out button (Memory View #memPopOutBtn or Git #gitDockPopOutBtn).
  const QString effObj = effectiveTabObjectName(page);
  const bool innerHasOwnPopOut =
      !activeHost->isFloating() &&
      ((m_state->chrome.memView && page == m_state->chrome.memView) || (m_state->chrome.gitDockWidget && page == m_state->chrome.gitDockWidget) ||
       effObj == QLatin1String("MemViewDock") || effObj == QLatin1String("GitDockWidget"));
  m_state->chrome.bottomTabsPopOutBtn->setVisible(!innerHasOwnPopOut);
}

void MainWindow::registerAllDetachablePanes() {
  if (!m_state->chrome.gitPaneLayoutController) {
    m_state->chrome.gitPaneLayoutController = new PaneLayoutController(this, this);
    m_state->chrome.gitPaneLayoutController->setEnsurePanesCallback([this]() { (void)m_state->lazyRegistry->ensureGitDockWidget(); });
  }
  if (m_state->chrome.bottomTabs && !m_state->chrome.bottomTabsCorner) {
    m_state->chrome.bottomTabsCorner = new QWidget(m_state->chrome.bottomTabs);
    m_state->chrome.bottomTabsCorner->setObjectName(QStringLiteral("bottomTabsLeftCorner"));
    m_state->chrome.bottomTabsCorner->setContextMenuPolicy(Qt::CustomContextMenu);
    auto* lay = new QHBoxLayout(m_state->chrome.bottomTabsCorner);
    lay->setContentsMargins(3, 0, 3, 0);
    lay->setSpacing(3);

    auto resolveActiveBottomHost = [this]() -> DetachablePaneHost* {
      if (!m_state->chrome.bottomTabs) return nullptr;
      QWidget* cur = m_state->chrome.bottomTabs->currentWidget();
      const QList<DetachablePaneHost*> hosts =
          findChildren<DetachablePaneHost*>(QString(), Qt::FindDirectChildrenOnly);
      for (DetachablePaneHost* h : hosts) {
        if (h && !h->isManagedDock() && h->matchesTabWidgetPage(cur)) return h;
      }
      return nullptr;
    };

    m_state->chrome.bottomTabsPopOutBtn = DetachablePaneHost::createPopOutToolButton(
        m_state->chrome.bottomTabsCorner, QStringLiteral("bottomTabsPopOutBtn"), tr("Active Console Pane"));
    connect(m_state->chrome.bottomTabsPopOutBtn, &QToolButton::clicked, this, [resolveActiveBottomHost]() {
      if (DetachablePaneHost* h = resolveActiveBottomHost()) h->togglePopOut();
    });
    connect(m_state->chrome.bottomTabsCorner, &QWidget::customContextMenuRequested, this,
            [this, resolveActiveBottomHost](const QPoint& pos) {
              if (DetachablePaneHost* h = resolveActiveBottomHost(); h && m_state->chrome.bottomTabsCorner) {
                h->showContextMenu(m_state->chrome.bottomTabsCorner->mapToGlobal(pos), m_state->chrome.bottomTabsCorner);
              }
            });

    lay->addWidget(m_state->chrome.bottomTabsPopOutBtn);
    m_state->chrome.bottomTabsCorner->setStyleSheet(DetachablePaneHost::hostHeaderStyleSheet(
        QStringLiteral("bottomTabsLeftCorner"), QStringLiteral("bottomTabsLeftCornerLabel")));
    m_state->chrome.bottomTabs->setCornerWidget(m_state->chrome.bottomTabsCorner, Qt::TopLeftCorner);

    if (QTabBar* tb = m_state->chrome.bottomTabs->tabBar()) {
      tb->setContextMenuPolicy(Qt::CustomContextMenu);
      connect(tb, &QTabBar::customContextMenuRequested, this, [this, tb](const QPoint& pos) {
        int idx = tb->tabAt(pos);
        if (idx < 0) idx = tb->currentIndex();
        if (idx < 0 || !m_state->chrome.bottomTabs) return;
        QWidget* page = m_state->chrome.bottomTabs->widget(idx);
        const QList<DetachablePaneHost*> hosts =
            findChildren<DetachablePaneHost*>(QString(), Qt::FindDirectChildrenOnly);
        for (DetachablePaneHost* h : hosts) {
          if (h && !h->isManagedDock() && h->matchesTabWidgetPage(page)) {
            h->showContextMenu(tb->mapToGlobal(pos), tb);
            break;
          }
        }
      });
    }

    connect(m_state->chrome.bottomTabs, &QTabWidget::currentChanged, this,
            [this](int) { syncBottomTabsCornerControls(); });
    auto& tm = gridlock::core::ThemeManager::instance();
    connect(&tm, &gridlock::core::ThemeManager::themeChanged, this, [this](const QString&) {
      if (m_state->chrome.bottomTabsCorner) {
        m_state->chrome.bottomTabsCorner->setStyleSheet(DetachablePaneHost::hostHeaderStyleSheet(
            QStringLiteral("bottomTabsLeftCorner"), QStringLiteral("bottomTabsLeftCornerLabel")));
      }
      syncBottomTabsCornerControls();
    });
    connect(&tm, &gridlock::core::ThemeManager::themeModeChanged, this, [this](bool) {
      if (m_state->chrome.bottomTabsCorner) {
        m_state->chrome.bottomTabsCorner->setStyleSheet(DetachablePaneHost::hostHeaderStyleSheet(
            QStringLiteral("bottomTabsLeftCorner"), QStringLiteral("bottomTabsLeftCornerLabel")));
      }
      syncBottomTabsCornerControls();
    });
  }

  auto registerBottomTabPane = [&](const QString& paneId, const QString& title,
                                   const QString& targetObjName, const QString& toolGroup,
                                   QWidget* eagerContent, const QSize& prefSize = QSize(820, 520)) {
    if (!m_state->chrome.bottomTabs || m_state->chrome.gitPaneLayoutController->hasRegisteredPane(paneId)) return;
    auto* host = new DetachablePaneHost(paneId, title, eagerContent, this);
    host->setPreferredFloatingSize(prefSize);
    host->setHomeTabMetadata(targetObjName, toolGroup);
    host->attachToTabSlot(m_state->chrome.bottomTabs, title, PaneDockArea::Bottom);
    if (!eagerContent) {
      host->setLazyContentResolver(
          [this, targetObjName]() { return m_state->lazyRegistry->materializeBottomTabByName(targetObjName); });
    }
    connect(host, &DetachablePaneHost::locationChanged, this,
            [this](const QString&, PaneDockArea) {
              syncBottomTabsCornerControls();
              syncViewMenuCheckStates();
            });
    m_state->chrome.gitPaneLayoutController->registerPane(host);
  };

  // Register all 15 bottom console tool panes without eagerly materializing lazy tabs.
  registerBottomTabPane(QStringLiteral("build.diagnostics"), tr("Build"),
                        QStringLiteral("BuildDiagnosticsDock"), QStringLiteral("Build"),
                        m_state->chrome.buildDiagnosticsDock);
  registerBottomTabPane(QStringLiteral("diagnostics.code"), tr("Code Diagnostics"),
                        QStringLiteral("CodeDiagnosticsDock"), QStringLiteral("Build"),
                        m_state->chrome.codeDiagnosticsPanel);
  registerBottomTabPane(QStringLiteral("search.find_in_files"), tr("Find in Files"),
                        QStringLiteral("FindInFilesDock"), QStringLiteral("Build"),
                        m_state->chrome.findInFilesDock);
  registerBottomTabPane(QStringLiteral("debug.program_output"), tr("Program Output"),
                        QStringLiteral("ProgramOutputDock"), QStringLiteral("Build"),
                        m_state->chrome.bottomTabs
                            ? m_state->chrome.bottomTabs->findChild<QWidget*>(QStringLiteral("ProgramOutputDock"))
                            : nullptr);
  registerBottomTabPane(QStringLiteral("debug.gdb_console"), tr("GDB Console"),
                        QStringLiteral("GdbConsoleWidget"), QStringLiteral("Debug"),
                        m_state->chrome.gdbConsoleWidget);
  registerBottomTabPane(QStringLiteral("memory.view"), tr("Memory View"),
                        QStringLiteral("MemViewDock"), QStringLiteral("Debug"), m_state->chrome.memView,
                        QSize(1120, 720));
  registerBottomTabPane(QStringLiteral("debug.evaluator"), tr("Evaluator"),
                        QStringLiteral("ExpressionEvaluatorDock"), QStringLiteral("Debug"),
                        m_state->chrome.expressionEvaluatorWidget);
  registerBottomTabPane(QStringLiteral("mpi.diagnostics"), tr("MPI Diagnostics"),
                        QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI"),
                        m_state->chrome.mpiDiagnosticsWidget, QSize(960, 600));
  registerBottomTabPane(QStringLiteral("mpi.caliper"), tr("Caliper Report"),
                        QStringLiteral("CaliperReportWidget"), QStringLiteral("MPI"),
                        m_state->chrome.caliperReportWidget, QSize(960, 620));
  registerBottomTabPane(QStringLiteral("threads.openmp"), tr("OpenMP Inspector"),
                        QStringLiteral("OpenMpInspectorWidget"), QStringLiteral("Threading"),
                        m_state->chrome.openMpInspectorWidget, QSize(920, 580));
  registerBottomTabPane(QStringLiteral("threads.os"), tr("OS Threads & Locks"),
                        QStringLiteral("OsThreadsView"), QStringLiteral("Threading"),
                        m_state->chrome.osThreadsView, QSize(940, 580));
  registerBottomTabPane(QStringLiteral("tools.packages"), tr("Package Manager"),
                        QStringLiteral("HpcConsoleDock"), QStringLiteral("Docs"), m_state->chrome.spackManager);
  registerBottomTabPane(QStringLiteral("terminal.sessions"), tr("Terminal"),
                        QStringLiteral("TerminalDock"), QStringLiteral("Terminal"), m_state->chrome.terminalDock,
                        QSize(880, 540));
  registerBottomTabPane(QStringLiteral("git.dock"), tr("Git"), QStringLiteral("GitDockWidget"),
                        QStringLiteral("Git"), m_state->chrome.gitDockWidget, QSize(980, 640));
  registerBottomTabPane(QStringLiteral("docs.reference"), tr("Reference Manual"),
                        QStringLiteral("ReferenceManualWidget"), QStringLiteral("Docs"),
                        m_state->chrome.referenceManualWidget, QSize(920, 620));

  // Register all sidebar QDockWidgets (Left & Right inspection zones + Execution Control Center).
  registerManagedSidebarDock(m_state->chrome.projectExplorerWidget, QStringLiteral("explorer.project"),
                             tr("Project / Files"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("VariablesDock")),
                             QStringLiteral("debug.variables"), tr("Variables"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("RegisterViewDock")),
                             QStringLiteral("memory.registers"), tr("Registers"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock")),
                             QStringLiteral("debug.watch"), tr("Watch"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("SymbolsDock")),
                             QStringLiteral("binary.symbols"), tr("Symbols / Strings"));
  registerManagedSidebarDock(m_state->chrome.pluginReportDock, QStringLiteral("plugins.report"),
                             tr("Plugin Reports"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("CallStackDock")),
                             QStringLiteral("debug.call_stack"), tr("Call Stack"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("BreakpointsDock")),
                             QStringLiteral("debug.breakpoints"), tr("Breakpoints"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("ServerRackDock")),
                             QStringLiteral("mpi.server_rack"), tr("Server Rack"));
  registerManagedSidebarDock(m_state->chrome.executionControlDock, QStringLiteral("debug.execution_control"),
                             tr("Execution Control Center"), true);

  syncBottomTabsCornerControls();
}

}  // namespace gridlock::ui
