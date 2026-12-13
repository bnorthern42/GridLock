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
#include "core/execution_control/TimepointTracker.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/dialogs/debugger/CheckpointDialog.hpp"
#include "ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "ui/docks/ExecutionControlDock.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QMenu>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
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
  void setBreakpoint(const QString& file, int line, const QString&, int rankFilter) override {
    armedBreakpoints.append({file, line, rankFilter});
  }
  void clearBreakpoints() override { armedBreakpoints.clear(); }
  QString activeEngineName() const override { return QStringLiteral("gdb"); }
  qint64 pidForRank(int) const override { return fakePid; }
  bool attachToProcess(qint64) override { return true; }
  QString currentBinaryPath() const override { return {}; }
  int processCount() const override { return 4; }

  void setSignalDisposition(const QString& signalName, SignalDispositionFlags flags) override {
    signalCalls.append(SignalDisposition::fromFlags(signalName, flags));
  }
  void createCheckpoint(int rank, const QString& note) override {
    createdCheckpoints.append({rank, note});
    const int backendId = 100 + (++nextBackendIdByRank[rank]);
    ProcessCheckpoint cp;
    cp.id = backendId;
    cp.rank = rank;
    cp.note = note;
    checkpointsByRank[rank].append(cp);
    emit checkpointsReady(rank, checkpointsByRank[rank]);
  }
  void deleteCheckpoint(int rank, int checkpointId) override {
    deletedCheckpoints.append({rank, checkpointId});
    auto& list = checkpointsByRank[rank];
    for (int i = list.size() - 1; i >= 0; --i) {
      if (list[i].id == checkpointId) list.removeAt(i);
    }
  }

  struct ArmedBp { QString file; int line; int rankFilter; };
  qint64 fakePid = 0;  // 0 = detached (Not Evaluated)
  QHash<int, int> nextBackendIdByRank;
  QHash<int, QList<ProcessCheckpoint>> checkpointsByRank;
  QVector<ArmedBp> armedBreakpoints;
  QVector<SignalDisposition> signalCalls;
  QVector<QPair<int, QString>> createdCheckpoints;
  QVector<QPair<int, int>> deletedCheckpoints;
};

}  // namespace

class TestExecutionControlIntegration : public QObject {
  Q_OBJECT

 private slots:
  void testHonestPreAttachCheckpointSafetyNotEvaluatedAndPerRankLabel() {
    // 1. Standalone safety inspector must return `NotEvaluated` (never `Safe` / `"SAFE"`) when PID <= 0
    //    or when `/proc/<pid>/fd` or `/proc/<pid>/maps` cannot be read!
    const auto repDetached = gridlock::ui::inspectProcessCheckpointSafety(0);
    QCOMPARE(repDetached.level, gridlock::ui::SafetyLevel::NotEvaluated);
    QCOMPARE(repDetached.badgeText, QStringLiteral("Not Evaluated"));
    QVERIFY(!repDetached.badgeText.contains(QStringLiteral("SAFE")));

    QTemporaryDir fakeProcDir;
    QVERIFY(fakeProcDir.isValid());
    QVERIFY(QDir(fakeProcDir.path()).mkpath(QStringLiteral("7777/fd")));
    // Missing `maps` file -> cannot claim SAFE; must report NotEvaluated.
    const auto repPartial = gridlock::ui::inspectProcessCheckpointSafety(7777, fakeProcDir.path());
    QCOMPARE(repPartial.level, gridlock::ui::SafetyLevel::NotEvaluated);
    QCOMPARE(repPartial.badgeText, QStringLiteral("Not Evaluated"));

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
    // Eviction must pass the real backend GDB checkpoint IDs (101, 102), not local sequence IDs!
    QCOMPARE(spy.deletedCheckpoints[0], qMakePair(2, 101));
    QCOMPARE(spy.deletedCheckpoints[1], qMakePair(2, 102));
    const auto rank2Recs = ckptMgr.recordsForRank(2);
    QCOMPARE(rank2Recs.size(), 3);
    QCOMPARE(rank2Recs.front().backendCheckpointId, 103);
    QCOMPARE(rank2Recs.back().backendCheckpointId, 105);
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

  void testTimepointPersistenceMultiRunRearmAndLogMessageDelivery() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    cfg.setWorkspace(wsDir.path());

    EventPointRegistry reg;
    HitHistoryStore hist;
    TimepointTracker tracker;
    tracker.setRegistry(&reg);
    tracker.setHitHistoryStore(&hist);

    // 1. Create a non-stopping Timepoint and enable Log message via the Actions tab UI.
    EventPointSpec tp;
    tp.type = EventPointType::Timepoint;
    tp.file = QStringLiteral("/ws/mfemSolver.cpp");
    tp.line = 67;
    tp.endFile = tp.file;
    tp.endLine = 82;
    tp.endTarget = QStringLiteral("mfemSolver.cpp:82");
    tp.startScope = TriggerScope::rankList({0});
    tp.endScope = TriggerScope::rankList({0});
    tp.actions.clear();  // Suspend unchecked!
    const uint64_t tpId = reg.addEventPoint(tp);

    gridlock::ui::ExecutionControlDock dock(&reg, &hist);
    dock.setTimepointTracker(&tracker);
    dock.show();
    QVERIFY(dock.focusEventPoint(tpId));

    auto* actEd = dock.actionPipelineEditor();
    QVERIFY(actEd != nullptr);
    actEd->setActionChecked(EventActionKind::Suspend, false);
    actEd->setActionChecked(EventActionKind::LogMessage, true);
    auto* logRow = actEd->paramRow(EventActionKind::LogMessage);
    QVERIFY(logRow != nullptr);
    auto* logEdit = logRow->findChild<QLineEdit*>();
    QVERIFY(logEdit != nullptr);
    logEdit->setText(QStringLiteral("hit logpoint {point} rank={rank}"));

    const auto updatedOpt = reg.eventPoint(tpId);
    QVERIFY(updatedOpt.has_value());
    QVERIFY(!updatedOpt->hasAction(EventActionKind::Suspend));
    QVERIFY(updatedOpt->hasAction(EventActionKind::LogMessage));

    // 2. Persist to workspace TOML, clear registry, and restore cleanly.
    const QString binPath = wsDir.filePath(QStringLiteral("mfemSolver"));
    cfg.saveEventPointsJson(reg.exportTimepointsToJson(), binPath);

    EventPointRegistry restoredReg;
    QVERIFY(restoredReg.importTimepointsFromJson(cfg.eventPointsJson(binPath), true));
    QCOMPARE(restoredReg.size(), static_cast<size_t>(1u));
    const EventPointSpec restored = restoredReg.allEventPoints().front();
    QCOMPARE(restored.type, EventPointType::Timepoint);
    QCOMPARE(restored.line, 67);
    QCOMPARE(restored.endLine, 82);
    QVERIFY(restored.hasAction(EventActionKind::LogMessage));
    QVERIFY(!restored.hasAction(EventActionKind::Suspend));

    // 3. Verify multi-run re-arming + live T0/T1 LogMessage emission without suspending.
    tracker.setRegistry(&restoredReg);
    IntegrationSpyCoordinator spy;
    QSignalSpy logSpy(&tracker, &TimepointTracker::logMessageRecorded);
    QSignalSpy intervalSpy(&tracker, &TimepointTracker::intervalRecorded);

    for (int run = 0; run < 2; ++run) {
      spy.clearBreakpoints();
      tracker.clearPendingRunStarts();
      for (const auto& ep : restoredReg.allEventPoints()) {
        if (ep.enabled && ep.type == EventPointType::Timepoint) {
          gridlock::ui::EventPointEditorDialog::syncSpecToCoordinator(ep, &spy);
        }
      }
      QCOMPARE(spy.armedBreakpoints.size(), 2);
      QCOMPARE(spy.armedBreakpoints[0].line, 67);
      QCOMPARE(spy.armedBreakpoints[0].rankFilter, 0);
      QCOMPARE(spy.armedBreakpoints[1].line, 82);
      QCOMPARE(spy.armedBreakpoints[1].rankFilter, 0);

      const auto t0 = TimepointTracker::Clock::now();
      const auto d0 = tracker.handleBreakpointHit(0, QStringLiteral("/ws/mfemSolver.cpp"), 67, t0);
      QVERIFY(d0.matchedAny);
      QVERIFY(!d0.shouldSuspend);

      const auto d1 = tracker.handleBreakpointHit(
          0, QStringLiteral("/ws/mfemSolver.cpp"), 82, t0 + std::chrono::microseconds(150));
      QVERIFY(d1.matchedAny);
      QVERIFY(!d1.shouldSuspend);
    }

    // 2 runs x (T0 log + T1 log) = 4 log messages, 2 intervals, and Hit History populated.
    QCOMPARE(intervalSpy.count(), 2);
    QCOMPARE(logSpy.count(), 4);
    const auto firstLog = logSpy.at(0).at(1).value<TimepointHitEntry>();
    QVERIFY(firstLog.formattedLine.contains(QStringLiteral("[Rank 0] mfemSolver.cpp:67 (T0): hit logpoint T0 rank=0")));
    const auto secondLog = logSpy.at(1).at(1).value<TimepointHitEntry>();
    QVERIFY(secondLog.formattedLine.contains(QStringLiteral("[Rank 0] mfemSolver.cpp:82 (T1): hit logpoint T1 rank=0")));
    QVERIFY(hist.records().size() >= 6);

    cfg.setWorkspace(prevWs);
  }

  void testWatchpointAndBreakpointDeletionSyncsSourceGutterImmediately() {
    auto& reg = EventPointRegistry::instance();
    reg.clear();

    QTemporaryDir srcDir;
    QVERIFY(srcDir.isValid());
    const QString srcPath = srcDir.filePath(QStringLiteral("watch_gutter_demo.cpp"));
    QString srcText;
    for (int i = 1; i <= 25; ++i) {
      srcText += QStringLiteral("int v%1 = %1;\n").arg(i);
    }
    {
      QFile f(srcPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(srcText.toUtf8());
    }

    gridlock::ui::SourceCodeView view;
    view.resize(640, 360);
    view.setCurrentFile(srcPath);
    view.setSourceCode(srcText);
    view.show();

    gridlock::ui::ExecutionControlDock dock(&reg);
    dock.show();

    // 1. Add a watchpoint tied to line 14 and a source breakpoint on line 14.
    EventPointSpec wp;
    wp.type = EventPointType::Watchpoint;
    wp.file = srcPath;
    wp.line = 14;
    wp.watchExpression = QStringLiteral("v14");
    wp.actions = {EventAction::suspend()};
    const uint64_t wpId = reg.addEventPoint(wp);
    QVERIFY(wpId != 0);

    view.toggleBreakpoint(14);
    QVERIFY(view.hasBreakpoint(14));
    const auto markersBefore = view.gutterEventMarkersForLine(14);
    bool hasWpBefore = false;
    bool hasBpBefore = false;
    for (const auto& m : markersBefore) {
      if (m.type == EventPointType::Watchpoint) hasWpBefore = true;
      if (m.type == EventPointType::SourceBreakpoint) hasBpBefore = true;
    }
    QVERIFY(hasWpBefore);
    QVERIFY(hasBpBefore);

    // 2. Delete the watchpoint via ExecutionControlDock's context menu -> watchpoint marker disappears immediately.
    std::unique_ptr<QMenu> wpMenu(dock.createEventPointContextMenu(wpId, &dock));
    QVERIFY(wpMenu != nullptr);
    QAction* delWpAct = nullptr;
    for (QAction* a : wpMenu->actions()) {
      if (a && a->text().contains(QStringLiteral("Delete Event Point"))) { delWpAct = a; break; }
    }
    QVERIFY(delWpAct != nullptr);
    delWpAct->trigger();
    QVERIFY(!reg.contains(wpId));
    for (const auto& m : view.gutterEventMarkersForLine(14)) {
      QVERIFY2(m.type != EventPointType::Watchpoint,
               "Deleted watchpoint must be removed from SourceCodeView gutter markers immediately");
    }

    // 3. Delete the source breakpoint via EventPointRegistry -> anchored breakpoint & gutter marker disappear too!
    uint64_t bpId = 0;
    for (const auto& ep : reg.allEventPoints()) {
      if (ep.type == EventPointType::SourceBreakpoint && ep.line == 14) { bpId = ep.id; break; }
    }
    QVERIFY(bpId != 0);
    QVERIFY(reg.removeEventPoint(bpId));
    QVERIFY2(!view.hasBreakpoint(14), "Deleting breakpoint from EventPointRegistry must clear SourceCodeView::m_anchoredBreakpoints");
    QVERIFY(view.gutterEventMarkersForLine(14).isEmpty());

    reg.clear();
  }
};

int run_execution_control_integration(int argc, char** argv) {
  TestExecutionControlIntegration tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_execution_control_integration.moc"
