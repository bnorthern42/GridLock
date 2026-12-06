/**
 * @file test_execution_control_integration.cpp
 * @brief Integration tests for honest checkpoint safety state (`Not Evaluated`),
 *        event-triggered rolling per-rank CoW checkpoints (`ActionPipeline` -> `CheckpointManager`),
 *        and embedded `SignalDispositionPage`, `ExecutionScopePage`, and `CheckpointPage`
 *        inside `ExecutionControlDock`.
 */

#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/CheckpointManager.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "ui/dialogs/debugger/CheckpointDialog.hpp"
#include "ui/docks/ExecutionControlDock.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QTableWidget>
#include <QtTest/QtTest>

namespace {

using namespace gridlock::core::execution;
using SidebarCategory = gridlock::ui::ExecutionControlDock::SidebarCategory;

class IntegrationSpyCoordinator final : public IBackendCoordinator {
  Q_OBJECT

 public:
  explicit IntegrationSpyCoordinator(QObject* parent = nullptr) : IBackendCoordinator(parent) {}

  void stepOver(int) override {}
  void stepInto(int) override {}
  void stepInstruction(int) override {}
  void continueExecution(int) override {}
  void pauseExecution(int) override {}
  void evaluateExpression(int, const QString&) override {}
  void terminateSession() override {}
  void readMemory(int, const QString&, int) override {}
  void launchParallelSession(const QString&, int) override {}
  void setBreakpoint(const QString&, int, const QString&, int) override {}
  void clearBreakpoints() override {}
  QString activeEngineName() const override { return QStringLiteral("gdb"); }
  qint64 pidForRank(int) const override { return fakePid; }
  bool attachToProcess(qint64) override { return true; }
  QString currentBinaryPath() const override { return {}; }
  int processCount() const override { return 4; }

  void setSignalDisposition(const QString& signalName, bool stop, bool print, bool pass) override {
    signalCalls.append({signalName, stop, print, pass, QString()});
  }
  void createCheckpoint(int rank, const QString& note) override {
    createdCheckpoints.append({rank, note});
  }
  void deleteCheckpoint(int rank, int checkpointId) override {
    deletedCheckpoints.append({rank, checkpointId});
  }

  qint64 fakePid = 0;  // 0 = detached (Not Evaluated)
  QVector<SignalDisposition> signalCalls;
  QVector<QPair<int, QString>> createdCheckpoints;
  QVector<QPair<int, int>> deletedCheckpoints;
};

}  // namespace

class TestExecutionControlIntegration : public QObject {
  Q_OBJECT

 private slots:
  void testHonestPreAttachCheckpointSafetyNotEvaluatedAndPerRankLabel() {
    // 1. Standalone safety inspector must return `NotEvaluated` (never `Safe` / `"SAFE"`) when PID <= 0!
    const auto repDetached = gridlock::ui::inspectProcessCheckpointSafety(0);
    QCOMPARE(repDetached.level, gridlock::ui::SafetyLevel::NotEvaluated);
    QCOMPARE(repDetached.badgeText, QStringLiteral("Not Evaluated"));
    QVERIFY(!repDetached.badgeText.contains(QStringLiteral("SAFE")));

    // 2. Embedded `CheckpointPage` in `ExecutionControlDock` must show `Not Evaluated`
    //    and explicitly label checkpoints as "Per-Rank Process Checkpoints"!
    EventPointRegistry reg;
    CheckpointManager ckptMgr;
    IntegrationSpyCoordinator spy;
    spy.fakePid = 0;

    gridlock::ui::ExecutionControlDock dock(&reg);
    dock.setCoordinator(&spy);
    dock.setCheckpointManager(&ckptMgr);
    dock.selectCategory(SidebarCategory::Checkpoints);
    dock.show();

    QCOMPARE(dock.checkpointSafetyBadgeText(), QStringLiteral("Not Evaluated"));
    QVERIFY2(dock.checkpointScopeTitleText().contains(QStringLiteral("Per-Rank Process Checkpoints"),
                                                      Qt::CaseInsensitive),
             qPrintable(dock.checkpointScopeTitleText()));
  }

  void testEventTriggeredCheckpointsRollingRetentionAndDockSurface() {
    EventPointRegistry reg;
    CheckpointManager ckptMgr;
    IntegrationSpyCoordinator spy;
    spy.fakePid = 4242;
    ckptMgr.setCoordinator(&spy);
    ckptMgr.setMaxRetainedPerRank(3);

    ActionPipeline pipeline(&reg);
    pipeline.setCoordinator(&spy);
    pipeline.setCheckpointManager(&ckptMgr);

    gridlock::ui::ExecutionControlDock dock(&reg, &pipeline.history());
    dock.setCoordinator(&spy);
    dock.setCheckpointManager(&ckptMgr);
    dock.selectCategory(SidebarCategory::Checkpoints);
    dock.show();

    // Configure a non-stopping event point that creates a per-rank CoW checkpoint on hit!
    EventPointSpec spec;
    spec.type = EventPointType::SourceBreakpoint;
    spec.file = QStringLiteral("solver.cpp");
    spec.line = 120;
    spec.target = QStringLiteral("solver.cpp:120");
    spec.actions = {EventAction::createCheckpoint(QStringLiteral("periodic-iter"))};
    const uint64_t epId = reg.addEventPoint(spec);

    SessionRuntimeContext liveGdb{DebuggerBackendKind::GdbMi3, true, false, true, 4};

    // Fire 5 hits on rank 2 -> rolling cap of 3 must retain 3 newest & evict 2 oldest!
    for (int i = 0; i < 5; ++i) {
      const auto res = pipeline.processHit(epId, TriggerContext{2, 1, {}}, liveGdb);
      QVERIFY(res.fired);
      QVERIFY(!res.shouldSuspend);
    }

    QCOMPARE(spy.createdCheckpoints.size(), 5);
    QCOMPARE(spy.deletedCheckpoints.size(), 2);
    const auto rank2Recs = ckptMgr.recordsForRank(2);
    QCOMPARE(rank2Recs.size(), 3);
    QCOMPARE(rank2Recs.back().eventPointId, epId);
    QCOMPARE(rank2Recs.back().rank, 2);
    QCOMPARE(rank2Recs.back().callsite, QStringLiteral("solver.cpp:120"));
    QVERIFY(rank2Recs.back().timestampMs > 0);

    // Surfaced in both `CheckpointPage` table and `HitHistoryStore`!
    QVERIFY(dock.checkpointsTable() != nullptr);
    QCOMPARE(dock.checkpointsTable()->rowCount(), 3);
    QCOMPARE(pipeline.history().records().size(), 5);
  }

  void testSignalDispositionAndExecutionScopePages() {
    EventPointRegistry reg;
    IntegrationSpyCoordinator spy;
    gridlock::ui::ExecutionControlDock dock(&reg);
    dock.setCoordinator(&spy);
    dock.show();

    // 1. Signal Disposition page embeds interactive matrix wired to coordinator
    dock.selectCategory(SidebarCategory::SignalDisposition);
    QTableWidget* sigTable = dock.signalDispositionTable();
    QVERIFY(sigTable != nullptr);
    QVERIFY(sigTable->rowCount() >= 6);

    // Toggle Stop checkbox on row 0 (SIGINT) and verify coordinator receives `setSignalDisposition`!
    auto* stopCheck = qobject_cast<QCheckBox*>(sigTable->cellWidget(0, 1));
    QVERIFY2(stopCheck != nullptr, "SignalDispositionPage must provide interactive Stop checkboxes");
    const bool prevStop = stopCheck->isChecked();
    stopCheck->setChecked(!prevStop);
    QVERIFY(!spy.signalCalls.isEmpty());
    QCOMPARE(spy.signalCalls.back().stop, !prevStop);

    // 2. Execution Scope page exposes scheduler-locking & rank-scope controls
    dock.selectCategory(SidebarCategory::ExecutionScope);
    QComboBox* lockCombo = dock.schedulerLockingCombo();
    QVERIFY2(lockCombo != nullptr, "ExecutionScopePage must expose scheduler-locking selector");
    QVERIFY(lockCombo->count() >= 3);

    QString emittedLockMode;
    connect(&dock, &gridlock::ui::ExecutionControlDock::schedulerLockingModeChanged,
            &dock, [&emittedLockMode](const QString& m) { emittedLockMode = m; });
    lockCombo->setCurrentIndex(1);
    QVERIFY(!emittedLockMode.isEmpty());
  }
};

int run_execution_control_integration(int argc, char** argv) {
  TestExecutionControlIntegration tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_execution_control_integration.moc"
