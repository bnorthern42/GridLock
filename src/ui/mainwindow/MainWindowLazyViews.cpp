/**
 * @file MainWindowLazyViews.cpp
 * @brief On-demand materialization plumbing, accessors, and HPC/console lazy view factories.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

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
  if (dockObjectName == QLatin1String("RegisterViewDock")) return m_state->chrome.registerView != nullptr;
  if (dockObjectName == QLatin1String("ServerRackDock")) return m_state->chrome.serverRackView != nullptr;
  if (dockObjectName == QLatin1String("SymbolsDock")) return m_state->chrome.symbolsDockWidget != nullptr;
  if (dockObjectName == QLatin1String("PluginReportDock")) {
    return m_state->chrome.pluginReportDock != nullptr && m_state->chrome.pluginReportDock->isUiBuilt();
  }
  if (dockObjectName == QLatin1String("ExecutionControlDock")) {
    return m_state->chrome.executionControlDock != nullptr && m_state->chrome.executionControlDock->isUiBuilt();
  }
  auto* dock = findChild<QDockWidget*>(dockObjectName);
  return dock != nullptr && !isLazyPlaceholderWidget(dock->widget());
}

bool MainWindow::isBottomTabMaterialized(const QString& tabObjectName) const {
  if (tabObjectName == QLatin1String("TerminalDock")) return m_state->chrome.terminalDock != nullptr;
  if (tabObjectName == QLatin1String("MemViewDock")) return m_state->chrome.memView != nullptr;
  if (tabObjectName == QLatin1String("ReferenceManualWidget")) return m_state->chrome.referenceManualWidget != nullptr;
  if (tabObjectName == QLatin1String("HpcConsoleDock")) return m_state->chrome.spackManager != nullptr;
  if (tabObjectName == QLatin1String("MpiDiagnosticsWidget")) return m_state->chrome.mpiDiagnosticsWidget != nullptr;
  if (tabObjectName == QLatin1String("OpenMpInspectorWidget")) return m_state->chrome.openMpInspectorWidget != nullptr;
  if (tabObjectName == QLatin1String("OsThreadsView")) return m_state->chrome.osThreadsView != nullptr;
  if (tabObjectName == QLatin1String("CaliperReportWidget")) return m_state->chrome.caliperReportWidget != nullptr;
  if (tabObjectName == QLatin1String("GdbConsoleWidget")) return m_state->chrome.gdbConsoleWidget != nullptr;
  if (tabObjectName == QLatin1String("ExpressionEvaluatorDock")) return m_state->chrome.expressionEvaluatorWidget != nullptr;
  if (tabObjectName == QLatin1String("FindInFilesDock")) return m_state->chrome.findInFilesDock != nullptr;
  if (tabObjectName == QLatin1String("GitDockWidget")) return m_state->chrome.gitDockWidget != nullptr;
  if (!m_state->chrome.bottomTabs) return false;
  for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
    QWidget* w = m_state->chrome.bottomTabs->widget(i);
    if (effectiveTabObjectName(w) == tabObjectName) return !isLazyPlaceholderWidget(w);
  }
  return false;
}

ServerRackView* MainWindow::serverRackView() { return ensureServerRackView(); }
MpiCartesianGridWidget* MainWindow::serverRackCartesianGrid() {
  (void)ensureServerRackView();
  return m_state->chrome.serverRackCartGrid;
}
DisassemblyView* MainWindow::disassemblyView() { return ensureDisassemblyView(); }
ReferenceManualWidget* MainWindow::referenceManualWidget() { return ensureReferenceManualWidget(); }
TerminalDockWidget* MainWindow::terminalDock() { return ensureTerminalDock(); }
TerminalSessionContainer* MainWindow::terminalSessionContainer() {
  return qobject_cast<TerminalSessionContainer*>(ensureTerminalDock());
}
const TerminalSessionContainer* MainWindow::terminalSessionContainer() const noexcept {
  return qobject_cast<const TerminalSessionContainer*>(m_state->chrome.terminalDock);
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
  if (!m_state->chrome.bottomTabs || index < 0 || index >= m_state->chrome.bottomTabs->count()) return nullptr;
  QWidget* page = m_state->chrome.bottomTabs->widget(index);
  if (auto* ph = dynamic_cast<LazyTabPlaceholder*>(page)) {
    QWidget* created = ph->ensureMaterialized();
    if (created && m_state->chrome.gitPaneLayoutController) {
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
  if (targetObjectName.isEmpty() || !m_state->chrome.bottomTabs) return nullptr;
  if (auto ph = m_state->zen.lazyBottomTabs.value(targetObjectName)) {
    return ph->ensureMaterialized();
  }
  for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
    QWidget* w = m_state->chrome.bottomTabs->widget(i);
    if (effectiveTabObjectName(w) == targetObjectName) return materializeBottomTabAt(i);
  }
  return nullptr;
}

void MainWindow::materializeVisibleLazyDocksAfterRestore() {
  const auto keys = m_state->zen.lazyDockHosts.keys();
  for (const QString& dockName : keys) {
    auto* dock = findChild<QDockWidget*>(dockName);
    auto host = m_state->zen.lazyDockHosts.value(dockName);
    if (dock && host && !dock->isHidden()) {
      (void)host->ensureMaterialized();
    }
  }
}

// ---------------------------------------------------------------------------
// Lazy HPC & Concurrency View Factories
// ---------------------------------------------------------------------------

ServerRackView* MainWindow::ensureServerRackView() {
  if (m_state->chrome.serverRackView) return m_state->chrome.serverRackView;
  if (auto host = m_state->zen.lazyDockHosts.value(QStringLiteral("ServerRackDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_state->chrome.serverRackView;
}

QWidget* MainWindow::buildLazyServerRackContainer() {
  if (m_state->chrome.serverRackView) return m_state->chrome.serverRackView->parentWidget();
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

  m_state->chrome.serverRackView = new ServerRackView(rackContainer);
  m_state->chrome.serverRackView->setObjectName(QStringLiteral("ServerRackViewWidget"));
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
      if (on && m_state->chrome.serverRackView) m_state->chrome.serverRackView->setStateFilter(filterKey);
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
  m_state->chrome.serverRackCommCombo = new QComboBox(rackFilterBar);
  m_state->chrome.serverRackCommCombo->setObjectName(QStringLiteral("serverRackCommFilterCombo"));
  m_state->chrome.serverRackCommCombo->setToolTip(tr("Filter Server Rack ranks by MPI communicator and show Cartesian topology"));
  m_state->chrome.serverRackCommCombo->setMinimumHeight(commCtrlMinH);
  m_state->chrome.serverRackCommCombo->setMinimumContentsLength(8);
  m_state->chrome.serverRackCommCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_state->chrome.serverRackCommCombo->addItem(tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
  connect(m_state->chrome.serverRackCommCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (!m_state->chrome.serverRackCommCombo || idx < 0) return;
    applyServerRackCommunicatorFilter(m_state->chrome.serverRackCommCombo->itemData(idx).toString());
  });
  rackCommRow->addWidget(rackCommLabel);
  rackCommRow->addWidget(m_state->chrome.serverRackCommCombo, 1);
  rackFilterOuter->addLayout(rackCommRow);
  rackLayout->addWidget(rackFilterBar);
  rackLayout->addWidget(m_state->chrome.serverRackView, 1);

  m_state->chrome.serverRackCartGrid = new MpiCartesianGridWidget(rackContainer);
  m_state->chrome.serverRackCartGrid->setObjectName(QStringLiteral("serverRackCartesianGrid"));
  m_state->chrome.serverRackCartGrid->setMaximumHeight(140);
  connect(m_state->chrome.serverRackCartGrid, &MpiCartesianGridWidget::rankSelected, this, [this](int worldRank) {
    if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->selectRank(worldRank);
    setFocusedRank(worldRank);
  });
  rackLayout->addWidget(m_state->chrome.serverRackCartGrid);

  m_state->chrome.rackCollectiveWidget = new CollectiveAlignmentWidget(rackContainer);
  m_state->chrome.rackCollectiveWidget->setObjectName(QStringLiteral("serverRackCollectiveMatrix"));
  m_state->chrome.rackCollectiveWidget->setMaximumHeight(110);
  m_state->chrome.rackCollectiveWidget->setVisible(false);
  connect(m_state->chrome.rackCollectiveWidget, &CollectiveAlignmentWidget::jumpToCallerRequested,
          this, [this](int repRank, const QString& file, int line) {
            setFocusedRank(repRank);
            if (!file.isEmpty() && line > 0) (void)openFileAtLine(file, line);
          });
  rackLayout->addWidget(m_state->chrome.rackCollectiveWidget);

  connect(m_state->chrome.serverRackView, &ServerRackView::ranksUpdated, this, [this](const QHash<int, uint64_t>& rankPcMap) {
    if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setRankAddresses(rankPcMap);
    if (m_state->chrome.serverRackCartGrid && m_state->chrome.serverRackView) {
      m_state->chrome.serverRackCartGrid->setRankStateStrings(m_state->chrome.serverRackView->rankStateStrings());
    }
  });
  connect(m_state->chrome.serverRackView, &ServerRackView::rankSelected, this, [this](int rankId, uint64_t) {
    onRankSelected(rankId);
    if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setSelectedRank(rankId);
    if (m_state->chrome.serverRackCartGrid) m_state->chrome.serverRackCartGrid->setSelectedWorldRank(rankId);
  });
  connect(m_state->chrome.serverRackView, &ServerRackView::pauseRankRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    if (m_state->debug.coordinator) m_state->debug.coordinator->pauseRank(rankId);
  });
  connect(m_state->chrome.serverRackView, &ServerRackView::continueRankRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    if (m_state->debug.coordinator) m_state->debug.coordinator->continueExecution(rankId + 1);
  });
  connect(m_state->chrome.serverRackView, &ServerRackView::isolateRankScopeRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    setExecutionScopeAllRanks(false);
  });
  connect(m_state->chrome.serverRackView, &ServerRackView::openMemoryAtRankRequested, this, [this](int rankId) {
    setFocusedRank(rankId);
    if (MemView* mv = ensureMemView()) {
      mv->setFocusedRank(rankId);
      activateBottomTab(mv);
      mv->setFocus();
    }
  });

  if (!m_state->debug.latestStates.empty()) {
    QList<RankState> snapshot;
    snapshot.reserve(static_cast<qsizetype>(m_state->debug.latestStates.size()));
    for (const auto& [rk, st] : m_state->debug.latestStates) snapshot.append(st);
    m_state->chrome.serverRackView->updateRanks(snapshot);
  } else {
    m_state->chrome.serverRackView->setSessionIdle(configuredRankCount());
  }
  if (m_state->debug.pluginManager && m_state->debug.pluginManager->hostBridge()) {
    m_state->chrome.serverRackView->setPluginHostBridge(m_state->debug.pluginManager->hostBridge());
  }
  syncCommunicatorViews();
  m_state->chrome.serverRackView->reloadStyle();
  m_state->chrome.serverRackCartGrid->reloadStyle();
  m_state->chrome.rackCollectiveWidget->reloadStyle();
  return rackContainer;
}

OpenMpInspectorWidget* MainWindow::ensureOpenMpInspectorWidget() {
  if (m_state->chrome.openMpInspectorWidget) return m_state->chrome.openMpInspectorWidget;
  if (auto ph = m_state->zen.lazyBottomTabs.value(QStringLiteral("OpenMpInspectorWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_state->chrome.openMpInspectorWidget;
}

CaliperReportWidget* MainWindow::ensureCaliperReportWidget() {
  if (m_state->chrome.caliperReportWidget) return m_state->chrome.caliperReportWidget;
  if (auto ph = m_state->zen.lazyBottomTabs.value(QStringLiteral("CaliperReportWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_state->chrome.caliperReportWidget;
}

QWidget* MainWindow::buildLazyCaliperReportWidget() {
  if (m_state->chrome.caliperReportWidget) return m_state->chrome.caliperReportWidget;
  m_state->chrome.caliperReportWidget = new CaliperReportWidget(m_state->chrome.bottomTabs);
  m_state->chrome.caliperReportWidget->setObjectName(QStringLiteral("CaliperReportWidget"));
  return m_state->chrome.caliperReportWidget;
}

QWidget* MainWindow::buildLazyOpenMpInspectorWidget() {
  if (m_state->chrome.openMpInspectorWidget) return m_state->chrome.openMpInspectorWidget;
  m_state->chrome.openMpInspectorWidget = new OpenMpInspectorWidget(m_state->chrome.bottomTabs);
  m_state->chrome.openMpInspectorWidget->setObjectName(QStringLiteral("OpenMpInspectorWidget"));
  const QPointer<MainWindow> self(this);
  auto focusOpenMpThread = [self](int debuggerThreadId, const QString& file, int line, quint64 addr) {
    if (!self) return;
    if (self->m_state->debug.coordinator && debuggerThreadId > 0) {
      self->m_state->debug.coordinator->selectStackFrame(self->m_state->debug.focusedRank, debuggerThreadId, 0);
    }
    const QString badge = gridlock::core::analyzers::HybridMpiOmpAnalyzer::formatCorrelationBadge(
        self->m_state->debug.focusedRank, 1, (std::max)(0, debuggerThreadId - 1));
    if (self->m_state->chrome.callStackDockWidget) self->m_state->chrome.callStackDockWidget->setHybridContextLabel(badge);
    if (self->m_state->chrome.variablesDockWidget) self->m_state->chrome.variablesDockWidget->setHybridContextBadge(badge);
    if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) (void)self->openFileAtLine(file, line);
    if (self->m_state->chrome.disassemblyView && addr != 0ULL) self->m_state->chrome.disassemblyView->setCurrentAddress(addr);
  };
  connect(m_state->chrome.openMpInspectorWidget, &OpenMpInspectorWidget::focusThreadRequested, this, focusOpenMpThread);
  connect(m_state->chrome.openMpInspectorWidget, &OpenMpInspectorWidget::jumpToStragglerRequested, this, focusOpenMpThread);
  connect(m_state->chrome.openMpInspectorWidget, &OpenMpInspectorWidget::taskCreationFrameActivated, this,
          [this](const QString& file, int line, quint64 addr) {
            if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) (void)openFileAtLine(file, line);
            if (m_state->chrome.disassemblyView && addr != 0ULL) m_state->chrome.disassemblyView->setCurrentAddress(addr);
          });
  connect(m_state->chrome.openMpInspectorWidget, &OpenMpInspectorWidget::syncTeamThreadsRequested, this,
          [this](quint64 teamId, const QVector<int>& tids) {
            if (m_state->debug.coordinator) {
              m_state->debug.coordinator->sendDebuggerCommand(m_state->debug.focusedRank, QStringLiteral("set scheduler-locking off"));
              if (!tids.isEmpty()) m_state->debug.coordinator->selectStackFrame(m_state->debug.focusedRank, tids.first(), 0);
            }
            if (statusBar()) {
              statusBar()->showMessage(
                  QStringLiteral("Aligned OpenMP Team #%1 (%2 thread(s); scheduler-locking off)").arg(teamId).arg(tids.size()),
                  3500);
            }
          });
  if (const auto thIt = m_state->debug.cachedThreads.constFind(m_state->debug.focusedRank);
      thIt != m_state->debug.cachedThreads.constEnd() && !thIt.value().isEmpty()) {
    QHash<int, QVector<StackFrameEntry>> stacksByTid;
    const auto focusedFrames = m_state->debug.cachedStackFrames.value(m_state->debug.focusedRank);
    for (const auto& th : thIt.value()) {
      if (th.isCurrent && !focusedFrames.isEmpty()) stacksByTid.insert(th.threadId, focusedFrames);
    }
    const qint64 livePid = m_state->debug.coordinator ? m_state->debug.coordinator->pidForRank(m_state->debug.focusedRank) : 0;
    const QString binPath = m_state->debug.coordinator ? m_state->debug.coordinator->currentBinaryPath() : QString();
    const bool hasOmpRuntime = gridlock::core::hpc::OmpdInspector::detectOpenMpRuntimeForTarget(binPath, livePid);
    m_state->chrome.openMpInspectorWidget->setTargetProcessId(hasOmpRuntime ? livePid : 0);
    m_state->chrome.openMpInspectorWidget->updateFromDebuggerThreads(thIt.value(), stacksByTid, hasOmpRuntime);
  }
  m_state->chrome.openMpInspectorWidget->reloadStyle();
  return m_state->chrome.openMpInspectorWidget;
}

OsThreadsView* MainWindow::ensureOsThreadsView() {
  if (m_state->chrome.osThreadsView) return m_state->chrome.osThreadsView;
  if (auto ph = m_state->zen.lazyBottomTabs.value(QStringLiteral("OsThreadsView"))) {
    (void)ph->ensureMaterialized();
  }
  return m_state->chrome.osThreadsView;
}

QWidget* MainWindow::buildLazyOsThreadsView() {
  if (m_state->chrome.osThreadsView) return m_state->chrome.osThreadsView;
  m_state->chrome.osThreadsView = new OsThreadsView(m_state->chrome.bottomTabs);
  m_state->chrome.osThreadsView->setObjectName(QStringLiteral("OsThreadsView"));
  const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
  m_state->chrome.osThreadsView->setTracingEnabled(ps.enablePthreadTracing);
  connect(m_state->chrome.osThreadsView, &OsThreadsView::tracingToggled, this, [this](bool enabled) {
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
  connect(m_state->chrome.osThreadsView, &OsThreadsView::focusThreadRequested, this,
          [this](int rank, qint64, int debuggerThreadId) {
            if (m_state->debug.coordinator && debuggerThreadId > 0) {
              m_state->debug.coordinator->selectStackFrame(rank, debuggerThreadId, 0);
            }
          });
  if (auto* gdbCoord = dynamic_cast<GdbRankCoordinator*>(m_state->debug.coordinator)) {
    if (!gdbCoord->activePthreadTraceFile().isEmpty()) {
      m_state->chrome.osThreadsView->setTraceFilePath(gdbCoord->activePthreadTraceFile());
    }
  }
  for (auto it = m_state->debug.cachedThreads.cbegin(); it != m_state->debug.cachedThreads.cend(); ++it) {
    m_state->chrome.osThreadsView->updateFromDebuggerThreads(it.key(), it.value());
  }
  m_state->chrome.osThreadsView->reloadStyle();
  return m_state->chrome.osThreadsView;
}

// ---------------------------------------------------------------------------
// Lazy Bottom-Console Tab Factories
// ---------------------------------------------------------------------------

FindInFilesDockWidget* MainWindow::ensureFindInFilesDock() {
  if (m_state->chrome.findInFilesDock) return m_state->chrome.findInFilesDock;
  if (auto ph = m_state->zen.lazyBottomTabs.value(QStringLiteral("FindInFilesDock"))) {
    (void)ph->ensureMaterialized();
  }
  return m_state->chrome.findInFilesDock;
}

QWidget* MainWindow::buildLazyFindInFilesDock() {
  if (m_state->chrome.findInFilesDock) return m_state->chrome.findInFilesDock;
  m_state->chrome.findInFilesDock = new FindInFilesDockWidget(m_state->chrome.bottomTabs);
  m_state->chrome.findInFilesDock->setWorkspaceRootResolver([this]() -> QString {
    QString explorerRoot = m_state->chrome.projectExplorerWidget ? m_state->chrome.projectExplorerWidget->rootPath() : QString();
    if (explorerRoot.isEmpty() && !m_state->debug.currentFile.isEmpty() && QFileInfo::exists(m_state->debug.currentFile)) {
      explorerRoot = QFileInfo(m_state->debug.currentFile).absolutePath();
    }
    return gridlock::core::utils::SearchEverywhereEngine::resolveWorkspaceRoot(
        m_state->debug.activeWorkspaceDir, explorerRoot);
  });
  connect(m_state->chrome.findInFilesDock, &FindInFilesDockWidget::navigateToMatchRequested, this,
          [this](const QString& absPath, int line, int col) { (void)openFileAtLine(absPath, line, col + 1); });
  connect(m_state->chrome.findInFilesDock, &FindInFilesDockWidget::filesModified, this, [this](const QStringList& paths) {
    if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->syncFilesFromDisk(paths);
  });
  m_state->chrome.findInFilesDock->reloadStyle();
  return m_state->chrome.findInFilesDock;
}

GdbConsoleWidget* MainWindow::ensureGdbConsoleWidget() {
  if (m_state->chrome.gdbConsoleWidget) return m_state->chrome.gdbConsoleWidget;
  if (auto ph = m_state->zen.lazyBottomTabs.value(QStringLiteral("GdbConsoleWidget"))) {
    (void)ph->ensureMaterialized();
  }
  return m_state->chrome.gdbConsoleWidget;
}

QWidget* MainWindow::buildLazyGdbConsoleWidget() {
  if (m_state->chrome.gdbConsoleWidget) return m_state->chrome.gdbConsoleWidget;
  m_state->chrome.gdbConsoleWidget = new GdbConsoleWidget(m_state->chrome.bottomTabs);
  m_state->chrome.gdbConsoleWidget->setObjectName(QStringLiteral("GdbConsoleWidget"));
  m_state->chrome.gdbConsoleWidget->setAttribute(Qt::WA_StyledBackground, true);
  m_state->chrome.gdbConsoleWidget->setContentsMargins(0, 0, 0, 0);
  if (QLayout* l = m_state->chrome.gdbConsoleWidget->layout()) {
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
  }
  m_state->chrome.gdbConsoleWidget->setProperty("gl_repl_bound", true);
  connect(m_state->chrome.gdbConsoleWidget, &GdbConsoleWidget::commandEntered, this,
          [this](int rank, const QString& cmd) { if (m_state->debug.coordinator) m_state->debug.coordinator->sendDebuggerCommand(rank, cmd); });
  if (m_state->debug.coordinator) {
    connect(m_state->debug.coordinator, &IBackendCoordinator::debuggerConsoleOutput,
            m_state->chrome.gdbConsoleWidget, &GdbConsoleWidget::appendDebuggerConsoleOutput, Qt::UniqueConnection);
  }
  const bool showMpi = configuredRankCount() > 1 || m_state->debug.remoteAttachSession;
  for (const QString& id : {QStringLiteral("gdbConsoleTargetLabel"), QStringLiteral("gdbConsoleRankCombo")}) {
    if (QWidget* w = m_state->chrome.gdbConsoleWidget->findChild<QWidget*>(id)) w->setVisible(showMpi);
  }
  m_state->chrome.gdbConsoleWidget->reloadStyle();
  return m_state->chrome.gdbConsoleWidget;
}

}  // namespace gridlock::ui
