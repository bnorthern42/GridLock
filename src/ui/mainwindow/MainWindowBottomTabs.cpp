/**
 * @file MainWindowBottomTabs.cpp
 * @brief Lazy materialization builders for secondary bottom console tabs in `MainWindow`
 *        (Expression Evaluator, MPI Diagnostics, HPC Console, Terminal, Reference Manual).
 */

#include "MainWindow.hpp"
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

ExpressionEvaluatorWidget* MainWindow::ensureExpressionEvaluatorWidget() {
  if (m_expressionEvaluatorWidget) return m_expressionEvaluatorWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("ExpressionEvaluatorDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_expressionEvaluatorWidget;
}

QWidget* MainWindow::buildLazyExpressionEvaluatorWidget() {
  if (m_expressionEvaluatorWidget) return m_expressionEvaluatorWidget;
  m_expressionEvaluatorWidget = new ExpressionEvaluatorWidget(m_bottomTabs);
  m_expressionEvaluatorWidget->setObjectName(QStringLiteral("ExpressionEvaluatorDock"));
  auto* emptyEvalTitle = new QWidget(m_expressionEvaluatorWidget);
  emptyEvalTitle->setFixedSize(0, 0);
  m_expressionEvaluatorWidget->setTitleBarWidget(emptyEvalTitle);
  connect(m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::evaluateRequested,
          this, &MainWindow::evaluateExpressionFromWidget);
  connect(m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::watchExpressionRequested, this,
          [this](const QString& expr) {
            const QString trimmed = expr.trimmed();
            if (trimmed.isEmpty() || !m_differentialGrid) return;
            m_differentialGrid->addVariableColumn(trimmed);
            if (m_coordinator) m_coordinator->registerWatchVariable(trimmed);
          });
  if (m_coordinator) {
    connect(m_coordinator, &IBackendCoordinator::expressionEvaluated,
            m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::appendResult, Qt::UniqueConnection);
  }
  const int ranks = (m_coordinator && m_coordinator->processCount() > 0)
                        ? m_coordinator->processCount()
                        : configuredRankCount();
  m_expressionEvaluatorWidget->setAvailableRankCount(ranks);
  if (QWidget* w = m_expressionEvaluatorWidget->findChild<QWidget*>(QStringLiteral("evaluatorRankCombo"))) {
    w->setVisible(ranks > 1 || m_remoteAttachSession);
  }
  m_expressionEvaluatorWidget->reloadStyle();
  return m_expressionEvaluatorWidget;
}

MpiDiagnosticsWidget* MainWindow::ensureMpiDiagnosticsWidget() {
  if (m_mpiDiagnosticsWidget) return m_mpiDiagnosticsWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("MpiDiagnosticsWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_mpiDiagnosticsWidget;
}

QWidget* MainWindow::buildLazyMpiDiagnosticsWidget() {
  if (m_mpiDiagnosticsWidget) return m_mpiDiagnosticsWidget;
  m_mpiDiagnosticsWidget = new MpiDiagnosticsWidget(m_bottomTabs);
  m_mpiDiagnosticsWidget->setObjectName(QStringLiteral("MpiDiagnosticsWidget"));
  m_mpiDiagnosticsWidget->setOpenMpTabVisible(false);
  connect(m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::jumpToFrameRequested, this, &MainWindow::onRankSelected);
  if (auto* ca = m_mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
    connect(ca, &CollectiveAlignmentWidget::jumpToCallerRequested,
            this, [this](int repRank, const QString& file, int line) {
              setFocusedRank(repRank);
              if (!file.isEmpty() && line > 0) (void)openFileAtLine(file, line);
            });
  }
  if (auto* mq = m_mpiDiagnosticsWidget->messageQueueWidget()) {
    const QPointer<MainWindow> self(this);
    connect(mq, &MpiMessageQueueWidget::openMemoryAtAddressRequested, this,
            [this](int rankId, uint64_t addr) {
              if (addr == 0ULL) return;
              const int targetRank = (std::max)(0, rankId);
              setFocusedRank(targetRank);
              if (MemView* mv = ensureMemView()) {
                mv->setFocusedRank(targetRank);
                (void)mv->seekToAddress(addr);
                activateBottomTab(mv);
              }
            });
    connect(mq, &MpiMessageQueueWidget::jumpToCallsiteRequested, this,
            [self](int rank, const QString& file, int line) {
              if (!self || self->m_isShuttingDown || self->m_isClosing) return;
              self->setFocusedRank(rank);
              if (!file.isEmpty() && line > 0) (void)self->openFileAtLine(file, line);
            });
    if (m_queueAnalyzer) {
      const auto snap = m_queueAnalyzer->snapshot();
      mq->updateSnapshot(snap);
      if (auto* ca = m_mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
        ca->updateSemanticValidation(snap.collectiveFindings, snap.lateRank);
      }
    }
  }
  if (m_collectiveAnalyzer) {
    if (auto* ca = m_mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
      ca->updateGroups(m_collectiveAnalyzer->alignmentGroups(),
                       m_collectiveAnalyzer->hasCollectiveMismatch());
    }
  }
  if (m_deadlockAnalyzer) {
    connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected,
            m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onDeadlockDetected, Qt::UniqueConnection);
    connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankCleared,
            m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankCleared, Qt::UniqueConnection);
    connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankFinalizingDetected,
            m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankFinalizing, Qt::UniqueConnection);
  }
  if (m_coordinator && m_coordinator->processCount() > 0) {
    const int ranks = m_coordinator->processCount();
    m_mpiDiagnosticsWidget->beginLiveSession(ranks);
    for (int r = 0; r < ranks; ++r) {
      const qint64 livePid = m_coordinator->pidForRank(r);
      const auto it = m_latestStates.find(r);
      const QString stateLabel = (it != m_latestStates.end())
                                     ? (it->second.isStopped() ? QStringLiteral("PAUSED")
                                                               : (it->second.isExited() ? QStringLiteral("EXITED")
                                                                                        : QStringLiteral("RUNNING")))
                                     : QStringLiteral("RUNNING");
      const QString fn = (it != m_latestStates.end() && !it->second.currentFunction.isEmpty())
                             ? it->second.currentFunction
                             : QStringLiteral("main");
      const QString pcStr = (it != m_latestStates.end() && !it->second.registers.value(16).isEmpty())
                                ? it->second.registers.value(16)
                                : QStringLiteral("0x00000000");
      m_mpiDiagnosticsWidget->updateLiveRankRow(r, livePid, stateLabel, fn, QStringLiteral("LIVE"), pcStr, ranks);
    }
  }
  m_mpiDiagnosticsWidget->reloadStyle();
  return m_mpiDiagnosticsWidget;
}

SpackManager* MainWindow::ensureHpcConsoleWidget() {
  if (m_spackManager) return m_spackManager;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("HpcConsoleDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_spackManager;
}

QWidget* MainWindow::buildLazyHpcConsoleWidget() {
  if (m_spackManager) return m_spackManager;
  m_spackManager = new HpcConsoleWidget(m_hpcBackend, m_bottomTabs);
  m_spackManager->setObjectName(QStringLiteral("HpcConsoleDock"));
  m_spackManager->setAttribute(Qt::WA_StyledBackground, true);
  m_spackManager->setContentsMargins(0, 0, 0, 0);
  if (QLayout* l = m_spackManager->layout()) {
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    if (auto* vbox = qobject_cast<QVBoxLayout*>(l)) {
      for (int i = 0; i < vbox->count(); ++i) {
        if (QLayout* sub = vbox->itemAt(i)->layout()) {
          sub->setContentsMargins(6, 2, 6, 2);
          sub->setSpacing(6);
        }
      }
    }
  }
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
  const QString uiPtStr = QString::number(gridlock::core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
  const QString codePtStr = QString::number(gridlock::core::ThemeManager::codeFont().pointSizeF(), 'g', 4);
  m_spackManager->setStyleSheet(
      chrome_styles::hpcConsoleDockStyle(pal, uiStack, codeStack, uiPtStr, codePtStr));
  return m_spackManager;
}

TerminalDockWidget* MainWindow::ensureTerminalDock() {
  if (m_terminalDock) return m_terminalDock;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("TerminalDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_terminalDock;
}

QWidget* MainWindow::buildLazyTerminalDock() {
  if (m_terminalDock) return m_terminalDock;
  m_terminalDock = new TerminalSessionContainer(m_bottomTabs);
  m_terminalDock->setObjectName(QStringLiteral("TerminalDock"));
  if (!m_activeWorkspaceDir.isEmpty()) {
    m_terminalDock->setWorkingDirectory(m_activeWorkspaceDir);
  }
  m_terminalDock->reloadStyle();
  return m_terminalDock;
}

ReferenceManualWidget* MainWindow::ensureReferenceManualWidget() {
  if (m_referenceManualWidget) return m_referenceManualWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("ReferenceManualWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_referenceManualWidget;
}

QWidget* MainWindow::buildLazyReferenceManualWidget() {
  if (m_referenceManualWidget) return m_referenceManualWidget;
  m_referenceManualWidget = new ReferenceManualWidget(m_bottomTabs);
  m_referenceManualWidget->setObjectName(QStringLiteral("ReferenceManualWidget"));
  m_referenceManualWidget->reloadStyle();
  return m_referenceManualWidget;
}

void MainWindow::registerManagedSidebarDock(QDockWidget* dock,
                                            const QString& paneId,
                                            const QString& title,
                                            bool defaultFloating) {
  if (!dock || paneId.trimmed().isEmpty() || !m_gitPaneLayoutController) return;
  if (auto* existing = qobject_cast<DetachablePaneHost*>(
          dock->property("gl_detachable_pane_host").value<QObject*>())) {
    m_gitPaneLayoutController->registerPane(existing);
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
    if (auto* moveBtn = hdr->findChild<QToolButton*>(QStringLiteral("dockMoveBtn"))) {
      DetachablePaneHost::syncMoveButtonVisuals(moveBtn, title);
    }
  }
  dock->setProperty("gl_detachable_pane_host", QVariant::fromValue<QObject*>(host));
  m_gitPaneLayoutController->registerPane(host);
}

void MainWindow::syncBottomTabsCornerControls() {
  if (!m_bottomTabs || !m_bottomTabsPopOutBtn || !m_bottomTabsMoveBtn) return;
  QWidget* page = m_bottomTabs->currentWidget();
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
    m_bottomTabsPopOutBtn->setEnabled(false);
    m_bottomTabsMoveBtn->setEnabled(false);
    return;
  }
  m_bottomTabsPopOutBtn->setEnabled(true);
  m_bottomTabsMoveBtn->setEnabled(true);
  DetachablePaneHost::syncPopOutButtonVisuals(m_bottomTabsPopOutBtn, activeHost->isFloating(),
                                              activeHost->title());
  DetachablePaneHost::syncMoveButtonVisuals(m_bottomTabsMoveBtn, activeHost->title());

  // Prevent duplicate Pop Out icons when the docked active tab already renders its own inner
  // left-aligned Pop Out button (Memory View #memPopOutBtn or Git #gitDockPopOutBtn).
  const QString effObj = effectiveTabObjectName(page);
  const bool innerHasOwnPopOut =
      !activeHost->isFloating() &&
      ((m_memView && page == m_memView) || (m_gitDockWidget && page == m_gitDockWidget) ||
       effObj == QLatin1String("MemViewDock") || effObj == QLatin1String("GitDockWidget"));
  m_bottomTabsPopOutBtn->setVisible(!innerHasOwnPopOut);
}

void MainWindow::registerAllDetachablePanes() {
  if (!m_gitPaneLayoutController) {
    m_gitPaneLayoutController = new PaneLayoutController(this, this);
    m_gitPaneLayoutController->setEnsurePanesCallback([this]() { (void)ensureGitDockWidget(); });
  }
  if (m_bottomTabs && !m_bottomTabsCorner) {
    m_bottomTabsCorner = new QWidget(m_bottomTabs);
    m_bottomTabsCorner->setObjectName(QStringLiteral("bottomTabsLeftCorner"));
    auto* lay = new QHBoxLayout(m_bottomTabsCorner);
    lay->setContentsMargins(3, 0, 3, 0);
    lay->setSpacing(3);

    auto resolveActiveBottomHost = [this]() -> DetachablePaneHost* {
      if (!m_bottomTabs) return nullptr;
      QWidget* cur = m_bottomTabs->currentWidget();
      const QList<DetachablePaneHost*> hosts =
          findChildren<DetachablePaneHost*>(QString(), Qt::FindDirectChildrenOnly);
      for (DetachablePaneHost* h : hosts) {
        if (h && !h->isManagedDock() && h->matchesTabWidgetPage(cur)) return h;
      }
      return nullptr;
    };

    m_bottomTabsPopOutBtn = DetachablePaneHost::createPopOutToolButton(
        m_bottomTabsCorner, QStringLiteral("bottomTabsPopOutBtn"), tr("Active Console Pane"));
    connect(m_bottomTabsPopOutBtn, &QToolButton::clicked, this, [resolveActiveBottomHost]() {
      if (DetachablePaneHost* h = resolveActiveBottomHost()) h->togglePopOut();
    });

    m_bottomTabsMoveBtn = DetachablePaneHost::createMoveToolButton(
        m_bottomTabsCorner, QStringLiteral("bottomTabsMoveBtn"), tr("Active Console Pane"),
        [resolveActiveBottomHost](QMenu* menu) {
          if (DetachablePaneHost* h = resolveActiveBottomHost()) h->populateMoveMenu(menu);
        });

    lay->addWidget(m_bottomTabsPopOutBtn);
    lay->addWidget(m_bottomTabsMoveBtn);
    m_bottomTabsCorner->setStyleSheet(DetachablePaneHost::hostHeaderStyleSheet(
        QStringLiteral("bottomTabsLeftCorner"), QStringLiteral("bottomTabsLeftCornerLabel")));
    m_bottomTabs->setCornerWidget(m_bottomTabsCorner, Qt::TopLeftCorner);

    if (QTabBar* tb = m_bottomTabs->tabBar()) {
      tb->setContextMenuPolicy(Qt::CustomContextMenu);
      connect(tb, &QTabBar::customContextMenuRequested, this, [this, tb](const QPoint& pos) {
        const int idx = tb->tabAt(pos);
        if (idx < 0 || !m_bottomTabs) return;
        QWidget* page = m_bottomTabs->widget(idx);
        const QList<DetachablePaneHost*> hosts =
            findChildren<DetachablePaneHost*>(QString(), Qt::FindDirectChildrenOnly);
        for (DetachablePaneHost* h : hosts) {
          if (h && !h->isManagedDock() && h->matchesTabWidgetPage(page)) {
            h->showMoveContextMenu(tb->mapToGlobal(pos), tb);
            break;
          }
        }
      });
    }

    connect(m_bottomTabs, &QTabWidget::currentChanged, this,
            [this](int) { syncBottomTabsCornerControls(); });
    auto& tm = gridlock::core::ThemeManager::instance();
    connect(&tm, &gridlock::core::ThemeManager::themeChanged, this, [this](const QString&) {
      if (m_bottomTabsCorner) {
        m_bottomTabsCorner->setStyleSheet(DetachablePaneHost::hostHeaderStyleSheet(
            QStringLiteral("bottomTabsLeftCorner"), QStringLiteral("bottomTabsLeftCornerLabel")));
      }
      syncBottomTabsCornerControls();
    });
    connect(&tm, &gridlock::core::ThemeManager::themeModeChanged, this, [this](bool) {
      if (m_bottomTabsCorner) {
        m_bottomTabsCorner->setStyleSheet(DetachablePaneHost::hostHeaderStyleSheet(
            QStringLiteral("bottomTabsLeftCorner"), QStringLiteral("bottomTabsLeftCornerLabel")));
      }
      syncBottomTabsCornerControls();
    });
  }

  auto registerBottomTabPane = [&](const QString& paneId, const QString& title,
                                   const QString& targetObjName, const QString& toolGroup,
                                   QWidget* eagerContent, const QSize& prefSize = QSize(820, 520)) {
    if (!m_bottomTabs || m_gitPaneLayoutController->hasRegisteredPane(paneId)) return;
    auto* host = new DetachablePaneHost(paneId, title, eagerContent, this);
    host->setPreferredFloatingSize(prefSize);
    host->setHomeTabMetadata(targetObjName, toolGroup);
    host->attachToTabSlot(m_bottomTabs, title, PaneDockArea::Bottom);
    if (!eagerContent) {
      host->setLazyContentResolver(
          [this, targetObjName]() { return materializeBottomTabByName(targetObjName); });
    }
    connect(host, &DetachablePaneHost::locationChanged, this,
            [this](const QString&, PaneDockArea) { syncBottomTabsCornerControls(); });
    m_gitPaneLayoutController->registerPane(host);
  };

  // Register all 15 bottom console tool panes without eagerly materializing lazy tabs.
  registerBottomTabPane(QStringLiteral("build.diagnostics"), tr("Build"),
                        QStringLiteral("BuildDiagnosticsDock"), QStringLiteral("Build"),
                        m_buildDiagnosticsDock);
  registerBottomTabPane(QStringLiteral("diagnostics.code"), tr("Code Diagnostics"),
                        QStringLiteral("CodeDiagnosticsDock"), QStringLiteral("Build"),
                        m_codeDiagnosticsPanel);
  registerBottomTabPane(QStringLiteral("search.find_in_files"), tr("Find in Files"),
                        QStringLiteral("FindInFilesDock"), QStringLiteral("Build"),
                        m_findInFilesDock);
  registerBottomTabPane(QStringLiteral("debug.program_output"), tr("Program Output"),
                        QStringLiteral("ProgramOutputDock"), QStringLiteral("Build"),
                        m_bottomTabs
                            ? m_bottomTabs->findChild<QWidget*>(QStringLiteral("ProgramOutputDock"))
                            : nullptr);
  registerBottomTabPane(QStringLiteral("debug.gdb_console"), tr("GDB Console"),
                        QStringLiteral("GdbConsoleWidget"), QStringLiteral("Debug"),
                        m_gdbConsoleWidget);
  registerBottomTabPane(QStringLiteral("memory.view"), tr("Memory View"),
                        QStringLiteral("MemViewDock"), QStringLiteral("Debug"), m_memView,
                        QSize(1120, 720));
  registerBottomTabPane(QStringLiteral("debug.evaluator"), tr("Evaluator"),
                        QStringLiteral("ExpressionEvaluatorDock"), QStringLiteral("Debug"),
                        m_expressionEvaluatorWidget);
  registerBottomTabPane(QStringLiteral("mpi.diagnostics"), tr("MPI Diagnostics"),
                        QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("MPI"),
                        m_mpiDiagnosticsWidget, QSize(960, 600));
  registerBottomTabPane(QStringLiteral("mpi.caliper"), tr("Caliper Report"),
                        QStringLiteral("CaliperReportWidget"), QStringLiteral("MPI"),
                        m_caliperReportWidget, QSize(960, 620));
  registerBottomTabPane(QStringLiteral("threads.openmp"), tr("OpenMP Inspector"),
                        QStringLiteral("OpenMpInspectorWidget"), QStringLiteral("Threading"),
                        m_openMpInspectorWidget, QSize(920, 580));
  registerBottomTabPane(QStringLiteral("threads.os"), tr("OS Threads & Locks"),
                        QStringLiteral("OsThreadsView"), QStringLiteral("Threading"),
                        m_osThreadsView, QSize(940, 580));
  registerBottomTabPane(QStringLiteral("tools.packages"), tr("Package Manager"),
                        QStringLiteral("HpcConsoleDock"), QStringLiteral("Docs"), m_spackManager);
  registerBottomTabPane(QStringLiteral("terminal.sessions"), tr("Terminal"),
                        QStringLiteral("TerminalDock"), QStringLiteral("Terminal"), m_terminalDock,
                        QSize(880, 540));
  registerBottomTabPane(QStringLiteral("git.dock"), tr("Git"), QStringLiteral("GitDockWidget"),
                        QStringLiteral("Git"), m_gitDockWidget, QSize(980, 640));
  registerBottomTabPane(QStringLiteral("docs.reference"), tr("Reference Manual"),
                        QStringLiteral("ReferenceManualWidget"), QStringLiteral("Docs"),
                        m_referenceManualWidget, QSize(920, 620));

  // Register all sidebar QDockWidgets (Left & Right inspection zones + Execution Control Center).
  registerManagedSidebarDock(m_projectExplorerWidget, QStringLiteral("explorer.project"),
                             tr("Project / Files"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("VariablesDock")),
                             QStringLiteral("debug.variables"), tr("Variables"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("RegisterViewDock")),
                             QStringLiteral("memory.registers"), tr("Registers"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock")),
                             QStringLiteral("debug.watch"), tr("Watch"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("SymbolsDock")),
                             QStringLiteral("binary.symbols"), tr("Symbols / Strings"));
  registerManagedSidebarDock(m_pluginReportDock, QStringLiteral("plugins.report"),
                             tr("Plugin Reports"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("CallStackDock")),
                             QStringLiteral("debug.call_stack"), tr("Call Stack"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("BreakpointsDock")),
                             QStringLiteral("debug.breakpoints"), tr("Breakpoints"));
  registerManagedSidebarDock(findChild<QDockWidget*>(QStringLiteral("ServerRackDock")),
                             QStringLiteral("mpi.server_rack"), tr("Server Rack"));
  registerManagedSidebarDock(m_executionControlDock, QStringLiteral("debug.execution_control"),
                             tr("Execution Control Center"), true);

  syncBottomTabsCornerControls();
}

}  // namespace gridlock::ui
