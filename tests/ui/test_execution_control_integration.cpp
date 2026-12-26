/**
 * @file test_execution_control_integration.cpp
 * @brief Integration tests for honest checkpoint safety state (`Not Evaluated`),
 *        event-triggered rolling per-rank CoW checkpoints (`ActionPipeline` -> `CheckpointManager`),
 *        and embedded `SignalDispositionPage`, `ExecutionScopePage`, and `CheckpointPage`
 *        inside `ExecutionControlDock`.
 */

#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/BackendCapabilities.hpp"
#include "core/execution_control/CheckpointManager.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/execution_control/TimepointTracker.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/BreakpointManager.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/dialogs/debugger/CheckpointDialog.hpp"
#include "ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "ui/docks/BreakpointsDockWidget.hpp"
#include "ui/docks/ExecutionControlDock.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScopeGuard>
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
  void continueExecution(int rankId) override { continueCalls.append(rankId); }
  void pauseExecution(int) override {}
  void evaluateExpression(int, const QString&) override {}
  void terminateSession() override {}
  void readMemory(int, const QString&, int) override {}
  void launchParallelSession(const QString&, int) override {}
  void setBreakpoint(const QString& file, int line, const QString&, int rankFilter) override {
    armedBreakpoints.append({file, line, rankFilter});
  }
  void clearBreakpoints() override { armedBreakpoints.clear(); }
  QString activeEngineName() const override { return engineName; }
  qint64 pidForRank(int) const override { return fakePid; }
  bool attachToProcess(qint64 pid) override {
    attachedPids.append(pid);
    return allowAttach;
  }
  QString currentBinaryPath() const override { return {}; }
  int processCount() const override { return 4; }
  void sendDebuggerCommand(int rankId, const QString& cmd) override {
    debuggerCommands.append({rankId, cmd});
  }
  bool setSchedulerLockingMode(const QString& mode, QString* outError = nullptr) override {
    if (!supportSchedulerLocking) {
      if (outError) *outError = QStringLiteral("Scheduler locking is unsupported by this backend.");
      return false;
    }
    schedulerLockModes.append(mode);
    return true;
  }
  bool loadCoreDump(const QString& coreFilePath, const QString& executablePath = QString(),
                    QString* outError = nullptr) override {
    if (!supportCoreDump) {
      return IBackendCoordinator::loadCoreDump(coreFilePath, executablePath, outError);
    }
    loadedCorePaths.append({coreFilePath, executablePath});
    return true;
  }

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
  QString engineName = QStringLiteral("gdb");
  qint64 fakePid = 0;  // 0 = detached (Not Evaluated)
  bool allowAttach = true;
  bool supportSchedulerLocking = true;
  bool supportCoreDump = true;
  QHash<int, int> nextBackendIdByRank;
  QHash<int, QList<ProcessCheckpoint>> checkpointsByRank;
  QVector<ArmedBp> armedBreakpoints;
  QVector<SignalDisposition> signalCalls;
  QVector<QPair<int, QString>> createdCheckpoints;
  QVector<QPair<int, int>> deletedCheckpoints;
  QVector<int> continueCalls;
  QVector<QPair<int, QString>> debuggerCommands;
  QVector<qint64> attachedPids;
  QVector<QString> schedulerLockModes;
  QVector<QPair<QString, QString>> loadedCorePaths;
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

  void testGroupsAndPresetsPageCrudAndPersistence() {
    QTemporaryDir presetDir;
    QVERIFY(presetDir.isValid());

    EventPointRegistry reg;
    gridlock::ui::ExecutionControlDock dock(&reg);
    dock.setPresetDirectoryForTesting(presetDir.path());
    dock.selectCategory(SidebarCategory::GroupsAndPresets);
    dock.show();

    // 1. Honest empty-state rows and accessible names on every new control.
    QTableWidget* grpTable = dock.groupsTable();
    QTableWidget* preTable = dock.presetsTable();
    QVERIFY(grpTable != nullptr);
    QVERIFY(preTable != nullptr);
    QVERIFY(dock.presetNameEdit() != nullptr);
    QVERIFY(dock.toggleGroupButton() != nullptr);
    QVERIFY(dock.removeGroupButton() != nullptr);
    QVERIFY(dock.savePresetButton() != nullptr);
    QVERIFY(dock.applyPresetButton() != nullptr);
    QVERIFY(dock.removePresetButton() != nullptr);
    QVERIFY(!grpTable->accessibleName().isEmpty());
    QVERIFY(!preTable->accessibleName().isEmpty());
    QVERIFY(!dock.presetNameEdit()->accessibleName().isEmpty());
    QVERIFY(!dock.toggleGroupButton()->accessibleName().isEmpty());
    QVERIFY(!dock.removeGroupButton()->accessibleName().isEmpty());
    QVERIFY(!dock.savePresetButton()->accessibleName().isEmpty());
    QVERIFY(!dock.applyPresetButton()->accessibleName().isEmpty());
    QVERIFY(!dock.removePresetButton()->accessibleName().isEmpty());

    QCOMPARE(grpTable->rowCount(), 1);
    QVERIFY(grpTable->item(0, 0)->text().contains(QStringLiteral("No event-point groups")));
    QVERIFY(!dock.toggleGroupButton()->isEnabled());
    QVERIFY(!dock.removeGroupButton()->isEnabled());
    QCOMPARE(preTable->rowCount(), 1);
    QVERIFY(preTable->item(0, 0)->text().contains(QStringLiteral("No saved presets")));
    QVERIFY(!dock.applyPresetButton()->isEnabled());
    QVERIFY(!dock.removePresetButton()->isEnabled());

    // 2. Populate two named groups and verify Toggle Group flips enabled state.
    EventPointSpec epA;
    epA.type = EventPointType::SourceBreakpoint;
    epA.file = QStringLiteral("solver.cpp");
    epA.line = 10;
    epA.groupName = QStringLiteral("io-guard");
    epA.actions = {EventAction::suspend()};
    const uint64_t idA = reg.addEventPoint(epA);

    EventPointSpec epB = epA;
    epB.line = 25;
    epB.groupName = QStringLiteral("mpi-hotpath");
    const uint64_t idB = reg.addEventPoint(epB);

    EventPointSpec epC = epB;
    epC.line = 40;
    const uint64_t idC = reg.addEventPoint(epC);
    QVERIFY(idA != 0 && idB != 0 && idC != 0);

    QCOMPARE(grpTable->rowCount(), 2);
    QCOMPARE(grpTable->item(0, 0)->text(), QStringLiteral("io-guard"));
    QCOMPARE(grpTable->item(1, 0)->text(), QStringLiteral("mpi-hotpath"));
    QVERIFY(dock.toggleGroupButton()->isEnabled());

    grpTable->selectRow(0);
    dock.toggleGroupButton()->click();
    QVERIFY(!reg.eventPoint(idA)->enabled);
    QCOMPARE(grpTable->item(0, 1)->text(), QStringLiteral("Disabled"));

    dock.toggleGroupButton()->click();
    QVERIFY(reg.eventPoint(idA)->enabled);
    QCOMPARE(grpTable->item(0, 1)->text(), QStringLiteral("Enabled"));

    // 3. Save preset to disk, remove group, then Apply preset to restore all event points.
    dock.presetNameEdit()->setText(QStringLiteral("nightly_sweep"));
    dock.savePresetButton()->click();
    const QString presetFile = QDir(presetDir.path()).filePath(QStringLiteral("nightly_sweep.toml"));
    QVERIFY2(QFileInfo::exists(presetFile), qPrintable(presetFile));
    QCOMPARE(preTable->rowCount(), 1);
    QCOMPARE(preTable->item(0, 0)->text(), QStringLiteral("nightly_sweep"));
    QVERIFY(dock.applyPresetButton()->isEnabled());
    QVERIFY(dock.removePresetButton()->isEnabled());

    grpTable->selectRow(0);
    dock.removeGroupButton()->click();
    QCOMPARE(reg.size(), static_cast<size_t>(2u));
    QVERIFY(!reg.contains(idA));

    preTable->selectRow(0);
    dock.applyPresetButton()->click();
    QCOMPARE(reg.size(), static_cast<size_t>(3u));
    QCOMPARE(grpTable->rowCount(), 2);

    // 4. Remove preset cleans disk file and restores honest empty state.
    preTable->selectRow(0);
    dock.removePresetButton()->click();
    QVERIFY(!QFileInfo::exists(presetFile));
    QCOMPARE(preTable->rowCount(), 1);
    QVERIFY(preTable->item(0, 0)->text().contains(QStringLiteral("No saved presets")));
    QVERIFY(!dock.applyPresetButton()->isEnabled());
  }

  void testSchedulerLockingBackendCapabilityAndMainWindowDispatch() {
    QVERIFY(BackendCapabilities::query(DebuggerBackendKind::GdbMi3).schedulerLocking);
    QVERIFY(!BackendCapabilities::query(DebuggerBackendKind::LldbDap).schedulerLocking);

    // 1. ExecutionControlDock gates scheduler-locking combo on backend capability.
    EventPointRegistry reg;
    gridlock::ui::ExecutionControlDock dock(&reg);
    dock.selectCategory(SidebarCategory::ExecutionScope);
    dock.show();

    QComboBox* combo = dock.schedulerLockingCombo();
    QVERIFY(combo != nullptr);
    QVERIFY(!combo->accessibleName().isEmpty());
    QCOMPARE(combo->count(), 4);

    QString emittedMode;
    connect(&dock, &gridlock::ui::ExecutionControlDock::schedulerLockingModeChanged,
            &dock, [&emittedMode](const QString& m) { emittedMode = m; });
    combo->setCurrentIndex(combo->findData(QStringLiteral("replay")));
    QCOMPARE(emittedMode, QStringLiteral("replay"));

    dock.setBackendAndRankSummary(DebuggerBackendKind::LldbDap, 1);
    QVERIFY(!combo->isEnabled());
    QVERIFY(dock.schedulerLockStatusLabel() != nullptr);
    QVERIFY(dock.schedulerLockStatusLabel()->text().contains(QStringLiteral("LLDB-DAP")));

    // 2. MainWindow dispatches scheduler-locking changes to coordinator and reports unsupported backends.
    QTemporaryDir isoCfg;
    QVERIFY(isoCfg.isValid());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevCfgDir = cfg.hasConfigDirectoryOverride() ? cfg.configDirectory() : QString();
    cfg.setConfigDirectoryOverride(isoCfg.path());
    const auto restoreCfg = qScopeGuard([&]() { cfg.setConfigDirectoryOverride(prevCfgDir); });

    IntegrationSpyCoordinator spy;
    gridlock::ui::MainWindow mw;
    mw.setCoordinator(&spy);

    QString err;
    QVERIFY(mw.applySchedulerLockingMode(QStringLiteral("step"), &err));
    QCOMPARE(spy.schedulerLockModes.size(), 1);
    QCOMPARE(spy.schedulerLockModes.back(), QStringLiteral("step"));

    spy.supportSchedulerLocking = false;
    err.clear();
    QVERIFY(!mw.applySchedulerLockingMode(QStringLiteral("on"), &err));
    QVERIFY(err.contains(QStringLiteral("unsupported"), Qt::CaseInsensitive));
    QCOMPARE(spy.schedulerLockModes.size(), 1);
  }

  void testLiveGuiActionPipelineHitCapabilityAndLoopGuard() {
    QTemporaryDir isoCfg;
    QTemporaryDir wsDir;
    QVERIFY(isoCfg.isValid() && wsDir.isValid());

    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevCfgDir = cfg.hasConfigDirectoryOverride() ? cfg.configDirectory() : QString();
    const QString prevWs = cfg.workspacePath();
    cfg.setConfigDirectoryOverride(isoCfg.path());
    cfg.setWorkspace(wsDir.path());

    auto& reg = EventPointRegistry::instance();
    auto& hist = HitHistoryStore::instance();
    reg.clear();
    hist.clear();

    const auto cleanup = qScopeGuard([&]() {
      reg.clear();
      hist.clear();
      cfg.setWorkspace(prevWs);
      cfg.setConfigDirectoryOverride(prevCfgDir);
    });

    IntegrationSpyCoordinator spy;
    spy.fakePid = 0;  // Detached PID: CreateCheckpoint capability is unavailable.
    CheckpointManager::instance().setCoordinator(&spy);

    gridlock::ui::MainWindow mw;
    mw.setCoordinator(&spy);

    EventPointSpec spec;
    spec.type = EventPointType::SourceBreakpoint;
    spec.file = wsDir.filePath(QStringLiteral("solver.cpp"));
    spec.line = 42;
    spec.target = QStringLiteral("solver.cpp:42");
    spec.actions = {
        EventAction::logMessage(QStringLiteral("live hit r={rank}")),
        EventAction::createCheckpoint(QStringLiteral("auto-snap")),
        EventAction::runDebuggerCommands({QStringLiteral("info registers")}),
    };
    const uint64_t epId = reg.addEventPoint(spec);
    QVERIFY(epId != 0);

    // 1. Live stop on untrusted workspace with detached PID:
    //    - ActionPipeline fires and logs to HitHistoryStore.
    //    - CreateCheckpoint is skipped (no attached rank PID).
    //    - RunDebuggerCommands is skipped (workspace untrusted).
    //    - Non-stopping event point schedules async continueExecution(rankId + 1).
    emit spy.rankStopped(0, 1, QStringLiteral("breakpoint-hit"), spec.file, 42, QStringLiteral("step"), 0);
    QApplication::processEvents();
    QVERIFY(!hist.records().isEmpty());
    QCOMPARE(hist.records().back().eventPointId, epId);
    QVERIFY(spy.createdCheckpoints.isEmpty());
    QVERIFY(spy.debuggerCommands.isEmpty());
    QCOMPARE(spy.continueCalls.size(), 1);
    QCOMPARE(spy.continueCalls.back(), 1);

    // 2. Trust workspace and attach PID: CreateCheckpoint and RunDebuggerCommands execute cleanly.
    cfg.trustWorkspace(wsDir.path());
    spy.fakePid = 4242;
    emit spy.rankStopped(0, 1, QStringLiteral("breakpoint-hit"), spec.file, 42, QStringLiteral("step"), 0);
    QApplication::processEvents();
    QCOMPARE(spy.createdCheckpoints.size(), 1);
    QCOMPARE(spy.debuggerCommands.size(), 1);
    QCOMPARE(spy.debuggerCommands.back().second, QStringLiteral("info registers"));
    QCOMPARE(spy.continueCalls.size(), 2);

    // 3. Auto-continue infinite loop guard halts after >32 rapid hits/sec on the same rank.
    bool guardTripped = false;
    for (int i = 0; i < 40; ++i) {
      if (!mw.handleLiveEventPointStop(0, 1, QStringLiteral("breakpoint-hit"), spec.file, 42,
                                       QStringLiteral("step"))) {
        guardTripped = true;
        break;
      }
    }
    QVERIFY2(guardTripped, "Auto-continue guard must halt rapid non-stopping event-point loops");
    QApplication::processEvents();
  }

  void testCliAutomationAttachRemoteCoreValidationAndDispatch() {
    QTemporaryDir isoCfg;
    QTemporaryDir coreDir;
    QVERIFY(isoCfg.isValid() && coreDir.isValid());

    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevCfgDir = cfg.hasConfigDirectoryOverride() ? cfg.configDirectory() : QString();
    const QString prevEngine = cfg.debuggerEngine();
    cfg.setConfigDirectoryOverride(isoCfg.path());
    cfg.setDebuggerEngine(QStringLiteral("gdb"));

    const auto cleanup = qScopeGuard([&]() {
      cfg.setDebuggerEngine(prevEngine);
      cfg.setConfigDirectoryOverride(prevCfgDir);
    });

    IntegrationSpyCoordinator spy;
    gridlock::ui::MainWindow mw;
    mw.setCoordinator(&spy);

    // 1. --attach rejects invalid PID and dispatches valid PID to coordinator.
    QString err;
    QVERIFY(!mw.applyCliAutomationOptions(0, -5, {}, {}, {}, &err));
    QVERIFY(err.contains(QStringLiteral("Invalid --attach PID")));
    QVERIFY(spy.attachedPids.isEmpty());

    err.clear();
    QVERIFY2(mw.applyCliAutomationOptions(0, 12345, {}, {}, {}, &err), qPrintable(err));
    QCOMPARE(spy.attachedPids, QVector<qint64>{12345});

    // 2. --remote validates <host:port> and explicitly rejects LLDB-DAP.
    err.clear();
    QVERIFY(!mw.applyCliAutomationOptions(0, 0, QStringLiteral("bad-endpoint"), {}, {}, &err));
    QVERIFY(err.contains(QStringLiteral("Invalid --remote endpoint")));

    err.clear();
    QVERIFY(!mw.applyCliAutomationOptions(0, 0, QStringLiteral("localhost:99999"), {}, {}, &err));
    QVERIFY(err.contains(QStringLiteral("Invalid --remote endpoint")));

    cfg.setDebuggerEngine(QStringLiteral("lldb-dap"));
    err.clear();
    QVERIFY(!mw.applyCliAutomationOptions(0, 0, QStringLiteral("127.0.0.1:2345"), {}, {}, &err));
    QVERIFY(err.contains(QStringLiteral("LLDB-DAP")));
    cfg.setDebuggerEngine(QStringLiteral("gdb"));

    // 3. --core rejects nonexistent path, dispatches readable core file, and surfaces unsupported backend error.
    err.clear();
    QVERIFY(!mw.applyCliAutomationOptions(0, 0, {}, coreDir.filePath(QStringLiteral("nope.core")), {}, &err));
    QVERIFY(err.contains(QStringLiteral("does not exist")));
    QVERIFY(mw.lastCliAutomationError().contains(QStringLiteral("does not exist")));

    const QString fakeCore = coreDir.filePath(QStringLiteral("rank0.core"));
    {
      QFile f(fakeCore);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("\x7f""ELF\x02\x01\x01\x00", 8);
    }

    err.clear();
    QVERIFY2(mw.applyCliAutomationOptions(0, 0, {}, fakeCore, {}, &err), qPrintable(err));
    QCOMPARE(spy.loadedCorePaths.size(), 1);
    QCOMPARE(spy.loadedCorePaths.back().first, QFileInfo(fakeCore).canonicalFilePath());

    spy.supportCoreDump = false;
    err.clear();
    QVERIFY(!mw.applyCliAutomationOptions(0, 0, {}, fakeCore, {}, &err));
    QVERIFY2(err.contains(QStringLiteral("unsupported"), Qt::CaseInsensitive), qPrintable(err));
  }

  void testSymbolicBreakpointEnableDisableDispatchesGdbMi() {
    QTemporaryDir isoCfg;
    QTemporaryDir wsDir;
    QVERIFY(isoCfg.isValid() && wsDir.isValid());

    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevCfgDir = cfg.hasConfigDirectoryOverride() ? cfg.configDirectory() : QString();
    const QString prevWs = cfg.workspacePath();
    cfg.setConfigDirectoryOverride(isoCfg.path());
    cfg.setWorkspace(wsDir.path());

    auto& reg = EventPointRegistry::instance();
    auto& bpMgr = gridlock::core::BreakpointManager::instance();
    reg.clear();
    bpMgr.clearSymbolicBreakpoints();
    bpMgr.clearLogpoints();

    const auto cleanup = qScopeGuard([&]() {
      reg.clear();
      bpMgr.clearSymbolicBreakpoints();
      bpMgr.clearLogpoints();
      cfg.setWorkspace(prevWs);
      cfg.setConfigDirectoryOverride(prevCfgDir);
    });

    const QString srcFile = wsDir.filePath(QStringLiteral("main.cpp"));
    {
      QFile f(srcFile);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int solver_kernel() { return 7; }\nint main() {\n  return solver_kernel();\n}\n");
    }

    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(2);
    for (int r = 0; r < 2; ++r) {
      coord.processGdbOutput(
          r, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"%1\",line=\"2\",args=[]}\n")
                 .arg(srcFile));
    }

    QStringList sentMi;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, &coord,
            [&sentMi](int rank, const QString& cmd) {
              sentMi.append(QStringLiteral("R%1:%2").arg(rank).arg(cmd.trimmed()));
            });

    gridlock::ui::MainWindow mw;
    mw.setCoordinator(&coord);

    // Seed an unrelated line breakpoint (#1 on both ranks) that must never be touched by symbolic toggles.
    coord.setBreakpoint(srcFile, 3);
    for (int r = 0; r < 2; ++r) {
      coord.processGdbOutput(
          r, QStringLiteral("^done,bkpt={number=\"1\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",addr=\"0x0000000000401150\",func=\"main()\",file=\"main.cpp\",fullname=\"%1\",line=\"3\",original-location=\"%1:3\"}\n")
                 .arg(srcFile));
    }

    // Seed an active SymbolicBreakpoint (`[fn] main` -> `main`) mapped to GDB #2 on rank 0 and #5 on rank 1.
    coord.setSymbolicBreakpoint(QStringLiteral("main"), QString(), -1, true);
    coord.processGdbOutput(
        0, QStringLiteral("^done,bkpt={number=\"2\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",addr=\"0x0000000000401126\",func=\"main()\",file=\"main.cpp\",fullname=\"%1\",line=\"2\",original-location=\"main\"}\n")
               .arg(srcFile));
    coord.processGdbOutput(
        1, QStringLiteral("^done,bkpt={number=\"5\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",addr=\"0x0000000000401126\",func=\"main()\",file=\"main.cpp\",fullname=\"%1\",line=\"2\",original-location=\"main\"}\n")
               .arg(srcFile));

    EventPointSpec symSpec;
    symSpec.type = EventPointType::SymbolicBreakpoint;
    symSpec.symbol = QStringLiteral("[fn] main");
    symSpec.target = QStringLiteral("[fn] main");
    symSpec.pending = true;
    symSpec.enabled = true;
    symSpec.actions = {EventAction::suspend()};
    const uint64_t symEpId = reg.addEventPoint(symSpec);
    QVERIFY(symEpId != 0);

    // 1. Toggle Enabled -> false via ECC / EventPointRegistry: must send -break-disable 2 / 5 once per rank.
    sentMi.clear();
    QVERIFY(reg.setEventPointEnabled(symEpId, false));
    QVERIFY(!reg.eventPoint(symEpId)->enabled);
    QCOMPARE(sentMi.count(QStringLiteral("R0:-break-disable 2")), 1);
    QCOMPARE(sentMi.count(QStringLiteral("R1:-break-disable 5")), 1);
    QVERIFY(!sentMi.contains(QStringLiteral("R0:-break-disable 1")));
    QVERIFY(!sentMi.contains(QStringLiteral("R1:-break-disable 1")));
    for (const QString& c : std::as_const(sentMi)) {
      QVERIFY2(!c.contains(QStringLiteral("[fn]")), qPrintable(c));
    }

    // 2. Toggle Enabled -> true via ECC / EventPointRegistry: must send -break-enable 2 / 5 once per rank.
    sentMi.clear();
    QVERIFY(reg.setEventPointEnabled(symEpId, true));
    QVERIFY(reg.eventPoint(symEpId)->enabled);
    QCOMPARE(sentMi.count(QStringLiteral("R0:-break-enable 2")), 1);
    QCOMPARE(sentMi.count(QStringLiteral("R1:-break-enable 5")), 1);
    QVERIFY(!sentMi.contains(QStringLiteral("R0:-break-enable 1")));
    QVERIFY(!sentMi.contains(QStringLiteral("R1:-break-enable 1")));

    // 3. Toggling via BreakpointsDockWidget also sends -break-disable / -break-enable once and syncs ECC.
    auto* bpDock = mw.findChild<gridlock::ui::BreakpointsDockWidget*>();
    QVERIFY(bpDock != nullptr);
    sentMi.clear();
    emit bpDock->symbolicBreakpointToggled(QStringLiteral("[fn] main"), false);
    QVERIFY(!reg.eventPoint(symEpId)->enabled);
    QCOMPARE(sentMi.count(QStringLiteral("R0:-break-disable 2")), 1);
    QCOMPARE(sentMi.count(QStringLiteral("R1:-break-disable 5")), 1);

    sentMi.clear();
    emit bpDock->symbolicBreakpointToggled(QStringLiteral("[fn] main"), true);
    QVERIFY(reg.eventPoint(symEpId)->enabled);
    QCOMPARE(sentMi.count(QStringLiteral("R0:-break-enable 2")), 1);
    QCOMPARE(sentMi.count(QStringLiteral("R1:-break-enable 5")), 1);

    // 4. Pre-launch / pending SymbolicBreakpoint disabled before session launch must NOT insert enabled.
    gridlock::GdbRankCoordinator preCoord;
    mw.setCoordinator(&preCoord);
    preCoord.setSymbolicBreakpoint(QStringLiteral("solver_kernel"), QString(), -1, true);

    EventPointSpec pendSpec;
    pendSpec.type = EventPointType::SymbolicBreakpoint;
    pendSpec.symbol = QStringLiteral("solver_kernel");
    pendSpec.target = QStringLiteral("solver_kernel");
    pendSpec.pending = true;
    pendSpec.enabled = true;
    pendSpec.actions = {EventAction::suspend()};
    const uint64_t pendEpId = reg.addEventPoint(pendSpec);
    QVERIFY(pendEpId != 0);

    // Disable before session launch.
    QVERIFY(reg.setEventPointEnabled(pendEpId, false));
    QVERIFY(!reg.eventPoint(pendEpId)->enabled);

    QStringList preSent;
    connect(&preCoord, &gridlock::GdbRankCoordinator::commandSentToGdb, &preCoord,
            [&preSent](int rank, const QString& cmd) {
              preSent.append(QStringLiteral("R%1:%2").arg(rank).arg(cmd.trimmed()));
            });
    preCoord.initializeMockSession(1);
    preCoord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"%1\",line=\"2\",args=[]}\n")
               .arg(srcFile));
    preSent.clear();
    preCoord.flushCachedBreakpoints(0);
    QVERIFY2(!preSent.contains(QStringLiteral("R0:-break-insert -f 'solver_kernel'")),
             qPrintable(preSent.join(QStringLiteral(" | "))));
    QVERIFY2(preSent.contains(QStringLiteral("R0:-break-insert -d -f 'solver_kernel'")),
             qPrintable(preSent.join(QStringLiteral(" | "))));
  }
};

int run_execution_control_integration(int argc, char** argv) {
  TestExecutionControlIntegration tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_execution_control_integration.moc"
