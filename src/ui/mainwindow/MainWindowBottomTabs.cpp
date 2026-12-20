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
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/TerminalSessionContainer.hpp"
#include "../views/memory/MemView.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/ReferenceManualWidget.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiMessageQueueWidget.hpp"

#include <QPointer>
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

}  // namespace gridlock::ui
