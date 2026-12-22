/**
 * @file MainWindowLazyViews.cpp
 * @brief On-demand materialization plumbing, accessors, and HPC/console lazy view factories.
 */

#include "MainWindow.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDockWidget>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QPointer>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

#include "../../core/analyzers/HybridMpiOmpAnalyzer.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/utils/SearchEverywhereEngine.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/PluginReportDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/TerminalSessionContainer.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/mpi/MpiCartesianGridWidget.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/threads/OsThreadsView.hpp"
#include "../widgets/CaliperReportWidget.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"

namespace gridlock::ui {

// ---------------------------------------------------------------------------
// Introspection & Public On-Demand Accessors
// ---------------------------------------------------------------------------

bool MainWindow::isDockMaterialized(const QString& dockObjectName) const {
  if (dockObjectName == QLatin1String("RegisterViewDock")) return m_registerView != nullptr;
  if (dockObjectName == QLatin1String("ServerRackDock")) return m_serverRackView != nullptr;
  if (dockObjectName == QLatin1String("SymbolsDock")) return m_symbolsDockWidget != nullptr;
  if (dockObjectName == QLatin1String("PluginReportDock")) {
    return m_pluginReportDock != nullptr && m_pluginReportDock->isUiBuilt();
  }
  if (dockObjectName == QLatin1String("ExecutionControlDock")) {
    return m_executionControlDock != nullptr && m_executionControlDock->isUiBuilt();
  }
  auto* dock = findChild<QDockWidget*>(dockObjectName);
  return dock != nullptr && !isLazyPlaceholderWidget(dock->widget());
}

bool MainWindow::isBottomTabMaterialized(const QString& tabObjectName) const {
  if (tabObjectName == QLatin1String("TerminalDock")) return m_terminalDock != nullptr;
  if (tabObjectName == QLatin1String("MemViewDock")) return m_memView != nullptr;
  if (tabObjectName == QLatin1String("ReferenceManualWidget")) return m_referenceManualWidget != nullptr;
  if (tabObjectName == QLatin1String("HpcConsoleDock")) return m_spackManager != nullptr;
  if (tabObjectName == QLatin1String("MpiDiagnosticsWidget")) return m_mpiDiagnosticsWidget != nullptr;
  if (tabObjectName == QLatin1String("OpenMpInspectorWidget")) return m_openMpInspectorWidget != nullptr;
  if (tabObjectName == QLatin1String("OsThreadsView")) return m_osThreadsView != nullptr;
  if (tabObjectName == QLatin1String("CaliperReportWidget")) return m_caliperReportWidget != nullptr;
  if (tabObjectName == QLatin1String("GdbConsoleWidget")) return m_gdbConsoleWidget != nullptr;
  if (tabObjectName == QLatin1String("ExpressionEvaluatorDock")) return m_expressionEvaluatorWidget != nullptr;
  if (tabObjectName == QLatin1String("FindInFilesDock")) return m_findInFilesDock != nullptr;
  if (tabObjectName == QLatin1String("GitDockWidget")) return m_gitDockWidget != nullptr;
  if (!m_bottomTabs) return false;
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    QWidget* w = m_bottomTabs->widget(i);
    if (effectiveTabObjectName(w) == tabObjectName) return !isLazyPlaceholderWidget(w);
  }
  return false;
}

ServerRackView* MainWindow::serverRackView() { return ensureServerRackView(); }
MpiCartesianGridWidget* MainWindow::serverRackCartesianGrid() {
  (void)ensureServerRackView();
  return m_serverRackCartGrid;
}
DisassemblyView* MainWindow::disassemblyView() { return ensureDisassemblyView(); }
ReferenceManualWidget* MainWindow::referenceManualWidget() { return ensureReferenceManualWidget(); }
TerminalDockWidget* MainWindow::terminalDock() { return ensureTerminalDock(); }
TerminalSessionContainer* MainWindow::terminalSessionContainer() {
  return qobject_cast<TerminalSessionContainer*>(ensureTerminalDock());
}
const TerminalSessionContainer* MainWindow::terminalSessionContainer() const noexcept {
  return qobject_cast<const TerminalSessionContainer*>(m_terminalDock);
}
GdbConsoleWidget* MainWindow::gdbConsoleWidget() { return ensureGdbConsoleWidget(); }
MemView* MainWindow::memView() { return ensureMemView(); }
RegisterView* MainWindow::registerView() { return ensureRegisterView(); }
SymbolsDockWidget* MainWindow::symbolsDockWidget() { return ensureSymbolsDockWidget(); }
MpiDiagnosticsWidget* MainWindow::mpiDiagnosticsWidget() { return ensureMpiDiagnosticsWidget(); }
OpenMpInspectorWidget* MainWindow::openMpInspectorWidget() { return ensureOpenMpInspectorWidget(); }
CaliperReportWidget* MainWindow::caliperReportWidget() { return ensureCaliperReportWidget(); }
FindInFilesDockWidget* MainWindow::findInFilesDock() { return ensureFindInFilesDock(); }
ExpressionEvaluatorWidget* MainWindow::expressionEvaluatorWidget() { return ensureExpressionEvaluatorWidget(); }

void MainWindow::openTerminal() {
  if (auto* term = ensureTerminalDock()) {
    activateBottomTab(term);
    term->ensureShellStarted();
    term->setFocus();
  }
}

void MainWindow::openMemoryView() {
  if (auto* mv = ensureMemView()) {
    activateBottomTab(mv);
    mv->setFocus();
  }
}

void MainWindow::openReferenceManual() {
  if (auto* ref = ensureReferenceManualWidget()) {
    activateBottomTab(ref);
    ref->ensureDocsetsInitialized();
    ref->setFocus();
  }
}

// ---------------------------------------------------------------------------
// Tab & Dock Lazy Materialization Helpers
// ---------------------------------------------------------------------------

QWidget* MainWindow::materializeBottomTabAt(int index) {
  if (!m_bottomTabs || index < 0 || index >= m_bottomTabs->count()) return nullptr;
  QWidget* page = m_bottomTabs->widget(index);
  if (auto* ph = dynamic_cast<LazyTabPlaceholder*>(page)) {
    QWidget* created = ph->ensureMaterialized();
    if (created && m_gitPaneLayoutController) {
      const QList<DetachablePaneHost*> hosts =
          findChildren<DetachablePaneHost*>(QString(), Qt::FindDirectChildrenOnly);
      for (DetachablePaneHost* h : hosts) {
        if (h && h->matchesTabWidgetPage(created)) {
          h->bindMaterializedContent(created);
        }
      }
    }
    syncBottomTabsCornerControls();
    return created;
  }
  return page;
}

QWidget* MainWindow::materializeBottomTabByName(const QString& targetObjectName) {
  if (targetObjectName.isEmpty() || !m_bottomTabs) return nullptr;
  if (auto ph = m_lazyBottomTabs.value(targetObjectName)) {
    return ph->ensureMaterialized();
  }
  for (int i = 0; i < m_bottomTabs->count(); ++i) {
    QWidget* w = m_bottomTabs->widget(i);
    if (effectiveTabObjectName(w) == targetObjectName) return materializeBottomTabAt(i);
  }
  return nullptr;
}

void MainWindow::materializeVisibleLazyDocksAfterRestore() {
  const auto keys = m_lazyDockHosts.keys();
  for (const QString& dockName : keys) {
    auto* dock = findChild<QDockWidget*>(dockName);
    auto host = m_lazyDockHosts.value(dockName);
    if (dock && host && !dock->isHidden()) {
      (void)host->ensureMaterialized();
    }
  }
}

// ---------------------------------------------------------------------------
// Lazy HPC & Concurrency View Factories
// ---------------------------------------------------------------------------

ServerRackView* MainWindow::ensureServerRackView() {
  if (m_serverRackView) return m_serverRackView;
  if (auto host = m_lazyDockHosts.value(QStringLiteral("ServerRackDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_serverRackView;
}

QWidget* MainWindow::buildLazyServerRackContainer() {
  if (m_serverRackView) return m_serverRackView->parentWidget();
  const int commCtrlMinH = (std::max)(22, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 6);
  auto* rackContainer = new QWidget(this);
  auto* rackLayout = new QVBoxLayout(rackContainer);
  rackLayout->setContentsMargins(0, 0, 0, 0);
  rackLayout->setSpacing(0);
  auto* rackFilterBar = new QWidget(rackContainer);
  rackFilterBar->setObjectName(QStringLiteral("serverRackFilterBar"));
  auto* rackFilterOuter = new QVBoxLayout(rackFilterBar);
  rackFilterOuter->setContentsMargins(3, 2, 3, 2);
  rackFilterOuter->setSpacing(2);
  auto* rackFilterLay = new QHBoxLayout();
  rackFilterLay->setContentsMargins(0, 0, 0, 0);
  rackFilterLay->setSpacing(3);
  auto* rackFilterGrp = new QButtonGroup(rackFilterBar);
  rackFilterGrp->setExclusive(true);

  m_serverRackView = new ServerRackView(rackContainer);
  m_serverRackView->setObjectName(QStringLiteral("ServerRackViewWidget"));
  auto addRackFilterBtn = [&](const QString& label, const QString& objName, const QString& filterKey,
                              const QString& tip, bool checked) {
    auto* b = new QToolButton(rackFilterBar);
    b->setObjectName(objName);
    b->setText(label);
    b->setToolTip(tip);
    b->setCheckable(true);
    b->setChecked(checked);
    b->setMinimumHeight(commCtrlMinH);
    b->setAutoRaise(false);
    rackFilterGrp->addButton(b);
    rackFilterLay->addWidget(b);
    connect(b, &QToolButton::toggled, this, [this, filterKey](bool on) {
      if (on && m_serverRackView) m_serverRackView->setStateFilter(filterKey);
    });
  };
  addRackFilterBtn(QStringLiteral("All"), QStringLiteral("serverRackFilterAllBtn"), QStringLiteral("all"), QStringLiteral("Show all MPI ranks"), true);
  addRackFilterBtn(QStringLiteral("Deadlock"), QStringLiteral("serverRackFilterDeadlockBtn"), QStringLiteral("deadlock"), QStringLiteral("Show deadlocked or diverged ranks"), false);
  addRackFilterBtn(QStringLiteral("Stopped"), QStringLiteral("serverRackFilterStoppedBtn"), QStringLiteral("stopped"), QStringLiteral("Show paused / breakpoint-stopped ranks"), false);
  addRackFilterBtn(QStringLiteral("Running"), QStringLiteral("serverRackFilterRunningBtn"), QStringLiteral("running"), QStringLiteral("Show actively running ranks"), false);
  rackFilterLay->addStretch(1);
  rackFilterOuter->addLayout(rackFilterLay);

  auto* rackCommRow = new QHBoxLayout();
  rackCommRow->setContentsMargins(0, 0, 0, 0);
  rackCommRow->setSpacing(4);
  auto* rackCommLabel = new QLabel(tr("Comm:"), rackFilterBar);
  rackCommLabel->setObjectName(QStringLiteral("serverRackCommFilterLabel"));
  m_serverRackCommCombo = new QComboBox(rackFilterBar);
  m_serverRackCommCombo->setObjectName(QStringLiteral("serverRackCommFilterCombo"));
  m_serverRackCommCombo->setToolTip(tr("Filter Server Rack ranks by MPI communicator and show Cartesian topology"));
  m_serverRackCommCombo->setMinimumHeight(commCtrlMinH);
  m_serverRackCommCombo->setMinimumContentsLength(8);
  m_serverRackCommCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_serverRackCommCombo->addItem(tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
  connect(m_serverRackCommCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (!m_serverRackCommCombo || idx < 0) return;
    applyServerRackCommunicatorFilter(m_serverRackCommCombo->itemData(idx).toString());
  });
  rackCommRow->addWidget(rackCommLabel);
  rackCommRow->addWidget(m_serverRackCommCombo, 1);
  rackFilterOuter->addLayout(rackCommRow);
  rackLayout->addWidget(rackFilterBar);
  rackLayout->addWidget(m_serverRackView, 1);

  m_serverRackCartGrid = new MpiCartesianGridWidget(rackContainer);
  m_serverRackCartGrid->setObjectName(QStringLiteral("serverRackCartesianGrid"));
  m_serverRackCartGrid->setMaximumHeight(140);
  connect(m_serverRackCartGrid, &MpiCartesianGridWidget::rankSelected, this, [this](int worldRank) {
    if (m_serverRackView) m_serverRackView->selectRank(worldRank);
    setFocusedRank(worldRank);
  });
  rackLayout->addWidget(m_serverRackCartGrid);

  m_rackCollectiveWidget = new CollectiveAlignmentWidget(rackContainer);
  m_rackCollectiveWidget->setObjectName(QStringLiteral("serverRackCollectiveMatrix"));
  m_rackCollectiveWidget->setMaximumHeight(110);
  m_rackCollectiveWidget->setVisible(false);
  connect(m_rackCollectiveWidget, &CollectiveAlignmentWidget::jumpToCallerRequested,
          this, [this](int repRank, const QString& file, int line) {
            setFocusedRank(repRank);
            if (!file.isEmpty() && line > 0) (void)openFileAtLine(file, line);
          });
  rackLayout->addWidget(m_rackCollectiveWidget);

  connect(m_serverRackView, &ServerRackView::ranksUpdated, this, [this](const QHash<int, uint64_t>& rankPcMap) {
    if (m_disassemblyView) m_disassemblyView->setRankAddresses(rankPcMap);
    if (m_serverRackCartGrid && m_serverRackView) {
      m_serverRackCartGrid->setRankStateStrings(m_serverRackView->rankStateStrings());
    }
  });
  connect(m_serverRackView, &ServerRackView::rankSelected, this, [this](int rankId, uint64_t) {
    onRankSelected(rankId);
    if (m_disassemblyView) m_disassemblyView->setSelectedRank(rankId);
    if (m_serverRackCartGrid) m_serverRackCartGrid->setSelectedWorldRank(rankId);
  });
  connect(m_serverRackView, &ServerRackView::pauseRankRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    if (m_coordinator) m_coordinator->pauseRank(rankId);
  });
  connect(m_serverRackView, &ServerRackView::continueRankRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    if (m_coordinator) m_coordinator->continueExecution(rankId + 1);
  });
  connect(m_serverRackView, &ServerRackView::isolateRankScopeRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    setExecutionScopeAllRanks(false);
  });
  connect(m_serverRackView, &ServerRackView::openMemoryAtRankRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    if (MemView* mv = ensureMemView()) {
      mv->setFocusedRank(rankId);
      activateBottomTab(mv);
      mv->setFocus();
    }
  });

  if (!m_latestStates.empty()) {
    QList<RankState> snapshot;
    snapshot.reserve(static_cast<qsizetype>(m_latestStates.size()));
    for (const auto& [rk, st] : m_latestStates) snapshot.append(st);
    m_serverRackView->updateRanks(snapshot);
  } else {
    m_serverRackView->setSessionIdle(configuredRankCount());
  }
  if (m_pluginManager && m_pluginManager->hostBridge()) {
    m_serverRackView->setPluginHostBridge(m_pluginManager->hostBridge());
  }
  syncCommunicatorViews();
  m_serverRackView->reloadStyle();
  m_serverRackCartGrid->reloadStyle();
  m_rackCollectiveWidget->reloadStyle();
  return rackContainer;
}

OpenMpInspectorWidget* MainWindow::ensureOpenMpInspectorWidget() {
  if (m_openMpInspectorWidget) return m_openMpInspectorWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("OpenMpInspectorWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_openMpInspectorWidget;
}

CaliperReportWidget* MainWindow::ensureCaliperReportWidget() {
  if (m_caliperReportWidget) return m_caliperReportWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("CaliperReportWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_caliperReportWidget;
}

QWidget* MainWindow::buildLazyCaliperReportWidget() {
  if (m_caliperReportWidget) return m_caliperReportWidget;
  m_caliperReportWidget = new CaliperReportWidget(m_bottomTabs);
  m_caliperReportWidget->setObjectName(QStringLiteral("CaliperReportWidget"));
  return m_caliperReportWidget;
}

QWidget* MainWindow::buildLazyOpenMpInspectorWidget() {
  if (m_openMpInspectorWidget) return m_openMpInspectorWidget;
  m_openMpInspectorWidget = new OpenMpInspectorWidget(m_bottomTabs);
  m_openMpInspectorWidget->setObjectName(QStringLiteral("OpenMpInspectorWidget"));
  const QPointer<MainWindow> self(this);
  auto focusOpenMpThread = [self](int debuggerThreadId, const QString& file, int line, quint64 addr) {
    if (!self) return;
    if (self->m_coordinator && debuggerThreadId > 0) {
      self->m_coordinator->selectStackFrame(self->m_focusedRank, debuggerThreadId, 0);
    }
    const QString badge = gridlock::core::analyzers::HybridMpiOmpAnalyzer::formatCorrelationBadge(
        self->m_focusedRank, 1, (std::max)(0, debuggerThreadId - 1));
    if (self->m_callStackDockWidget) self->m_callStackDockWidget->setHybridContextLabel(badge);
    if (self->m_variablesDockWidget) self->m_variablesDockWidget->setHybridContextBadge(badge);
    if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) (void)self->openFileAtLine(file, line);
    if (self->m_disassemblyView && addr != 0ULL) self->m_disassemblyView->setCurrentAddress(addr);
  };
  connect(m_openMpInspectorWidget, &OpenMpInspectorWidget::focusThreadRequested, this, focusOpenMpThread);
  connect(m_openMpInspectorWidget, &OpenMpInspectorWidget::jumpToStragglerRequested, this, focusOpenMpThread);
  connect(m_openMpInspectorWidget, &OpenMpInspectorWidget::taskCreationFrameActivated, this,
          [this](const QString& file, int line, quint64 addr) {
            if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) (void)openFileAtLine(file, line);
            if (m_disassemblyView && addr != 0ULL) m_disassemblyView->setCurrentAddress(addr);
          });
  connect(m_openMpInspectorWidget, &OpenMpInspectorWidget::syncTeamThreadsRequested, this,
          [this](quint64 teamId, const QVector<int>& tids) {
            if (m_coordinator) {
              m_coordinator->sendDebuggerCommand(m_focusedRank, QStringLiteral("set scheduler-locking off"));
              if (!tids.isEmpty()) m_coordinator->selectStackFrame(m_focusedRank, tids.first(), 0);
            }
            if (statusBar()) {
              statusBar()->showMessage(
                  QStringLiteral("Aligned OpenMP Team #%1 (%2 thread(s); scheduler-locking off)").arg(teamId).arg(tids.size()),
                  3500);
            }
          });
  if (const auto thIt = m_cachedThreads.constFind(m_focusedRank);
      thIt != m_cachedThreads.constEnd() && !thIt.value().isEmpty()) {
    QHash<int, QVector<StackFrameEntry>> stacksByTid;
    const auto focusedFrames = m_cachedStackFrames.value(m_focusedRank);
    for (const auto& th : thIt.value()) {
      if (th.isCurrent && !focusedFrames.isEmpty()) stacksByTid.insert(th.threadId, focusedFrames);
    }
    const qint64 livePid = m_coordinator ? m_coordinator->pidForRank(m_focusedRank) : 0;
    const QString binPath = m_coordinator ? m_coordinator->currentBinaryPath() : QString();
    const bool hasOmpRuntime = gridlock::core::hpc::OmpdInspector::detectOpenMpRuntimeForTarget(binPath, livePid);
    m_openMpInspectorWidget->setTargetProcessId(hasOmpRuntime ? livePid : 0);
    m_openMpInspectorWidget->updateFromDebuggerThreads(thIt.value(), stacksByTid, hasOmpRuntime);
  }
  m_openMpInspectorWidget->reloadStyle();
  return m_openMpInspectorWidget;
}

OsThreadsView* MainWindow::ensureOsThreadsView() {
  if (m_osThreadsView) return m_osThreadsView;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("OsThreadsView"))) {
    (void)ph->ensureMaterialized();
  }
  return m_osThreadsView;
}

QWidget* MainWindow::buildLazyOsThreadsView() {
  if (m_osThreadsView) return m_osThreadsView;
  m_osThreadsView = new OsThreadsView(m_bottomTabs);
  m_osThreadsView->setObjectName(QStringLiteral("OsThreadsView"));
  const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
  m_osThreadsView->setTracingEnabled(ps.enablePthreadTracing);
  connect(m_osThreadsView, &OsThreadsView::tracingToggled, this, [this](bool enabled) {
    auto proj = gridlock::core::ConfigManager::instance().loadProjectSettings();
    proj.enablePthreadTracing = enabled;
    gridlock::core::ConfigManager::instance().saveProjectSettings(proj);
    if (statusBar()) {
      statusBar()->showMessage(
          enabled ? tr("Pthread contention tracing (LD_PRELOAD) enabled for next launch.")
                  : tr("Pthread contention tracing disabled."),
          3000);
    }
  });
  connect(m_osThreadsView, &OsThreadsView::focusThreadRequested, this,
          [this](int rank, qint64, int debuggerThreadId) {
            if (m_coordinator && debuggerThreadId > 0) {
              m_coordinator->selectStackFrame(rank, debuggerThreadId, 0);
            }
          });
  if (auto* gdbCoord = dynamic_cast<GdbRankCoordinator*>(m_coordinator)) {
    if (!gdbCoord->activePthreadTraceFile().isEmpty()) {
      m_osThreadsView->setTraceFilePath(gdbCoord->activePthreadTraceFile());
    }
  }
  for (auto it = m_cachedThreads.cbegin(); it != m_cachedThreads.cend(); ++it) {
    m_osThreadsView->updateFromDebuggerThreads(it.key(), it.value());
  }
  m_osThreadsView->reloadStyle();
  return m_osThreadsView;
}

// ---------------------------------------------------------------------------
// Lazy Bottom-Console Tab Factories
// ---------------------------------------------------------------------------

FindInFilesDockWidget* MainWindow::ensureFindInFilesDock() {
  if (m_findInFilesDock) return m_findInFilesDock;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("FindInFilesDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_findInFilesDock;
}

QWidget* MainWindow::buildLazyFindInFilesDock() {
  if (m_findInFilesDock) return m_findInFilesDock;
  m_findInFilesDock = new FindInFilesDockWidget(m_bottomTabs);
  m_findInFilesDock->setWorkspaceRootResolver([this]() -> QString {
    QString explorerRoot = m_projectExplorerWidget ? m_projectExplorerWidget->rootPath() : QString();
    if (explorerRoot.isEmpty() && !m_currentFile.isEmpty() && QFileInfo::exists(m_currentFile)) {
      explorerRoot = QFileInfo(m_currentFile).absolutePath();
    }
    return gridlock::core::utils::SearchEverywhereEngine::resolveWorkspaceRoot(
        m_activeWorkspaceDir, explorerRoot);
  });
  connect(m_findInFilesDock, &FindInFilesDockWidget::navigateToMatchRequested, this,
          [this](const QString& absPath, int line, int col) { (void)openFileAtLine(absPath, line, col + 1); });
  connect(m_findInFilesDock, &FindInFilesDockWidget::filesModified, this, [this](const QStringList& paths) {
    if (m_editorTabManager) m_editorTabManager->syncFilesFromDisk(paths);
  });
  m_findInFilesDock->reloadStyle();
  return m_findInFilesDock;
}

GdbConsoleWidget* MainWindow::ensureGdbConsoleWidget() {
  if (m_gdbConsoleWidget) return m_gdbConsoleWidget;
  if (auto ph = m_lazyBottomTabs.value(QStringLiteral("GdbConsoleWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_gdbConsoleWidget;
}

QWidget* MainWindow::buildLazyGdbConsoleWidget() {
  if (m_gdbConsoleWidget) return m_gdbConsoleWidget;
  m_gdbConsoleWidget = new GdbConsoleWidget(m_bottomTabs);
  m_gdbConsoleWidget->setObjectName(QStringLiteral("GdbConsoleWidget"));
  m_gdbConsoleWidget->setAttribute(Qt::WA_StyledBackground, true);
  m_gdbConsoleWidget->setContentsMargins(0, 0, 0, 0);
  if (QLayout* l = m_gdbConsoleWidget->layout()) {
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
  }
  m_gdbConsoleWidget->setProperty("gl_repl_bound", true);
  connect(m_gdbConsoleWidget, &GdbConsoleWidget::commandEntered, this,
          [this](int rank, const QString& cmd) { if (m_coordinator) m_coordinator->sendDebuggerCommand(rank, cmd); });
  if (m_coordinator) {
    connect(m_coordinator, &IBackendCoordinator::debuggerConsoleOutput,
            m_gdbConsoleWidget, &GdbConsoleWidget::appendDebuggerConsoleOutput, Qt::UniqueConnection);
  }
  const bool showMpi = configuredRankCount() > 1 || m_remoteAttachSession;
  for (const QString& id : {QStringLiteral("gdbConsoleTargetLabel"), QStringLiteral("gdbConsoleRankCombo")}) {
    if (QWidget* w = m_gdbConsoleWidget->findChild<QWidget*>(id)) w->setVisible(showMpi);
  }
  m_gdbConsoleWidget->reloadStyle();
  return m_gdbConsoleWidget;
}

}  // namespace gridlock::ui
