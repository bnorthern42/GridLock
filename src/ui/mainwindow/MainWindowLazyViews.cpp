/**
 * @file MainWindowLazyViews.cpp
 * @brief Public on-demand MainWindow accessors and HPC/console lazy view factories for `MainWindowLazyRegistry`.
 */

#include "MainWindow.hpp"
#include "MainWindowLazyRegistry.hpp"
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
#include "../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/plugins/ui_surfaces/DeclarativeUiRegistry.hpp"
#include "../../core/utils/SearchEverywhereEngine.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/TerminalSessionContainer.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/mpi/MpiCartesianGridWidget.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/threads/OsThreadsView.hpp"
#include "../widgets/CaliperReportWidget.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/caliper/CaliperProfileModel.hpp"
#include "../widgets/caliper/CaliperProfilerView.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"

namespace gridlock::ui {

namespace plugin_surfaces {
CaliperRun convertPluginProfileDatasetToCaliperRun(const gridlock::core::plugins::PluginProfileDataset& ds);
}  // namespace plugin_surfaces

// ---------------------------------------------------------------------------
// Public MainWindow Forwarding Accessors -> MainWindowLazyRegistry
// ---------------------------------------------------------------------------

bool MainWindow::isDockMaterialized(const QString& dockObjectName) const {
  return m_state->lazyRegistry->isDockMaterialized(dockObjectName);
}

bool MainWindow::isBottomTabMaterialized(const QString& tabObjectName) const {
  return m_state->lazyRegistry->isBottomTabMaterialized(tabObjectName);
}

ServerRackView* MainWindow::serverRackView() { return m_state->lazyRegistry->ensureServerRackView(); }
MpiCartesianGridWidget* MainWindow::serverRackCartesianGrid() {
  (void)m_state->lazyRegistry->ensureServerRackView();
  return m_state->chrome.serverRackCartGrid;
}
DisassemblyView* MainWindow::disassemblyView() { return m_state->lazyRegistry->ensureDisassemblyView(); }
ReferenceManualWidget* MainWindow::referenceManualWidget() { return m_state->lazyRegistry->ensureReferenceManualWidget(); }
TerminalDockWidget* MainWindow::terminalDock() { return m_state->lazyRegistry->ensureTerminalDock(); }
TerminalSessionContainer* MainWindow::terminalSessionContainer() {
  return qobject_cast<TerminalSessionContainer*>(m_state->lazyRegistry->ensureTerminalDock());
}
const TerminalSessionContainer* MainWindow::terminalSessionContainer() const noexcept {
  return qobject_cast<const TerminalSessionContainer*>(m_state->chrome.terminalDock);
}
GdbConsoleWidget* MainWindow::gdbConsoleWidget() { return m_state->lazyRegistry->ensureGdbConsoleWidget(); }
MemView* MainWindow::memView() { return m_state->lazyRegistry->ensureMemView(); }
RegisterView* MainWindow::registerView() { return m_state->lazyRegistry->ensureRegisterView(); }
SymbolsDockWidget* MainWindow::symbolsDockWidget() { return m_state->lazyRegistry->ensureSymbolsDockWidget(); }
MpiDiagnosticsWidget* MainWindow::mpiDiagnosticsWidget() { return m_state->lazyRegistry->ensureMpiDiagnosticsWidget(); }
OpenMpInspectorWidget* MainWindow::openMpInspectorWidget() { return m_state->lazyRegistry->ensureOpenMpInspectorWidget(); }
CaliperReportWidget* MainWindow::caliperReportWidget() { return m_state->lazyRegistry->ensureCaliperReportWidget(); }
FindInFilesDockWidget* MainWindow::findInFilesDock() { return m_state->lazyRegistry->ensureFindInFilesDock(); }
ExpressionEvaluatorWidget* MainWindow::expressionEvaluatorWidget() {
  return m_state->lazyRegistry->ensureExpressionEvaluatorWidget();
}

void MainWindow::openTerminal() {
  if (auto* term = m_state->lazyRegistry->ensureTerminalDock()) {
    activateBottomTab(term);
    term->ensureShellStarted();
    term->setFocus();
  }
}

void MainWindow::openMemoryView() {
  if (auto* mv = m_state->lazyRegistry->ensureMemView()) {
    activateBottomTab(mv);
    mv->setFocus();
  }
}

void MainWindow::openReferenceManual() {
  if (auto* ref = m_state->lazyRegistry->ensureReferenceManualWidget()) {
    activateBottomTab(ref);
    ref->ensureDocsetsInitialized();
    ref->setFocus();
  }
}

// ---------------------------------------------------------------------------
// Lazy HPC & Concurrency View Factories (MainWindowLazyRegistry)
// ---------------------------------------------------------------------------

QWidget* MainWindowLazyRegistry::buildLazyServerRackContainer() {
  if (m_state.chrome.serverRackView) return m_state.chrome.serverRackView->parentWidget();
  const int commCtrlMinH = (std::max)(22, QFontMetrics(gridlock::core::ThemeManager::uiFont()).height() + 6);
  auto* rackContainer = new QWidget(&m_mw);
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

  m_state.chrome.serverRackView = new ServerRackView(rackContainer);
  m_state.chrome.serverRackView->setObjectName(QStringLiteral("ServerRackViewWidget"));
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
    QObject::connect(b, &QToolButton::toggled, &m_mw, [this, filterKey](bool on) {
      if (on && m_state.chrome.serverRackView) m_state.chrome.serverRackView->setStateFilter(filterKey);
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
  auto* rackCommLabel = new QLabel(MainWindow::tr("Comm:"), rackFilterBar);
  rackCommLabel->setObjectName(QStringLiteral("serverRackCommFilterLabel"));
  m_state.chrome.serverRackCommCombo = new QComboBox(rackFilterBar);
  m_state.chrome.serverRackCommCombo->setObjectName(QStringLiteral("serverRackCommFilterCombo"));
  m_state.chrome.serverRackCommCombo->setToolTip(MainWindow::tr("Filter Server Rack ranks by MPI communicator and show Cartesian topology"));
  m_state.chrome.serverRackCommCombo->setMinimumHeight(commCtrlMinH);
  m_state.chrome.serverRackCommCombo->setMinimumContentsLength(8);
  m_state.chrome.serverRackCommCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_state.chrome.serverRackCommCombo->addItem(MainWindow::tr("All (MPI_COMM_WORLD)"), QStringLiteral("MPI_COMM_WORLD"));
  QObject::connect(m_state.chrome.serverRackCommCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &m_mw, [this](int idx) {
    if (!m_state.chrome.serverRackCommCombo || idx < 0) return;
    m_mw.applyServerRackCommunicatorFilter(m_state.chrome.serverRackCommCombo->itemData(idx).toString());
  });
  rackCommRow->addWidget(rackCommLabel);
  rackCommRow->addWidget(m_state.chrome.serverRackCommCombo, 1);
  rackFilterOuter->addLayout(rackCommRow);
  rackLayout->addWidget(rackFilterBar);
  rackLayout->addWidget(m_state.chrome.serverRackView, 1);

  m_state.chrome.serverRackCartGrid = new MpiCartesianGridWidget(rackContainer);
  m_state.chrome.serverRackCartGrid->setObjectName(QStringLiteral("serverRackCartesianGrid"));
  m_state.chrome.serverRackCartGrid->setMaximumHeight(140);
  QObject::connect(m_state.chrome.serverRackCartGrid, &MpiCartesianGridWidget::rankSelected, &m_mw, [this](int worldRank) {
    if (m_state.chrome.serverRackView) m_state.chrome.serverRackView->selectRank(worldRank);
    m_mw.setFocusedRank(worldRank);
  });
  rackLayout->addWidget(m_state.chrome.serverRackCartGrid);

  m_state.chrome.rackCollectiveWidget = new CollectiveAlignmentWidget(rackContainer);
  m_state.chrome.rackCollectiveWidget->setObjectName(QStringLiteral("serverRackCollectiveMatrix"));
  m_state.chrome.rackCollectiveWidget->setMaximumHeight(110);
  m_state.chrome.rackCollectiveWidget->setVisible(false);
  QObject::connect(m_state.chrome.rackCollectiveWidget, &CollectiveAlignmentWidget::jumpToCallerRequested,
                   &m_mw, [this](int repRank, const QString& file, int line) {
                     m_mw.setFocusedRank(repRank);
                     if (!file.isEmpty() && line > 0) (void)m_mw.openFileAtLine(file, line);
                   });
  rackLayout->addWidget(m_state.chrome.rackCollectiveWidget);

  QObject::connect(m_state.chrome.serverRackView, &ServerRackView::ranksUpdated, &m_mw, [this](const QHash<int, uint64_t>& rankPcMap) {
    if (m_state.chrome.disassemblyView) m_state.chrome.disassemblyView->setRankAddresses(rankPcMap);
    if (m_state.chrome.serverRackCartGrid && m_state.chrome.serverRackView) {
      m_state.chrome.serverRackCartGrid->setRankStateStrings(m_state.chrome.serverRackView->rankStateStrings());
    }
  });
  QObject::connect(m_state.chrome.serverRackView, &ServerRackView::rankSelected, &m_mw, [this](int rankId, uint64_t) {
    m_mw.onRankSelected(rankId);
    if (m_state.chrome.disassemblyView) m_state.chrome.disassemblyView->setSelectedRank(rankId);
    if (m_state.chrome.serverRackCartGrid) m_state.chrome.serverRackCartGrid->setSelectedWorldRank(rankId);
  });
  QObject::connect(m_state.chrome.serverRackView, &ServerRackView::pauseRankRequested, &m_mw, [this](int rankId) {
    m_mw.setFocusedRank(rankId);
    if (m_state.debug.coordinator) m_state.debug.coordinator->pauseRank(rankId);
  });
  QObject::connect(m_state.chrome.serverRackView, &ServerRackView::continueRankRequested, &m_mw, [this](int rankId) {
    m_mw.setFocusedRank(rankId);
    if (m_state.debug.coordinator) m_state.debug.coordinator->continueExecution(rankId + 1);
  });
  QObject::connect(m_state.chrome.serverRackView, &ServerRackView::isolateRankScopeRequested, &m_mw, [this](int rankId) {
    m_mw.setFocusedRank(rankId);
    m_mw.setExecutionScopeAllRanks(false);
  });
  QObject::connect(m_state.chrome.serverRackView, &ServerRackView::openMemoryAtRankRequested, &m_mw, [this](int rankId) {
    m_mw.setFocusedRank(rankId);
    if (MemView* mv = ensureMemView()) {
      mv->setFocusedRank(rankId);
      m_mw.activateBottomTab(mv);
      mv->setFocus();
    }
  });

  if (!m_state.debug.latestStates.empty()) {
    QList<RankState> snapshot;
    snapshot.reserve(static_cast<qsizetype>(m_state.debug.latestStates.size()));
    for (const auto& [rk, st] : m_state.debug.latestStates) {
      RankState copy = st;
      copy.rankId = rk;
      snapshot.append(std::move(copy));
    }
    std::sort(snapshot.begin(), snapshot.end(),
              [](const RankState& a, const RankState& b) { return a.rankId < b.rankId; });
    m_state.chrome.serverRackView->updateRanks(snapshot);
    if (m_state.debug.focusedRank >= 0) {
      const QSignalBlocker sb(m_state.chrome.serverRackView);
      (void)m_state.chrome.serverRackView->selectRank(m_state.debug.focusedRank);
    }
  } else {
    m_state.chrome.serverRackView->setSessionIdle(m_mw.configuredRankCount());
  }
  if (m_state.debug.pluginManager && m_state.debug.pluginManager->hostBridge()) {
    m_state.chrome.serverRackView->setPluginHostBridge(m_state.debug.pluginManager->hostBridge());
  }
  if (m_state.debug.collectiveAnalyzer && m_state.chrome.rackCollectiveWidget) {
    m_state.chrome.rackCollectiveWidget->updateGroups(m_state.debug.collectiveAnalyzer->alignmentGroups(),
                                                      m_state.debug.collectiveAnalyzer->hasCollectiveMismatch());
  }
  if (m_state.debug.queueAnalyzer && m_state.chrome.rackCollectiveWidget) {
    const auto snap = m_state.debug.queueAnalyzer->snapshot();
    m_state.chrome.rackCollectiveWidget->updateSemanticValidation(snap.collectiveFindings, snap.lateRank);
  }
  if (m_state.chrome.rackCollectiveWidget) {
    m_state.chrome.rackCollectiveWidget->setVisible(
        m_state.chrome.rackCollectiveWidget->groupRowCount() > 0 ||
        m_state.chrome.rackCollectiveWidget->semanticFindingCount() > 0 ||
        m_state.chrome.rackCollectiveWidget->lateRankId() >= 0);
  }
  {
    const auto subKind = m_mw.activeExecutionSubGroupKind();
    if (subKind != gridlock::core::hpc::RankSubGroupKind::AllRanks &&
        subKind != gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
      m_state.chrome.serverRackView->setRankSubsetFilter(m_mw.activeExecutionSubGroupRanks());
    }
  }
  if (m_state.chrome.serverRackCartGrid) {
    m_state.chrome.serverRackCartGrid->setRankStateStrings(m_state.chrome.serverRackView->rankStateStrings());
    m_state.chrome.serverRackCartGrid->setSelectedWorldRank(m_state.debug.focusedRank);
  }
  m_mw.syncCommunicatorViews();
  m_state.chrome.serverRackView->reloadStyle();
  m_state.chrome.serverRackCartGrid->reloadStyle();
  m_state.chrome.rackCollectiveWidget->reloadStyle();
  return rackContainer;
}

QWidget* MainWindowLazyRegistry::buildLazyCaliperReportWidget() {
  if (m_state.chrome.caliperReportWidget) return m_state.chrome.caliperReportWidget;
  m_state.chrome.caliperReportWidget = new CaliperReportWidget(m_state.chrome.bottomTabs);
  m_state.chrome.caliperReportWidget->setObjectName(QStringLiteral("CaliperReportWidget"));
  if (m_state.debug.pluginManager && m_state.debug.pluginManager->hostBridge() &&
      m_state.debug.pluginManager->hostBridge()->uiRegistry() &&
      m_state.chrome.caliperReportWidget->profilerView()) {
    if (const auto lastDs = m_state.debug.pluginManager->hostBridge()->uiRegistry()->lastProfileDataset();
        lastDs.has_value()) {
      const CaliperRun run = plugin_surfaces::convertPluginProfileDatasetToCaliperRun(*lastDs);
      if (lastDs->appendComparison) {
        m_state.chrome.caliperReportWidget->profilerView()->addComparisonRunData(run);
      } else {
        m_state.chrome.caliperReportWidget->profilerView()->setPrimaryRun(run);
      }
    }
  }
  m_state.chrome.caliperReportWidget->reloadStyle();
  return m_state.chrome.caliperReportWidget;
}

QWidget* MainWindowLazyRegistry::buildLazyOpenMpInspectorWidget() {
  if (m_state.chrome.openMpInspectorWidget) return m_state.chrome.openMpInspectorWidget;
  m_state.chrome.openMpInspectorWidget = new OpenMpInspectorWidget(m_state.chrome.bottomTabs);
  m_state.chrome.openMpInspectorWidget->setObjectName(QStringLiteral("OpenMpInspectorWidget"));
  const QPointer<MainWindow> self(&m_mw);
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
  QObject::connect(m_state.chrome.openMpInspectorWidget, &OpenMpInspectorWidget::focusThreadRequested, &m_mw, focusOpenMpThread);
  QObject::connect(m_state.chrome.openMpInspectorWidget, &OpenMpInspectorWidget::jumpToStragglerRequested, &m_mw, focusOpenMpThread);
  QObject::connect(m_state.chrome.openMpInspectorWidget, &OpenMpInspectorWidget::taskCreationFrameActivated, &m_mw,
                   [this](const QString& file, int line, quint64 addr) {
                     if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) (void)m_mw.openFileAtLine(file, line);
                     if (m_state.chrome.disassemblyView && addr != 0ULL) m_state.chrome.disassemblyView->setCurrentAddress(addr);
                   });
  QObject::connect(m_state.chrome.openMpInspectorWidget, &OpenMpInspectorWidget::syncTeamThreadsRequested, &m_mw,
                   [this](quint64 teamId, const QVector<int>& tids) {
                     bool lockCleared = false;
                     if (m_state.debug.coordinator) {
                       QString lockErr;
                       lockCleared = m_state.debug.coordinator->setSchedulerLockingMode(QStringLiteral("off"), &lockErr);
                       if (!tids.isEmpty()) m_state.debug.coordinator->selectStackFrame(m_state.debug.focusedRank, tids.first(), 0);
                     }
                     if (m_mw.statusBar()) {
                       const QString suffix = lockCleared ? QStringLiteral("; scheduler-locking off") : QString();
                       m_mw.statusBar()->showMessage(
                           QStringLiteral("Aligned OpenMP Team #%1 (%2 thread(s)%3)").arg(teamId).arg(tids.size()).arg(suffix),
                           3500);
                     }
                   });
  QObject::connect(m_state.chrome.openMpInspectorWidget, &OpenMpInspectorWidget::openMpDeadlockDetected, &m_mw,
                   [this](const gridlock::core::hpc::OmpDeadlockFinding& finding) {
                     const QString msg = QStringLiteral("[OpenMP Deadlock] %1 (threads=%2)")
                                             .arg(finding.summary.isEmpty() ? QStringLiteral("Possible OpenMP deadlock detected")
                                                                            : finding.summary)
                                             .arg(finding.involvedThreadIds.size());
                     if (auto* nl = m_mw.networkLog()) nl->appendError(msg + QLatin1Char('\n'));
                     m_mw.appendProgramOutput(m_state.debug.focusedRank, msg, true);
                     m_mw.flushProgramOutputBatch();
                     if (m_mw.statusBar()) m_mw.statusBar()->showMessage(msg, 6000);
                   });
  if (const auto thIt = m_state.debug.cachedThreads.constFind(m_state.debug.focusedRank);
      thIt != m_state.debug.cachedThreads.constEnd() && !thIt.value().isEmpty()) {
    QHash<int, QVector<StackFrameEntry>> stacksByTid;
    const auto focusedFrames = m_state.debug.cachedStackFrames.value(m_state.debug.focusedRank);
    for (const auto& th : thIt.value()) {
      if (th.isCurrent && !focusedFrames.isEmpty()) stacksByTid.insert(th.threadId, focusedFrames);
    }
    const qint64 livePid = m_state.debug.coordinator ? m_state.debug.coordinator->pidForRank(m_state.debug.focusedRank) : 0;
    const QString binPath = m_state.debug.coordinator ? m_state.debug.coordinator->currentBinaryPath() : QString();
    const bool hasOmpRuntime = gridlock::core::hpc::OmpdInspector::detectOpenMpRuntimeForTarget(binPath, livePid);
    m_state.chrome.openMpInspectorWidget->setTargetProcessId(hasOmpRuntime ? livePid : 0);
    m_state.chrome.openMpInspectorWidget->updateFromDebuggerThreads(thIt.value(), stacksByTid, hasOmpRuntime);
  }
  m_state.chrome.openMpInspectorWidget->reloadStyle();
  return m_state.chrome.openMpInspectorWidget;
}

QWidget* MainWindowLazyRegistry::buildLazyOsThreadsView() {
  if (m_state.chrome.osThreadsView) return m_state.chrome.osThreadsView;
  m_state.chrome.osThreadsView = new OsThreadsView(m_state.chrome.bottomTabs);
  m_state.chrome.osThreadsView->setObjectName(QStringLiteral("OsThreadsView"));
  const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
  m_state.chrome.osThreadsView->setTracingEnabled(ps.enablePthreadTracing);
  QObject::connect(m_state.chrome.osThreadsView, &OsThreadsView::tracingToggled, &m_mw, [this](bool enabled) {
    auto proj = gridlock::core::ConfigManager::instance().loadProjectSettings();
    proj.enablePthreadTracing = enabled;
    gridlock::core::ConfigManager::instance().saveProjectSettings(proj);
    if (m_mw.statusBar()) {
      m_mw.statusBar()->showMessage(
          enabled ? MainWindow::tr("Pthread contention tracing (LD_PRELOAD) enabled for next launch.")
                  : MainWindow::tr("Pthread contention tracing disabled."),
          3000);
    }
  });
  QObject::connect(m_state.chrome.osThreadsView, &OsThreadsView::focusThreadRequested, &m_mw,
                   [this](int rank, qint64, int debuggerThreadId) {
                     if (m_state.debug.coordinator && debuggerThreadId > 0) {
                       m_state.debug.coordinator->selectStackFrame(rank, debuggerThreadId, 0);
                     }
                   });
  QObject::connect(m_state.chrome.osThreadsView, &OsThreadsView::refreshRequested, &m_mw, [this]() {
    if (!m_state.chrome.osThreadsView) return;
    if (m_state.debug.coordinator && m_state.debug.coordinator->processCount() > 0) {
      m_state.debug.coordinator->requestStackAndThreads(m_state.debug.focusedRank);
    }
    QList<int> ranks = m_state.debug.cachedThreads.keys();
    std::sort(ranks.begin(), ranks.end());
    for (int rk : ranks) {
      m_state.chrome.osThreadsView->updateFromDebuggerThreads(rk, m_state.debug.cachedThreads.value(rk));
    }
  });
  QString activeTraceFile;
  if (auto* gdbCoord = dynamic_cast<GdbRankCoordinator*>(m_state.debug.coordinator)) {
    activeTraceFile = gdbCoord->activePthreadTraceFile();
  }
  if (activeTraceFile.isEmpty()) activeTraceFile = m_state.debug.lastNonDebugPthreadTraceFile;
  if (!activeTraceFile.isEmpty()) {
    m_state.chrome.osThreadsView->setTraceFilePath(activeTraceFile);
  }
  QList<int> threadRanks = m_state.debug.cachedThreads.keys();
  std::sort(threadRanks.begin(), threadRanks.end());
  for (int rk : threadRanks) {
    m_state.chrome.osThreadsView->updateFromDebuggerThreads(rk, m_state.debug.cachedThreads.value(rk));
  }
  m_state.chrome.osThreadsView->reloadStyle();
  return m_state.chrome.osThreadsView;
}

// ---------------------------------------------------------------------------
// Lazy Bottom-Console Tab Factories
// ---------------------------------------------------------------------------

QWidget* MainWindowLazyRegistry::buildLazyFindInFilesDock() {
  if (m_state.chrome.findInFilesDock) return m_state.chrome.findInFilesDock;
  m_state.chrome.findInFilesDock = new FindInFilesDockWidget(m_state.chrome.bottomTabs);
  m_state.chrome.findInFilesDock->setWorkspaceRootResolver([this]() -> QString {
    QString explorerRoot = m_state.chrome.projectExplorerWidget ? m_state.chrome.projectExplorerWidget->rootPath() : QString();
    if (explorerRoot.isEmpty() && !m_state.debug.currentFile.isEmpty() && QFileInfo::exists(m_state.debug.currentFile)) {
      explorerRoot = QFileInfo(m_state.debug.currentFile).absolutePath();
    }
    return gridlock::core::utils::SearchEverywhereEngine::resolveWorkspaceRoot(
        m_state.debug.activeWorkspaceDir, explorerRoot);
  });
  QObject::connect(m_state.chrome.findInFilesDock, &FindInFilesDockWidget::navigateToMatchRequested, &m_mw,
                   [this](const QString& absPath, int line, int col) { (void)m_mw.openFileAtLine(absPath, line, col + 1); });
  QObject::connect(m_state.chrome.findInFilesDock, &FindInFilesDockWidget::filesModified, &m_mw, [this](const QStringList& paths) {
    if (m_state.chrome.editorTabManager) m_state.chrome.editorTabManager->syncFilesFromDisk(paths);
  });
  m_state.chrome.findInFilesDock->reloadStyle();
  return m_state.chrome.findInFilesDock;
}

QWidget* MainWindowLazyRegistry::buildLazyGdbConsoleWidget() {
  if (m_state.chrome.gdbConsoleWidget) return m_state.chrome.gdbConsoleWidget;
  m_state.chrome.gdbConsoleWidget = new GdbConsoleWidget(m_state.chrome.bottomTabs);
  m_state.chrome.gdbConsoleWidget->setObjectName(QStringLiteral("GdbConsoleWidget"));
  m_state.chrome.gdbConsoleWidget->setAttribute(Qt::WA_StyledBackground, true);
  m_state.chrome.gdbConsoleWidget->setContentsMargins(0, 0, 0, 0);
  if (QLayout* l = m_state.chrome.gdbConsoleWidget->layout()) {
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
  }
  m_state.chrome.gdbConsoleWidget->setProperty("gl_repl_bound", true);
  QObject::connect(m_state.chrome.gdbConsoleWidget, &GdbConsoleWidget::commandEntered, &m_mw,
                   [this](int rank, const QString& cmd) {
                     if (m_state.debug.coordinator) m_state.debug.coordinator->sendDebuggerCommand(rank, cmd);
                   });
  if (m_state.debug.coordinator) {
    QObject::connect(m_state.debug.coordinator, &IBackendCoordinator::debuggerConsoleOutput,
                     m_state.chrome.gdbConsoleWidget, &GdbConsoleWidget::appendDebuggerConsoleOutput,
                     Qt::UniqueConnection);
    if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_state.debug.coordinator)) {
      QObject::connect(gdbCoord, &gridlock::GdbRankCoordinator::gdbOutputReceived,
                       m_state.chrome.gdbConsoleWidget, &GdbConsoleWidget::appendGdbOutput,
                       Qt::UniqueConnection);
      QObject::connect(gdbCoord, &gridlock::GdbRankCoordinator::commandSentToGdb,
                       m_state.chrome.gdbConsoleWidget, &GdbConsoleWidget::appendGdbInput,
                       Qt::UniqueConnection);
      QObject::connect(m_state.chrome.gdbConsoleWidget, &GdbConsoleWidget::completionRequested,
                       gdbCoord, &gridlock::GdbRankCoordinator::requestConsoleCompletions,
                       Qt::UniqueConnection);
      QObject::connect(gdbCoord, &IBackendCoordinator::consoleCompletionsReady,
                       m_state.chrome.gdbConsoleWidget, &GdbConsoleWidget::onConsoleCompletionsReady,
                       Qt::UniqueConnection);
    }
    if (const int liveRanks = m_state.debug.coordinator->processCount(); liveRanks > 0) {
      m_state.chrome.gdbConsoleWidget->ensureRankCount(liveRanks);
    }
  }
  const int effRanks = (m_state.debug.coordinator && m_state.debug.coordinator->processCount() > 0)
                           ? m_state.debug.coordinator->processCount()
                           : m_mw.configuredRankCount();
  const bool showMpi = effRanks > 1 || m_state.debug.remoteAttachSession;
  for (const QString& id : {QStringLiteral("gdbConsoleTargetLabel"), QStringLiteral("gdbConsoleRankCombo")}) {
    if (QWidget* w = m_state.chrome.gdbConsoleWidget->findChild<QWidget*>(id)) w->setVisible(showMpi);
  }
  if (!m_state.debug.pendingGdbConsoleReplay.isEmpty()) {
    const auto replay = std::move(m_state.debug.pendingGdbConsoleReplay);
    m_state.debug.pendingGdbConsoleReplay.clear();
    for (const auto& entry : replay) {
      if (entry.isConsoleOutput) {
        m_state.chrome.gdbConsoleWidget->appendDebuggerConsoleOutput(entry.rank, entry.text, entry.isErr);
      } else if (entry.isInput) {
        m_state.chrome.gdbConsoleWidget->appendGdbInput(entry.rank, entry.text);
      } else {
        m_state.chrome.gdbConsoleWidget->appendGdbOutput(entry.rank, entry.text);
      }
    }
  }
  m_state.chrome.gdbConsoleWidget->reloadStyle();
  return m_state.chrome.gdbConsoleWidget;
}

}  // namespace gridlock::ui
