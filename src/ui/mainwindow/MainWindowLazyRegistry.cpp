/**
 * @file MainWindowLazyRegistry.cpp
 * @brief Core lazy dock/tab materialization lookups, ensure* entry points, and bottom-tab widget builders.
 */

#include "MainWindowLazyRegistry.hpp"

#include "MainWindow.hpp"
#include "MainWindowChromeStyles.hpp"
#include "MainWindowState.hpp"

#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/PluginReportDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/TerminalSessionContainer.hpp"
#include "../docks/git/GitDockWidget.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/MemoryRankDiffCoordinator.hpp"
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
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"

#include <QDockWidget>
#include <QFileInfo>
#include <QFrame>
#include <QLayout>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QTableView>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextEdit>
#include <QTreeView>
#include <QVBoxLayout>
#include <algorithm>

namespace gridlock::ui {

// ---------------------------------------------------------------------------
// Materialization Introspection & Plumbing
// ---------------------------------------------------------------------------

bool MainWindowLazyRegistry::isDockMaterialized(const QString& dockObjectName) const {
  if (dockObjectName == QLatin1String("RegisterViewDock")) return m_state.chrome.registerView != nullptr;
  if (dockObjectName == QLatin1String("ServerRackDock")) return m_state.chrome.serverRackView != nullptr;
  if (dockObjectName == QLatin1String("SymbolsDock")) return m_state.chrome.symbolsDockWidget != nullptr;
  if (dockObjectName == QLatin1String("PluginReportDock")) {
    return m_state.chrome.pluginReportDock != nullptr && m_state.chrome.pluginReportDock->isUiBuilt();
  }
  if (dockObjectName == QLatin1String("ExecutionControlDock")) {
    return m_state.chrome.executionControlDock != nullptr && m_state.chrome.executionControlDock->isUiBuilt();
  }
  auto* dock = m_mw.findChild<QDockWidget*>(dockObjectName);
  return dock != nullptr && !isLazyPlaceholderWidget(dock->widget());
}

bool MainWindowLazyRegistry::isBottomTabMaterialized(const QString& tabObjectName) const {
  if (tabObjectName == QLatin1String("TerminalDock")) return m_state.chrome.terminalDock != nullptr;
  if (tabObjectName == QLatin1String("MemViewDock")) return m_state.chrome.memView != nullptr;
  if (tabObjectName == QLatin1String("ReferenceManualWidget")) return m_state.chrome.referenceManualWidget != nullptr;
  if (tabObjectName == QLatin1String("HpcConsoleDock")) return m_state.chrome.spackManager != nullptr;
  if (tabObjectName == QLatin1String("MpiDiagnosticsWidget")) return m_state.chrome.mpiDiagnosticsWidget != nullptr;
  if (tabObjectName == QLatin1String("OpenMpInspectorWidget")) return m_state.chrome.openMpInspectorWidget != nullptr;
  if (tabObjectName == QLatin1String("OsThreadsView")) return m_state.chrome.osThreadsView != nullptr;
  if (tabObjectName == QLatin1String("CaliperReportWidget")) return m_state.chrome.caliperReportWidget != nullptr;
  if (tabObjectName == QLatin1String("GdbConsoleWidget")) return m_state.chrome.gdbConsoleWidget != nullptr;
  if (tabObjectName == QLatin1String("ExpressionEvaluatorDock")) return m_state.chrome.expressionEvaluatorWidget != nullptr;
  if (tabObjectName == QLatin1String("FindInFilesDock")) return m_state.chrome.findInFilesDock != nullptr;
  if (tabObjectName == QLatin1String("ReferencesResultsWidget")) return m_state.chrome.referencesResultsWidget != nullptr;
  if (tabObjectName == QLatin1String("GitDockWidget")) return m_state.chrome.gitDockWidget != nullptr;
  if (!m_state.chrome.bottomTabs) return false;
  for (int i = 0; i < m_state.chrome.bottomTabs->count(); ++i) {
    QWidget* w = m_state.chrome.bottomTabs->widget(i);
    if (effectiveTabObjectName(w) == tabObjectName) return !isLazyPlaceholderWidget(w);
  }
  return false;
}

void MainWindowLazyRegistry::harmonizeMaterializedTabChrome(QWidget* page) {
  if (!page) return;
  page->setContentsMargins(0, 0, 0, 0);
  if (QLayout* pl = page->layout()) {
    pl->setContentsMargins(0, 0, 0, 0);
    pl->setSpacing(0);
  }
  for (auto* f : page->findChildren<QFrame*>()) {
    if (qobject_cast<QPlainTextEdit*>(f) || qobject_cast<QTextEdit*>(f) ||
        qobject_cast<QTextBrowser*>(f) || qobject_cast<QListWidget*>(f) ||
        qobject_cast<QTreeView*>(f) || qobject_cast<QTableView*>(f)) {
      f->setFrameShape(QFrame::NoFrame);
    }
  }
}

void MainWindowLazyRegistry::bindMaterializedBottomTabHost(QWidget* created) {
  if (!created) return;
  harmonizeMaterializedTabChrome(created);
  if (m_state.chrome.gitPaneLayoutController) {
    const QList<DetachablePaneHost*> hosts =
        m_mw.findChildren<DetachablePaneHost*>(QString(), Qt::FindDirectChildrenOnly);
    for (DetachablePaneHost* h : hosts) {
      if (h && !h->isManagedDock() && h->matchesTabWidgetPage(created)) {
        h->bindMaterializedContent(created);
      }
    }
  }
  m_mw.syncBottomTabsCornerControls();
}

QWidget* MainWindowLazyRegistry::materializeAndBindBottomTab(LazyTabPlaceholder* ph) {
  if (!ph) return nullptr;
  QWidget* created = ph->ensureMaterialized();
  bindMaterializedBottomTabHost(created);
  return created;
}

QWidget* MainWindowLazyRegistry::materializeBottomTabAt(int index) {
  if (!m_state.chrome.bottomTabs || index < 0 || index >= m_state.chrome.bottomTabs->count()) return nullptr;
  QWidget* page = m_state.chrome.bottomTabs->widget(index);
  if (auto* ph = dynamic_cast<LazyTabPlaceholder*>(page)) {
    return materializeAndBindBottomTab(ph);
  }
  return page;
}

QWidget* MainWindowLazyRegistry::materializeBottomTabByName(const QString& targetObjectName) {
  if (targetObjectName.isEmpty() || !m_state.chrome.bottomTabs) return nullptr;
  if (auto ph = m_state.zen.lazyBottomTabs.value(targetObjectName)) {
    return materializeAndBindBottomTab(ph.data());
  }
  for (int i = 0; i < m_state.chrome.bottomTabs->count(); ++i) {
    QWidget* w = m_state.chrome.bottomTabs->widget(i);
    if (effectiveTabObjectName(w) == targetObjectName) return materializeBottomTabAt(i);
  }
  return nullptr;
}

void MainWindowLazyRegistry::materializeVisibleLazyDocksAfterRestore() {
  const auto keys = m_state.zen.lazyDockHosts.keys();
  for (const QString& dockName : keys) {
    auto* dock = m_mw.findChild<QDockWidget*>(dockName);
    auto host = m_state.zen.lazyDockHosts.value(dockName);
    if (dock && host && !dock->isHidden()) {
      (void)host->ensureMaterialized();
    }
  }
}

// ---------------------------------------------------------------------------
// Lazy Dock & Bottom-Tab ensure* Lookup Entry Points
// ---------------------------------------------------------------------------

RegisterView* MainWindowLazyRegistry::ensureRegisterView() {
  if (m_state.chrome.registerView) return m_state.chrome.registerView;
  if (auto host = m_state.zen.lazyDockHosts.value(QStringLiteral("RegisterViewDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_state.chrome.registerView;
}

SymbolsDockWidget* MainWindowLazyRegistry::ensureSymbolsDockWidget() {
  if (m_state.chrome.symbolsDockWidget) return m_state.chrome.symbolsDockWidget;
  if (auto host = m_state.zen.lazyDockHosts.value(QStringLiteral("SymbolsDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_state.chrome.symbolsDockWidget;
}

ServerRackView* MainWindowLazyRegistry::ensureServerRackView() {
  if (m_state.chrome.serverRackView) return m_state.chrome.serverRackView;
  if (auto host = m_state.zen.lazyDockHosts.value(QStringLiteral("ServerRackDock"))) {
    (void)host->ensureMaterialized();
  }
  return m_state.chrome.serverRackView;
}

OpenMpInspectorWidget* MainWindowLazyRegistry::ensureOpenMpInspectorWidget() {
  if (m_state.chrome.openMpInspectorWidget) return m_state.chrome.openMpInspectorWidget;
  (void)materializeBottomTabByName(QStringLiteral("OpenMpInspectorWidget"));
  return m_state.chrome.openMpInspectorWidget;
}

CaliperReportWidget* MainWindowLazyRegistry::ensureCaliperReportWidget() {
  if (m_state.chrome.caliperReportWidget) return m_state.chrome.caliperReportWidget;
  (void)materializeBottomTabByName(QStringLiteral("CaliperReportWidget"));
  return m_state.chrome.caliperReportWidget;
}

OsThreadsView* MainWindowLazyRegistry::ensureOsThreadsView() {
  if (m_state.chrome.osThreadsView) return m_state.chrome.osThreadsView;
  (void)materializeBottomTabByName(QStringLiteral("OsThreadsView"));
  return m_state.chrome.osThreadsView;
}

FindInFilesDockWidget* MainWindowLazyRegistry::ensureFindInFilesDock() {
  if (m_state.chrome.findInFilesDock) return m_state.chrome.findInFilesDock;
  (void)materializeBottomTabByName(QStringLiteral("FindInFilesDock"));
  return m_state.chrome.findInFilesDock;
}

GdbConsoleWidget* MainWindowLazyRegistry::ensureGdbConsoleWidget() {
  if (m_state.chrome.gdbConsoleWidget) return m_state.chrome.gdbConsoleWidget;
  (void)materializeBottomTabByName(QStringLiteral("GdbConsoleWidget"));
  return m_state.chrome.gdbConsoleWidget;
}

ExpressionEvaluatorWidget* MainWindowLazyRegistry::ensureExpressionEvaluatorWidget() {
  if (m_state.chrome.expressionEvaluatorWidget) return m_state.chrome.expressionEvaluatorWidget;
  (void)materializeBottomTabByName(QStringLiteral("ExpressionEvaluatorDock"));
  return m_state.chrome.expressionEvaluatorWidget;
}

MpiDiagnosticsWidget* MainWindowLazyRegistry::ensureMpiDiagnosticsWidget() {
  if (m_state.chrome.mpiDiagnosticsWidget) return m_state.chrome.mpiDiagnosticsWidget;
  (void)materializeBottomTabByName(QStringLiteral("MpiDiagnosticsWidget"));
  return m_state.chrome.mpiDiagnosticsWidget;
}

SpackManager* MainWindowLazyRegistry::ensureHpcConsoleWidget() {
  if (m_state.chrome.spackManager) return m_state.chrome.spackManager;
  (void)materializeBottomTabByName(QStringLiteral("HpcConsoleDock"));
  return m_state.chrome.spackManager;
}

TerminalDockWidget* MainWindowLazyRegistry::ensureTerminalDock() {
  if (m_state.chrome.terminalDock) return m_state.chrome.terminalDock;
  (void)materializeBottomTabByName(QStringLiteral("TerminalDock"));
  return m_state.chrome.terminalDock;
}

ReferenceManualWidget* MainWindowLazyRegistry::ensureReferenceManualWidget() {
  if (m_state.chrome.referenceManualWidget) return m_state.chrome.referenceManualWidget;
  (void)materializeBottomTabByName(QStringLiteral("ReferenceManualWidget"));
  return m_state.chrome.referenceManualWidget;
}

MemView* MainWindowLazyRegistry::ensureMemView() {
  if (m_state.chrome.memView) return m_state.chrome.memView;
  (void)materializeBottomTabByName(QStringLiteral("MemViewDock"));
  return m_state.chrome.memView;
}

GitDockWidget* MainWindowLazyRegistry::ensureGitDockWidget() {
  if (m_state.chrome.gitDockWidget) return m_state.chrome.gitDockWidget;
  (void)materializeBottomTabByName(QStringLiteral("GitDockWidget"));
  return m_state.chrome.gitDockWidget;
}

// ---------------------------------------------------------------------------
// Lazy Bottom-Tab & Tool View Builders
// ---------------------------------------------------------------------------

QWidget* MainWindowLazyRegistry::buildLazyExpressionEvaluatorWidget() {
  if (m_state.chrome.expressionEvaluatorWidget) return m_state.chrome.expressionEvaluatorWidget;
  m_state.chrome.expressionEvaluatorWidget = new ExpressionEvaluatorWidget(m_state.chrome.bottomTabs);
  m_state.chrome.expressionEvaluatorWidget->setObjectName(QStringLiteral("ExpressionEvaluatorDock"));
  auto* emptyEvalTitle = new QWidget(m_state.chrome.expressionEvaluatorWidget);
  emptyEvalTitle->setFixedSize(0, 0);
  m_state.chrome.expressionEvaluatorWidget->setTitleBarWidget(emptyEvalTitle);
  QObject::connect(m_state.chrome.expressionEvaluatorWidget, &ExpressionEvaluatorWidget::evaluateRequested,
                   &m_mw, &MainWindow::evaluateExpressionFromWidget);
  QObject::connect(m_state.chrome.expressionEvaluatorWidget, &ExpressionEvaluatorWidget::watchExpressionRequested,
                   &m_mw, [this](const QString& expr) {
                     const QString trimmed = expr.trimmed();
                     if (trimmed.isEmpty() || !m_state.chrome.differentialGrid) return;
                     m_state.chrome.differentialGrid->addVariableColumn(trimmed);
                     if (m_state.debug.coordinator) m_state.debug.coordinator->registerWatchVariable(trimmed);
                   });
  if (m_state.debug.coordinator) {
    QObject::connect(m_state.debug.coordinator, &IBackendCoordinator::expressionEvaluated,
                     m_state.chrome.expressionEvaluatorWidget, &ExpressionEvaluatorWidget::appendResult,
                     Qt::UniqueConnection);
  }
  const int ranks = (m_state.debug.coordinator && m_state.debug.coordinator->processCount() > 0)
                        ? m_state.debug.coordinator->processCount()
                        : m_mw.configuredRankCount();
  m_state.chrome.expressionEvaluatorWidget->setAvailableRankCount(ranks);
  if (QWidget* w = m_state.chrome.expressionEvaluatorWidget->findChild<QWidget*>(
          QStringLiteral("evaluatorRankCombo"))) {
    w->setVisible(ranks > 1 || m_state.debug.remoteAttachSession);
  }
  m_state.chrome.expressionEvaluatorWidget->reloadStyle();
  return m_state.chrome.expressionEvaluatorWidget;
}

QWidget* MainWindowLazyRegistry::buildLazyMpiDiagnosticsWidget() {
  if (m_state.chrome.mpiDiagnosticsWidget) return m_state.chrome.mpiDiagnosticsWidget;
  m_state.chrome.mpiDiagnosticsWidget = new MpiDiagnosticsWidget(m_state.chrome.bottomTabs);
  m_state.chrome.mpiDiagnosticsWidget->setObjectName(QStringLiteral("MpiDiagnosticsWidget"));
  m_state.chrome.mpiDiagnosticsWidget->setOpenMpTabVisible(false);
  QObject::connect(m_state.chrome.mpiDiagnosticsWidget, &MpiDiagnosticsWidget::jumpToFrameRequested,
                   &m_mw, &MainWindow::onRankSelected);
  if (auto* ca = m_state.chrome.mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
    QObject::connect(ca, &CollectiveAlignmentWidget::jumpToCallerRequested, &m_mw,
                     [this](int repRank, const QString& file, int line) {
                       m_mw.setFocusedRank(repRank);
                       if (!file.isEmpty() && line > 0) (void)m_mw.openFileAtLine(file, line);
                     });
  }
  if (auto* mq = m_state.chrome.mpiDiagnosticsWidget->messageQueueWidget()) {
    QObject::connect(mq, &MpiMessageQueueWidget::openMemoryAtAddressRequested, &m_mw,
                     [this](int rankId, uint64_t addr) {
                       if (addr == 0ULL) return;
                       const int targetRank = (std::max)(0, rankId);
                       m_mw.setFocusedRank(targetRank);
                       if (MemView* mv = ensureMemView()) {
                         mv->setFocusedRank(targetRank);
                         (void)mv->seekToAddress(addr);
                         m_mw.activateBottomTab(mv);
                       }
                     });
  }
  m_mw.bindMpiDiagnosticsWidget(m_state.chrome.mpiDiagnosticsWidget);
  if (m_state.debug.collectiveAnalyzer) {
    if (auto* ca = m_state.chrome.mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
      ca->updateGroups(m_state.debug.collectiveAnalyzer->alignmentGroups(),
                       m_state.debug.collectiveAnalyzer->hasCollectiveMismatch());
    }
  }
  if (m_state.debug.deadlockAnalyzer) {
    QObject::connect(m_state.debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected,
                     m_state.chrome.mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onDeadlockDetected,
                     Qt::UniqueConnection);
    QObject::connect(m_state.debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankCleared,
                     m_state.chrome.mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankCleared,
                     Qt::UniqueConnection);
    QObject::connect(m_state.debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankFinalizingDetected,
                     m_state.chrome.mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankFinalizing,
                     Qt::UniqueConnection);
  }
  if (m_state.debug.coordinator && m_state.debug.coordinator->processCount() > 0) {
    const int ranks = m_state.debug.coordinator->processCount();
    m_state.chrome.mpiDiagnosticsWidget->beginLiveSession(ranks);
    for (int r = 0; r < ranks; ++r) {
      const qint64 livePid = m_state.debug.coordinator->pidForRank(r);
      const auto it = m_state.debug.latestStates.find(r);
      QString stateLabel = QStringLiteral("RUNNING");
      if (it != m_state.debug.latestStates.end()) {
        if (it->second.executionState() == RankExecutionState::Deadlock) stateLabel = QStringLiteral("DEADLOCK");
        else if (it->second.isFinalizing()) stateLabel = QStringLiteral("FINALIZING");
        else if (it->second.isStopped()) stateLabel = QStringLiteral("PAUSED");
        else if (it->second.isExited()) stateLabel = QStringLiteral("EXITED");
      }
      QString fn = (it != m_state.debug.latestStates.end() && !it->second.currentFunction.isEmpty())
                       ? it->second.currentFunction
                       : QStringLiteral("main");
      QString locStr = (it != m_state.debug.latestStates.end() && !it->second.registers.value(16).isEmpty())
                           ? it->second.registers.value(16)
                           : QStringLiteral("0x00000000");
      if (const auto framesIt = m_state.debug.cachedStackFrames.constFind(r);
          framesIt != m_state.debug.cachedStackFrames.constEnd() && !framesIt.value().isEmpty()) {
        const auto& frames = framesIt.value();
        const StackFrameEntry* mpiFrame = &frames.first();
        for (int i = 0; i < (std::min)(static_cast<int>(frames.size()), 8); ++i) {
          if (frames[i].function.startsWith(QLatin1String("MPI_")) ||
              frames[i].function.startsWith(QLatin1String("PMPI_")) ||
              frames[i].function.contains(QLatin1String("barrierWait"))) {
            mpiFrame = &frames[i];
            break;
          }
        }
        if (!mpiFrame->function.isEmpty()) fn = mpiFrame->function;
        locStr = (!mpiFrame->file.isEmpty() && mpiFrame->line > 0)
                     ? QStringLiteral("%1:%2 (0x%3)")
                           .arg(QFileInfo(mpiFrame->file).fileName())
                           .arg(mpiFrame->line)
                           .arg(mpiFrame->address, 8, 16, QChar('0'))
                     : QStringLiteral("0x%1").arg(mpiFrame->address, 8, 16, QChar('0'));
      }
      m_state.chrome.mpiDiagnosticsWidget->updateLiveRankRow(r, livePid, stateLabel, fn, QStringLiteral("LIVE"), locStr,
                                                             ranks);
    }
  }
  if (!m_state.debug.pendingMpiNetworkLogReplay.isEmpty() && m_state.chrome.mpiDiagnosticsWidget->networkLogWidget()) {
    const auto replay = std::move(m_state.debug.pendingMpiNetworkLogReplay);
    m_state.debug.pendingMpiNetworkLogReplay.clear();
    auto* nl = m_state.chrome.mpiDiagnosticsWidget->networkLogWidget();
    for (const auto& entry : replay) {
      if (entry.isError) nl->appendError(entry.text);
      else nl->appendText(entry.tag, entry.text);
    }
  }
  m_state.chrome.mpiDiagnosticsWidget->reloadStyle();
  return m_state.chrome.mpiDiagnosticsWidget;
}

QWidget* MainWindowLazyRegistry::buildLazyHpcConsoleWidget() {
  if (m_state.chrome.spackManager) return m_state.chrome.spackManager;
  m_state.chrome.spackManager = new HpcConsoleWidget(m_state.debug.hpcBackend, m_state.chrome.bottomTabs);
  m_state.chrome.spackManager->setObjectName(QStringLiteral("HpcConsoleDock"));
  m_state.chrome.spackManager->setAttribute(Qt::WA_StyledBackground, true);
  m_state.chrome.spackManager->setContentsMargins(0, 0, 0, 0);
  if (QLayout* l = m_state.chrome.spackManager->layout()) {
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
  m_state.chrome.spackManager->setStyleSheet(
      chrome_styles::hpcConsoleDockStyle(pal, uiStack, codeStack, uiPtStr, codePtStr));
  if (!m_state.debug.pendingSpackConsoleReplay.isEmpty()) {
    const auto replay = std::move(m_state.debug.pendingSpackConsoleReplay);
    m_state.debug.pendingSpackConsoleReplay.clear();
    for (const auto& [msg, isErr] : replay) {
      m_state.chrome.spackManager->appendMessage(msg, isErr);
    }
  }
  return m_state.chrome.spackManager;
}

QWidget* MainWindowLazyRegistry::buildLazyTerminalDock() {
  if (m_state.chrome.terminalDock) return m_state.chrome.terminalDock;
  m_state.chrome.terminalDock = new TerminalSessionContainer(m_state.chrome.bottomTabs);
  m_state.chrome.terminalDock->setObjectName(QStringLiteral("TerminalDock"));
  const QString customWd =
      QString::fromStdString(gridlock::core::ConfigManager::instance().projectSettings().workingDirectory).trimmed();
  const QString effectiveWd = !customWd.isEmpty() ? customWd : m_state.debug.activeWorkspaceDir;
  if (!effectiveWd.isEmpty()) {
    m_state.chrome.terminalDock->setWorkingDirectory(effectiveWd);
  }
  m_state.chrome.terminalDock->reloadStyle();
  return m_state.chrome.terminalDock;
}

QWidget* MainWindowLazyRegistry::buildLazyReferenceManualWidget() {
  if (m_state.chrome.referenceManualWidget) return m_state.chrome.referenceManualWidget;
  m_state.chrome.referenceManualWidget = new ReferenceManualWidget(m_state.chrome.bottomTabs);
  m_state.chrome.referenceManualWidget->setObjectName(QStringLiteral("ReferenceManualWidget"));
  m_state.chrome.referenceManualWidget->reloadStyle();
  return m_state.chrome.referenceManualWidget;
}

QWidget* MainWindowLazyRegistry::buildLazyMemView() {
  if (m_state.chrome.memView) return m_state.chrome.memView;
  m_state.chrome.memView = new MemView(m_state.chrome.bottomTabs);
  m_state.chrome.memView->setObjectName(QStringLiteral("MemViewDock"));
  m_state.chrome.memView->setStructLayoutResolver([this](const QString& typeName) {
    const QString bin = !m_state.debug.loadedBinaryPath.isEmpty() ? m_state.debug.loadedBinaryPath
                                                                  : m_mw.activeTargetBinaryPath();
    return gridlock::core::hpc::DwarfStructLayoutAnalyzer::analyzeStructFromBinary(bin, typeName);
  });
  QObject::connect(m_state.chrome.memView, &MemView::requestMemory, &m_mw, [this](const QString& address, int length) {
    m_mw.seekToAddressOrExpression(address);
    if (m_state.debug.coordinator) m_state.debug.coordinator->readMemory(m_state.debug.focusedRank, address, length);
  });
  QObject::connect(m_state.chrome.memView, &MemView::bytesPatched, &m_mw,
                   [this](uint64_t addr, const QByteArray& bytes) {
                     if (m_state.debug.elfInspector && m_state.debug.elfInspector->isValid()) {
                       m_state.debug.elfInspector->writeVirtualMemory(addr, bytes);
                     }
                     if (m_state.debug.coordinator &&
                         (m_state.debug.debugSessionActive || m_state.debug.coordinator->processCount() > 0)) {
                       m_state.debug.coordinator->writeMemory(m_mw.activeSteppingRank(), addr, bytes);
                     }
                   });
  if (!m_state.chrome.memDiffCoordinator) {
    m_state.chrome.memDiffCoordinator = new MemoryRankDiffCoordinator(&m_mw);
    m_state.chrome.memDiffCoordinator->setRegisterResolver(
        [this](int rank, const QString& rawExpr, bool* okOut) -> uint64_t {
          if (okOut) *okOut = false;
          const QString expr = rawExpr.trimmed();
          if (!expr.startsWith(QLatin1Char('$')) || !m_state.debug.latestStates.count(rank)) return 0ULL;
          static const QHash<QString, int> kRegSlots = {
              {QStringLiteral("rax"), 0},  {QStringLiteral("rbx"), 1},  {QStringLiteral("rcx"), 2},
              {QStringLiteral("rdx"), 3},  {QStringLiteral("rsi"), 4},  {QStringLiteral("rdi"), 5},
              {QStringLiteral("rbp"), 6},  {QStringLiteral("fp"), 6},   {QStringLiteral("rsp"), 7},
              {QStringLiteral("sp"), 7},   {QStringLiteral("rip"), 16}, {QStringLiteral("pc"), 16}};
          const int slot = kRegSlots.value(expr.mid(1).toLower(), -1);
          if (slot < 0) return 0ULL;
          const QString tok = m_state.debug.latestStates[rank].registers.value(slot).section(QLatin1Char(' '), 0, 0);
          bool regOk = false;
          const uint64_t rv =
              tok.mid(tok.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(&regOk, 16);
          if (regOk && rv != 0ULL) {
            if (okOut) *okOut = true;
            return rv;
          }
          return 0ULL;
        });
    m_state.chrome.memDiffCoordinator->setRankStoppedCheck([this](int rank) -> bool {
      const auto it = m_state.debug.latestStates.find(rank);
      return it != m_state.debug.latestStates.end() && it->second.isStopped();
    });
    QObject::connect(m_state.chrome.memDiffCoordinator, &MemoryRankDiffCoordinator::diffCompleted,
                     m_state.chrome.memView, &MemView::displayTabbedMemoryDiff);
  }
  m_state.chrome.memDiffCoordinator->setBackendCoordinator(m_state.debug.coordinator);
  QObject::connect(m_state.chrome.memView, &MemView::requestTabbedMemoryDiff, &m_mw,
                   [this](const MemoryDiffRequest& req) {
                     if (!m_state.chrome.memDiffCoordinator) return;
                     m_state.chrome.memDiffCoordinator->setBackendCoordinator(m_state.debug.coordinator);
                     (void)m_state.chrome.memDiffCoordinator->startComparison(req);
                   });
  QObject::connect(m_state.chrome.memView, &MemView::sendToCalculatorRequested, &m_mw,
                   &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
  QObject::connect(m_state.chrome.memView, &MemView::rankSelected, &m_mw, &MainWindow::setFocusedRank,
                   Qt::UniqueConnection);
  m_mw.bindLiveMemViewHandlers();
  const int effRanks = (m_state.debug.coordinator && m_state.debug.coordinator->processCount() > 0)
                           ? m_state.debug.coordinator->processCount()
                           : m_mw.configuredRankCount();
  m_state.chrome.memView->setFocusedRank(m_state.debug.focusedRank, effRanks);
  if (m_state.debug.coordinator &&
      (m_state.debug.debugSessionActive || m_state.debug.coordinator->processCount() > 0)) {
    const int rk = m_state.debug.focusedRank;
    m_state.chrome.memView->setSourceModeLabel(
        QStringLiteral("LIVE RANK %1 (PID %2)").arg(rk).arg(m_state.debug.coordinator->pidForRank(rk)));
  } else if (m_state.debug.elfInspector && m_state.debug.elfInspector->isValid()) {
    m_state.chrome.memView->setSourceModeLabel(
        QStringLiteral("STATIC ELF: %1").arg(QFileInfo(m_state.debug.loadedBinaryPath).fileName()));
  }
  if (m_state.chrome.gitPaneLayoutController) {
    if (DetachablePaneHost* memHost =
            m_state.chrome.gitPaneLayoutController->paneHost(QStringLiteral("memory.view"))) {
      memHost->bindMaterializedContent(m_state.chrome.memView);
      m_state.chrome.memView->setDetachablePaneHost(memHost);
    }
  }
  m_state.chrome.memView->reloadStyle();
  return m_state.chrome.memView;
}

QWidget* MainWindowLazyRegistry::buildLazyGitDockWidget() {
  if (m_state.chrome.gitDockWidget) return m_state.chrome.gitDockWidget;
  m_state.chrome.gitDockWidget = new GitDockWidget(m_state.chrome.bottomTabs);
  m_state.chrome.gitDockWidget->setObjectName(QStringLiteral("GitDockWidget"));
  const QString wsRoot = !m_state.debug.activeWorkspaceDir.isEmpty()
                             ? m_state.debug.activeWorkspaceDir
                             : (m_state.chrome.projectExplorerWidget ? m_state.chrome.projectExplorerWidget->rootPath()
                                                                     : QString());
  if (!wsRoot.isEmpty()) m_state.chrome.gitDockWidget->setRepositoryRoot(wsRoot);
  QObject::connect(m_state.chrome.gitDockWidget, &GitDockWidget::openFileRequested, &m_mw,
                   [this](const QString& absFilePath) {
                     if (!absFilePath.isEmpty() && QFileInfo::exists(absFilePath)) {
                       m_mw.loadSourceFile(absFilePath);
                     }
                   });
  QObject::connect(m_state.chrome.gitDockWidget, &GitDockWidget::openWorktreeRequested, &m_mw,
                   [this](const QString& worktreePath) {
                     if (!worktreePath.isEmpty()) (void)m_mw.switchWorkspaceDirectory(worktreePath);
                   });
  QObject::connect(m_state.chrome.gitDockWidget, &GitDockWidget::initRepoRequested, &m_mw,
                   [this]() { m_mw.openGitSetupConfigDialog(0); });
  QObject::connect(m_state.chrome.gitDockWidget, &GitDockWidget::cloneRepoRequested, &m_mw,
                   [this]() { m_mw.openGitSetupConfigDialog(0); });
  if (m_state.chrome.gitPaneLayoutController) {
    m_state.chrome.gitDockWidget->registerPanesWith(m_state.chrome.gitPaneLayoutController);
  }
  m_state.chrome.gitDockWidget->reloadStyle();
  return m_state.chrome.gitDockWidget;
}

}  // namespace gridlock::ui
