/**
 * @file test_execution_control_core.cpp
 * @brief Unit tests for `EventPointRegistry`, `TriggerEvaluator`, `ActionPipeline`,
 *        `HitHistoryStore`, `BackendCapabilities`, and `BreakpointManager` delegation.
 */

#include <QObject>
#include <QStringList>
#include <QtTest/QtTest>

#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/BackendCapabilities.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/execution_control/TimepointTracker.hpp"
#include "core/execution_control/TriggerEvaluator.hpp"
#include "core/managers/BreakpointManager.hpp"

#include <chrono>
#include <cmath>

namespace {

using namespace gridlock::core::execution;

EventPointSpec makeSampleSpec(EventPointType type, const QString& target, const QString& group = {}) {
  EventPointSpec s;
  s.type = type;
  s.target = target;
  s.groupName = group;
  s.actions = {EventAction::suspend()};
  switch (type) {
    case EventPointType::SourceBreakpoint:
      s.file = QStringLiteral("solver.cpp");
      s.line = 248;
      break;
    case EventPointType::SymbolicBreakpoint:
      s.symbol = target;
      s.pending = true;
      break;
    case EventPointType::Watchpoint:
      s.watchExpression = target;
      s.watchAccess = IBackendCoordinator::WatchpointAccessMode::ReadWrite;
      break;
    case EventPointType::Catchpoint:
      s.catchKind = CatchpointEventKind::Syscall;
      s.catchFilter = target;
      break;
    case EventPointType::Tracepoint:
      s.file = QStringLiteral("halo.cpp");
      s.line = 42;
      s.actions = {EventAction::logMessage(QStringLiteral("iter={iter} residual={res}"))};
      break;
    case EventPointType::MpiEvent:
      s.mpiKind = MpiEventKind::CollectiveMismatch;
      s.mpiSymbolFilter = target;
      break;
    case EventPointType::Timepoint:
      s.file = QStringLiteral("solver.cpp");
      s.line = 112;
      s.endFile = QStringLiteral("solver.cpp");
      s.endLine = 189;
      s.endTarget = QStringLiteral("solver.cpp:189");
      s.actions.clear();
      break;
  }
  return s;
}

}  // namespace

class TestExecutionControlCore : public QObject {
  Q_OBJECT

 private slots:
  void testRegistryCrudFilteringDependencyChainingAndPresets() {
    EventPointRegistry reg;

    // Insert all 6 event point types across different scopes, groups, and enabled states.
    auto bpSrc = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("solver.cpp:248"), QStringLiteral("convergence"));
    bpSrc.scope = TriggerScope::rankRange(0, 7);
    bpSrc.condition = QStringLiteral("iter > 100");
    bpSrc.hitPolicy = HitPolicy::everyNth(10);
    const uint64_t idSrc = reg.addEventPoint(bpSrc);
    QVERIFY(idSrc > 0);

    auto bpSym = makeSampleSpec(EventPointType::SymbolicBreakpoint, QStringLiteral("MPI_Allreduce"), QStringLiteral("mpi"));
    const uint64_t idSym = reg.addEventPoint(bpSym);

    auto wp = makeSampleSpec(EventPointType::Watchpoint, QStringLiteral("residual_norm"), QStringLiteral("convergence"));
    wp.scope = TriggerScope::rankList({0, 4});
    wp.enabled = false;
    wp.dependsOnId = idSrc;  // Downstream watchpoint chained to `idSrc`!
    const uint64_t idWp = reg.addEventPoint(wp);

    auto cp = makeSampleSpec(EventPointType::Catchpoint, QStringLiteral("futex"), QStringLiteral("kernel"));
    const uint64_t idCp = reg.addEventPoint(cp);

    auto tp = makeSampleSpec(EventPointType::Tracepoint, QStringLiteral("halo.cpp:42"), QStringLiteral("halo"));
    const uint64_t idTp = reg.addEventPoint(tp);

    auto mpiEv = makeSampleSpec(EventPointType::MpiEvent, QStringLiteral("MPI_Barrier"), QStringLiteral("mpi"));
    const uint64_t idMpi = reg.addEventPoint(mpiEv);

    QCOMPARE(reg.size(), size_t(6));
    QVERIFY(reg.eventPoint(idSrc).has_value());
    QVERIFY(reg.eventPoint(idSrc)->displayCode.startsWith(QStringLiteral("BP-")));
    QVERIFY(reg.eventPoint(idWp)->displayCode.startsWith(QStringLiteral("WP-")));
    QVERIFY(!tp.hasSuspendAction());

    // Filtering by type, target substring, rank scope, enabled state, group, and dependency.
    EventPointFilter byType;
    byType.type = EventPointType::Watchpoint;
    QCOMPARE(reg.query(byType).size(), 1);
    QCOMPARE(reg.query(byType).front().id, idWp);

    EventPointFilter byTarget;
    byTarget.targetSubstring = QStringLiteral("MPI_");
    QCOMPARE(reg.query(byTarget).size(), 2);

    EventPointFilter byRank5;
    byRank5.matchingRank = 5;
    byRank5.enabledOnly = true;
    const auto rank5Active = reg.query(byRank5);
    // Rank 5 matches: idSrc (0-7), idSym (All), idCp (All), idTp (All), idMpi (All); idWp is disabled & {0,4}.
    QCOMPARE(rank5Active.size(), 5);

    EventPointFilter depOnly;
    depOnly.dependentOnly = true;
    QCOMPARE(reg.query(depOnly).size(), 1);
    QCOMPARE(reg.query(depOnly).front().id, idWp);

    // Hit-count increments & `depends_on_id` activation chaining!
    QCOMPARE(reg.incrementHitCount(idSrc), uint64_t(1));
    QCOMPARE(reg.incrementHitCount(idSrc), uint64_t(2));
    QCOMPARE(reg.eventPoint(idSrc)->hitCount, uint64_t(2));

    QVERIFY(!reg.eventPoint(idWp)->enabled);
    const QVector<uint64_t> activated = reg.activateDependentsOf(idSrc);
    QCOMPARE(activated, QVector<uint64_t>{idWp});
    QVERIFY(reg.eventPoint(idWp)->enabled);

    // Update & delete
    auto updatedCp = *reg.eventPoint(idCp);
    updatedCp.catchKind = CatchpointEventKind::Fork;
    updatedCp.catchFilter.clear();
    updatedCp.target = QStringLiteral("fork");
    QVERIFY(reg.updateEventPoint(updatedCp));
    QCOMPARE(reg.eventPoint(idCp)->catchKind, CatchpointEventKind::Fork);

    // TOML & JSON preset round-trip across all 6 event point types!
    const QString tomlPreset = reg.exportToToml(QStringLiteral("SolverPreset"));
    QVERIFY(!tomlPreset.isEmpty());
    EventPointRegistry fromToml;
    QString err;
    QVERIFY2(fromToml.importFromToml(tomlPreset, true, &err), qPrintable(err));
    QCOMPARE(fromToml.size(), size_t(6));
    QCOMPARE(fromToml.eventPoint(idWp)->dependsOnId, idSrc);
    QCOMPARE(fromToml.eventPoint(idWp)->watchAccess, IBackendCoordinator::WatchpointAccessMode::ReadWrite);
    QCOMPARE(fromToml.eventPoint(idSrc)->hitPolicy.kind, HitPolicyKind::EveryNthHit);
    QCOMPARE(fromToml.eventPoint(idSrc)->hitPolicy.threshold, uint32_t(10));

    const QByteArray jsonPreset = reg.exportToJson(QStringLiteral("SolverJsonPreset"));
    QVERIFY(!jsonPreset.isEmpty());
    EventPointRegistry fromJson;
    QVERIFY2(fromJson.importFromJson(jsonPreset, true, &err), qPrintable(err));
    QCOMPARE(fromJson.size(), size_t(6));
    QCOMPARE(fromJson.eventPoint(idMpi)->mpiKind, MpiEventKind::CollectiveMismatch);
    QCOMPARE(fromJson.eventPoint(idTp)->actions.size(), 1);
    QCOMPARE(fromJson.eventPoint(idTp)->actions.front().kind, EventActionKind::LogMessage);

    QVERIFY(reg.removeEventPoint(idSym));
    QVERIFY(reg.removeEventPoint(idMpi));
    QCOMPARE(reg.size(), size_t(4));
  }

  void testTriggerEvaluatorScopesHitPoliciesAndConditions() {
    // 1. Rank scopes: AllRanks, RankRange `0-7`, RankList `{1, 3, 9}`, CurrentThread `(2, 4)`
    QVERIFY(TriggerEvaluator::matchesScope(TriggerScope::allRanks(), 42, 1));

    const auto range07 = TriggerScope::parseSpec(QStringLiteral("0-7"));
    QCOMPARE(range07.kind, TriggerScopeKind::RankRange);
    QVERIFY(TriggerEvaluator::matchesScope(range07, 0));
    QVERIFY(TriggerEvaluator::matchesScope(range07, 7));
    QVERIFY(!TriggerEvaluator::matchesScope(range07, 8));

    const auto listSpec = TriggerScope::parseSpec(QStringLiteral("1, 3, 9"));
    QCOMPARE(listSpec.kind, TriggerScopeKind::RankList);
    QVERIFY(TriggerEvaluator::matchesScope(listSpec, 3));
    QVERIFY(!TriggerEvaluator::matchesScope(listSpec, 2));

    const auto threadSpec = TriggerScope::currentThread(2, 4);
    QVERIFY(TriggerEvaluator::matchesScope(threadSpec, 2, 4));
    QVERIFY(!TriggerEvaluator::matchesScope(threadSpec, 2, 1));
    QVERIFY(!TriggerEvaluator::matchesScope(threadSpec, 0, 4));

    // 2. Hit policies: Always, EveryNthHit(3), AfterNthHit(2), Once
    QVERIFY(TriggerEvaluator::matchesHitPolicy(HitPolicy::always(), 1));
    QVERIFY(!TriggerEvaluator::matchesHitPolicy(HitPolicy::everyNth(3), 1));
    QVERIFY(!TriggerEvaluator::matchesHitPolicy(HitPolicy::everyNth(3), 2));
    QVERIFY(TriggerEvaluator::matchesHitPolicy(HitPolicy::everyNth(3), 3));
    QVERIFY(TriggerEvaluator::matchesHitPolicy(HitPolicy::everyNth(3), 6));

    QVERIFY(!TriggerEvaluator::matchesHitPolicy(HitPolicy::afterNth(2), 1));
    QVERIFY(!TriggerEvaluator::matchesHitPolicy(HitPolicy::afterNth(2), 2));
    QVERIFY(TriggerEvaluator::matchesHitPolicy(HitPolicy::afterNth(2), 3));

    bool disableOnce = false;
    QVERIFY(TriggerEvaluator::matchesHitPolicy(HitPolicy::once(), 1, &disableOnce));
    QVERIFY(disableOnce);
    QVERIFY(!TriggerEvaluator::matchesHitPolicy(HitPolicy::once(), 2, &disableOnce));

    // 3. Full TriggerEvaluator::evaluate with condition callback
    EventPointSpec spec = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("main.cpp:18"));
    spec.scope = TriggerScope::rankRange(0, 3);
    spec.condition = QStringLiteral("step > 5");
    spec.hitPolicy = HitPolicy::everyNth(2);

    TriggerContext failCondCtx{1, 1, [](const QString&, int) { return false; }};
    const auto d0 = TriggerEvaluator::evaluate(spec, failCondCtx);
    QVERIFY(d0.scopeMatched);
    QVERIFY(!d0.conditionMatched);
    QVERIFY(!d0.countIncremented);
    QVERIFY(!d0.shouldFire);

    TriggerContext passCondCtx{1, 1, [](const QString&, int) { return true; }};
    const auto d1 = TriggerEvaluator::evaluate(spec, passCondCtx);
    QVERIFY(d1.countIncremented);
    QCOMPARE(d1.newHitCount, uint64_t(1));
    QVERIFY(!d1.shouldFire);  // Hit 1 of EveryNth(2)

    spec.hitCount = d1.newHitCount;
    const auto d2 = TriggerEvaluator::evaluate(spec, passCondCtx);
    QCOMPARE(d2.newHitCount, uint64_t(2));
    QVERIFY(d2.shouldFire);  // Hit 2 of EveryNth(2) fires!
  }

  void testActionPipelineOrderedExecutionAndNonStoppingTracepoints() {
    EventPointRegistry reg;
    ActionPipeline pipeline(&reg);

    QStringList executionOrder;
    QString lastLogged;
    QStringList lastDebuggerCmds;
    QString lastNotification;

    ActionExecutionHooks hooks;
    hooks.evaluateExpression = [](int rank, const QString& expr) {
      if (expr == QStringLiteral("rank")) return QString::number(rank);
      if (expr == QStringLiteral("norm")) return QStringLiteral("1.25e-4");
      return QStringLiteral("?");
    };
    hooks.logMessage = [&](int, const QString&, const QString& msg) {
      executionOrder.append(QStringLiteral("LogMessage"));
      lastLogged = msg;
    };
    hooks.captureStack = [&](int, int) {
      executionOrder.append(QStringLiteral("CaptureStack"));
      return QStringList{QStringLiteral("#0 solve() at solver.cpp:248"), QStringLiteral("#1 main() at main.cpp:18")};
    };
    hooks.createCheckpoint = [&](int, const QString&) {
      executionOrder.append(QStringLiteral("CreateCheckpoint"));
      return true;
    };
    hooks.captureMemory = [&](int, const QString&, uint64_t bytes) {
      executionOrder.append(QStringLiteral("CaptureMemory"));
      return QByteArray(static_cast<qsizetype>(bytes), '\x42');
    };
    hooks.executeLua = [&](int, const QString&) {
      executionOrder.append(QStringLiteral("ExecuteLua"));
      return true;
    };
    hooks.runDebuggerCommands = [&](int, const QStringList& cmds) {
      executionOrder.append(QStringLiteral("RunDebuggerCommands"));
      lastDebuggerCmds = cmds;
    };
    hooks.notifyUser = [&](const QString& msg) {
      executionOrder.append(QStringLiteral("NotifyUser"));
      lastNotification = msg;
    };
    pipeline.setHooks(hooks);

    // Downstream event point (initially disabled) + secondary event point to disable.
    auto downstream = makeSampleSpec(EventPointType::Watchpoint, QStringLiteral("divergence_flag"));
    downstream.enabled = false;
    const uint64_t idDownstream = reg.addEventPoint(downstream);

    auto toDisable = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("init.cpp:10"));
    toDisable.enabled = true;
    const uint64_t idToDisable = reg.addEventPoint(toDisable);

    // 1. Non-stopping multi-action tracepoint (NO `Suspend` action!):
    EventPointSpec nonStopTp = makeSampleSpec(EventPointType::Tracepoint, QStringLiteral("solver.cpp:248"));
    nonStopTp.actions = {
        EventAction::logMessage(QStringLiteral("r={rank} norm={norm}")),
        EventAction::captureStack(),
        EventAction::captureMemory(QStringLiteral("u_vec"), 64),
        EventAction::executeLua(QStringLiteral("gl.api.log('hit')")),
        EventAction::runDebuggerCommands({QStringLiteral("info locals")}),
        EventAction::enableEventPoint(idDownstream),
        EventAction::disableEventPoint(idToDisable),
        EventAction::notifyUser(QStringLiteral("Residual threshold reached")),
    };
    const uint64_t idTp = reg.addEventPoint(nonStopTp);

    SessionRuntimeContext gdbLiveCtx;
    gdbLiveCtx.backend = DebuggerBackendKind::GdbMi3;
    gdbLiveCtx.hasAttachedRankPid = true;
    gdbLiveCtx.hasLuaHost = true;

    const auto res1 = pipeline.processHit(idTp, TriggerContext{3, 1, {}}, gdbLiveCtx);
    QVERIFY(res1.fired);
    QVERIFY2(!res1.shouldSuspend, "Omitting Suspend must keep execution non-stopping!");
    QCOMPARE(lastLogged, QStringLiteral("r=3 norm=1.25e-4"));
    QCOMPARE(lastDebuggerCmds, QStringList{QStringLiteral("info locals")});
    QCOMPARE(lastNotification, QStringLiteral("Residual threshold reached"));
    QCOMPARE(executionOrder,
             (QStringList{QStringLiteral("LogMessage"), QStringLiteral("CaptureStack"),
                          QStringLiteral("CaptureMemory"), QStringLiteral("ExecuteLua"),
                          QStringLiteral("RunDebuggerCommands"), QStringLiteral("NotifyUser")}));
    QVERIFY(reg.eventPoint(idDownstream)->enabled);
    QVERIFY(!reg.eventPoint(idToDisable)->enabled);
    QCOMPARE(pipeline.history().records().size(), 1);
    QCOMPARE(pipeline.history().records().front().capturedFrames.size(), 2);
    QCOMPARE(pipeline.history().records().front().capturedMemory.size(), 64);

    // 2. Stopping breakpoint with `CreateCheckpoint` + `Suspend(CommunicatorRanks)`:
    executionOrder.clear();
    EventPointSpec stopBp = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("main.cpp:88"));
    stopBp.actions = {
        EventAction::createCheckpoint(QStringLiteral("pre-allreduce")),
        EventAction::suspend(SuspendScope::CommunicatorRanks),
    };
    const uint64_t idStop = reg.addEventPoint(stopBp);
    const auto res2 = pipeline.processHit(idStop, TriggerContext{0, 1, {}}, gdbLiveCtx);
    QVERIFY(res2.fired);
    QVERIFY(res2.shouldSuspend);
    QCOMPARE(res2.suspendScope, SuspendScope::CommunicatorRanks);
    QCOMPARE(executionOrder, QStringList{QStringLiteral("CreateCheckpoint")});
  }

  void testBackendCapabilitiesAndBreakpointManagerBridge() {
    // 1. GDB/MI3 with attached PID supports CoW checkpoints, syscall/fork/exec catchpoints.
    SessionRuntimeContext gdbAttached{DebuggerBackendKind::GdbMi3, true, false, true, 8};
    const auto gdbCaps = BackendCapabilities::query(DebuggerBackendKind::GdbMi3, gdbAttached);
    QVERIFY(gdbCaps.cowProcessCheckpoints);
    QVERIFY(gdbCaps.symbolicPendingBreakpoints);
    QVERIFY(gdbCaps.cppExceptionCatchpoints);
    QVERIFY(gdbCaps.syscallCatchpoints);
    QVERIFY(gdbCaps.forkExecCatchpoints);
    QVERIFY(gdbCaps.signalDispositionMatrix);

    // 2. GDB/MI3 WITHOUT attached rank PID (or remote target) & LLDB reject `CreateCheckpoint` cleanly!
    SessionRuntimeContext gdbDetached{DebuggerBackendKind::GdbMi3, false, false, true, 0};
    const auto detachedCheck = BackendCapabilities::validateAction(
        EventAction::createCheckpoint(QStringLiteral("snap")), gdbDetached);
    QVERIFY(!detachedCheck.supported);
    QVERIFY(!detachedCheck.reason.isEmpty());

    SessionRuntimeContext lldbAttached{DebuggerBackendKind::LldbDap, true, false, true, 4};
    const auto lldbCaps = BackendCapabilities::query(DebuggerBackendKind::LldbDap, lldbAttached);
    QVERIFY(lldbCaps.sourceBreakpoints);
    QVERIFY(lldbCaps.hardwareWatchpoints);
    QVERIFY(!lldbCaps.cowProcessCheckpoints);
    QVERIFY(!lldbCaps.symbolicPendingBreakpoints);
    QVERIFY(!lldbCaps.cppExceptionCatchpoints);
    QVERIFY(!lldbCaps.syscallCatchpoints);
    QVERIFY(!lldbCaps.forkExecCatchpoints);
    QVERIFY(!lldbCaps.libraryCatchpoints);
    QVERIFY(!lldbCaps.signalDispositionMatrix);

    const EventPointSpec symBp = makeSampleSpec(EventPointType::SymbolicBreakpoint, QStringLiteral("MPI_Send"));
    const auto lldbSymVal = BackendCapabilities::validateEventType(EventPointType::SymbolicBreakpoint, symBp, lldbAttached);
    QVERIFY(!lldbSymVal.supported);
    QVERIFY(!lldbSymVal.reason.isEmpty());

    EventPointSpec cpThrow = makeSampleSpec(EventPointType::Catchpoint, QStringLiteral("throw"));
    cpThrow.catchKind = CatchpointEventKind::CppThrow;
    const auto lldbThrowVal = BackendCapabilities::validateEventType(EventPointType::Catchpoint, cpThrow, lldbAttached);
    QVERIFY(!lldbThrowVal.supported);
    QVERIFY(!lldbThrowVal.reason.isEmpty());

    EventPointSpec cpSyscall = makeSampleSpec(EventPointType::Catchpoint, QStringLiteral("openat"));
    cpSyscall.catchKind = CatchpointEventKind::Syscall;
    cpSyscall.actions = {EventAction::createCheckpoint(), EventAction::suspend()};
    const auto lldbValidation = BackendCapabilities::validateEventPoint(cpSyscall, lldbAttached);
    QVERIFY(!lldbValidation.supported);
    QVERIFY(!lldbValidation.unsupportedActions.isEmpty());

    // ActionPipeline skips unsupported `CreateCheckpoint` without crashing while still honoring `Suspend`!
    EventPointRegistry reg;
    ActionPipeline pipeline(&reg);
    EventPointSpec bpWithCkpt = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("main.cpp:25"));
    bpWithCkpt.actions = {EventAction::createCheckpoint(), EventAction::suspend()};
    const uint64_t idBp = reg.addEventPoint(bpWithCkpt);
    const auto res = pipeline.processHit(idBp, TriggerContext{0, 1, {}}, gdbDetached);
    QVERIFY(res.fired);
    QVERIFY(res.shouldSuspend);
    QCOMPARE(res.skippedUnsupportedActions, QVector<EventActionKind>{EventActionKind::CreateCheckpoint});
    QVERIFY(!res.historyRecord.warnings.isEmpty());

    // 3. Verify `BreakpointManager` seamlessly delegates into `EventPointRegistry::instance()`!
    EventPointRegistry::instance().clear();
    auto& bpMgr = gridlock::core::BreakpointManager::instance();
    bpMgr.clearSymbolicBreakpoints();
    bpMgr.clearLogpoints();

    QVERIFY(bpMgr.addSymbolicBreakpoint(QStringLiteral("MPI_Send"), 0, QStringLiteral("count > 1024"), true));
    QVERIFY(bpMgr.addLogpoint(QStringLiteral("stencil.cpp"), 77, QStringLiteral("dt={dt}"), -1, {}, true));

    EventPointFilter symFilter;
    symFilter.type = EventPointType::SymbolicBreakpoint;
    symFilter.targetSubstring = QStringLiteral("MPI_Send");
    QCOMPARE(EventPointRegistry::instance().query(symFilter).size(), 1);

    EventPointFilter tpFilter;
    tpFilter.type = EventPointType::Tracepoint;
    QCOMPARE(EventPointRegistry::instance().query(tpFilter).size(), 1);

    QVERIFY(bpMgr.removeSymbolicBreakpoint(QStringLiteral("MPI_Send")));
    QCOMPARE(EventPointRegistry::instance().query(symFilter).size(), 0);
    bpMgr.clearLogpoints();
  }

  void testCrossRankCrossFileTimepointModelAndTelemetry() {
    EventPointRegistry reg;
    HitHistoryStore hist;
    EventPointSpec tp;
    tp.type = EventPointType::Timepoint;
    tp.file = QStringLiteral("/tmp/ws/main.cpp");
    tp.line = 12;
    tp.startScope = TriggerScope::rankList({1});
    tp.endFile = QStringLiteral("/tmp/ws/bob.cpp");
    tp.endLine = 2;
    tp.endScope = TriggerScope::rankList({2});
    const uint64_t id = reg.addEventPoint(tp);
    QVERIFY(id != 0);

    const auto stored = reg.eventPoint(id);
    QVERIFY(stored.has_value());
    QVERIFY(stored->isCrossRankTimepoint());
    QCOMPARE(stored->effectiveTargetLabel(),
             QStringLiteral("Rank 1 \u2022 main.cpp:12 -> Rank 2 \u2022 bob.cpp:2"));

    // Verify JSON & TOML serialization round-trips startScope and endScope.
    EventPointRegistry jsonReg;
    QVERIFY(jsonReg.importFromJson(reg.exportToJson(QStringLiteral("cross")), true));
    const auto jTp = jsonReg.eventPoint(id);
    QVERIFY(jTp.has_value() && jTp->isCrossRankTimepoint());
    QCOMPARE(jTp->effectiveTargetLabel(),
             QStringLiteral("Rank 1 \u2022 main.cpp:12 -> Rank 2 \u2022 bob.cpp:2"));

    EventPointRegistry tomlReg;
    QVERIFY(tomlReg.importFromToml(reg.exportToToml(QStringLiteral("cross")), true));
    const auto tTp = tomlReg.eventPoint(id);
    QVERIFY(tTp.has_value() && tTp->isCrossRankTimepoint());
    QCOMPARE(tTp->effectiveTargetLabel(),
             QStringLiteral("Rank 1 \u2022 main.cpp:12 -> Rank 2 \u2022 bob.cpp:2"));

    // Rank 1 hits T0, Rank 2 hits T1 350 us later -> cross-rank Δt matches and logs cleanly.
    TimepointTracker tracker;
    tracker.setRegistry(&reg);
    tracker.setHitHistoryStore(&hist);
    const auto t0 = TimepointTracker::Clock::now();
    tracker.recordStartHit(id, 1, t0);
    const auto dtMs = tracker.recordEndHit(id, 2, t0 + std::chrono::microseconds(350));
    QVERIFY(dtMs.has_value());
    QVERIFY(std::abs(*dtMs - 0.35) < 0.01);

    const auto log = tracker.hitLog(id);
    QCOMPARE(log.size(), 1);
    QCOMPARE(log[0].startRank, 1);
    QCOMPARE(log[0].endRank, 2);
    QVERIFY(log[0].formattedLine.contains(QStringLiteral("Rank 1 (main.cpp:12) -> Rank 2 (bob.cpp:2)")));
    QVERIFY(log[0].formattedLine.contains(QStringLiteral("\u0394t = 350.0 \u00B5s")));

    const auto recs = hist.recordsForEventPoint(id);
    QCOMPARE(recs.size(), 1);
    QVERIFY(recs[0].formattedLog.contains(QStringLiteral("Rank 1 (main.cpp:12) -> Rank 2 (bob.cpp:2)")));
  }

  void testSerializerValidationMergeRemappingRegistryCodesAndLuaWatchdog() {
    // 1. SourceBreakpoint and SymbolicBreakpoint share the BP-NNN counter without colliding.
    EventPointRegistry reg;
    EventPointSpec srcBp = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("solver.cpp:42"));
    EventPointSpec symBp = makeSampleSpec(EventPointType::SymbolicBreakpoint, QStringLiteral("MPI_Waitall"));
    const uint64_t srcId = reg.addEventPoint(srcBp);
    const uint64_t symId = reg.addEventPoint(symBp);
    QVERIFY(srcId != 0 && symId != 0);
    QCOMPARE(reg.eventPoint(srcId)->displayCode, QStringLiteral("BP-001"));
    QCOMPARE(reg.eventPoint(symId)->displayCode, QStringLiteral("BP-002"));

    // 2. Merge-mode JSON & TOML import remaps `dependsOnId` and `EventAction::targetEventPointId`.
    EventPointRegistry exportReg;
    EventPointSpec parentEp = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("init.cpp:10"));
    const uint64_t oldParentId = exportReg.addEventPoint(parentEp);
    EventPointSpec childEp = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("step.cpp:20"));
    childEp.dependsOnId = oldParentId;
    EventAction disableParent;
    disableParent.kind = EventActionKind::DisableEventPoint;
    disableParent.targetEventPointId = oldParentId;
    childEp.actions.append(disableParent);
    const uint64_t oldChildId = exportReg.addEventPoint(childEp);
    QVERIFY(oldParentId == 1 && oldChildId == 2);

    const QByteArray exportedJson = exportReg.exportToJson(QStringLiteral("merge_test"));
    const QString exportedToml = exportReg.exportToToml(QStringLiteral("merge_test"));

    // Target registry already occupies IDs 1 and 2, so merged items get IDs 3 and 4.
    QVERIFY(reg.importFromJson(exportedJson, false));
    QCOMPARE(reg.allEventPoints().size(), 4);
    const auto mergedParent = reg.eventPoint(3);
    const auto mergedChild = reg.eventPoint(4);
    QVERIFY(mergedParent.has_value() && mergedChild.has_value());
    QCOMPARE(mergedChild->dependsOnId, static_cast<uint64_t>(3));
    bool foundRemappedActionTarget = false;
    for (const auto& a : mergedChild->actions) {
      if (a.kind == EventActionKind::DisableEventPoint) {
        QCOMPARE(a.targetEventPointId, static_cast<uint64_t>(3));
        foundRemappedActionTarget = true;
      }
    }
    QVERIFY(foundRemappedActionTarget);

    QVERIFY(reg.importFromToml(exportedToml, false));
    QCOMPARE(reg.allEventPoints().size(), 6);
    const auto tomlMergedChild = reg.eventPoint(6);
    QVERIFY(tomlMergedChild.has_value());
    QCOMPARE(tomlMergedChild->dependsOnId, static_cast<uint64_t>(5));

    // 3. Malformed schema_version / out-of-range enum payloads are rejected WITHOUT wiping existing items!
    const int countBeforeMalformed = reg.allEventPoints().size();
    const QByteArray badVersionJson = R"({"schema_version": 99, "event_points": [{"type": "SourceBreakpoint", "file": "a.cpp", "line": 1}]})";
    QVERIFY(!reg.importFromJson(badVersionJson, true));
    QCOMPARE(reg.allEventPoints().size(), countBeforeMalformed);

    const QByteArray badEnumJson = R"({"schema_version": 1, "event_points": [{"type": "SourceBreakpoint", "file": "a.cpp", "line": 1, "watch_access": 999}]})";
    QVERIFY(!reg.importFromJson(badEnumJson, true));
    QCOMPARE(reg.allEventPoints().size(), countBeforeMalformed);

    const QString badVersionToml = QStringLiteral("schema_version = 42\n[[event_point]]\ntype = \"SourceBreakpoint\"\n");
    QVERIFY(!reg.importFromToml(badVersionToml, true));
    QCOMPARE(reg.allEventPoints().size(), countBeforeMalformed);

    // 4. ActionPipeline ExecuteLua reports executed status ONLY on success and aborts infinite loops via watchdog.
    EventPointRegistry luaReg;
    EventPointSpec luaEp = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("loop.cpp:5"));
    EventAction failAct = EventAction::executeLua(QStringLiteral("return 1"));
    luaEp.actions = {failAct};
    const uint64_t failId = luaReg.addEventPoint(luaEp);

    ActionPipeline pipeline(&luaReg);
    ActionExecutionHooks hooks;
    hooks.executeLua = [](int, const QString&) { return false; };
    pipeline.setHooks(hooks);
    SessionRuntimeContext rt{DebuggerBackendKind::GdbMi3, true, false, true, 1};
    const auto failedRes = pipeline.processHit(failId, TriggerContext{0, 1, {}}, rt);
    QVERIFY(failedRes.fired);
    QVERIFY(!failedRes.executedActions.contains(EventActionKind::ExecuteLua));
    QVERIFY(!failedRes.historyRecord.warnings.isEmpty());

#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
    pipeline.setHooks({});
    EventPointSpec infEp = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("loop.cpp:9"));
    infEp.actions = {EventAction::executeLua(QStringLiteral("while true do end"))};
    const uint64_t infId = luaReg.addEventPoint(infEp);
    const auto watchdogRes = pipeline.processHit(infId, TriggerContext{0, 1, {}}, rt);
    QVERIFY(watchdogRes.fired);
    QVERIFY(!watchdogRes.executedActions.contains(EventActionKind::ExecuteLua));
    QVERIFY(!watchdogRes.historyRecord.warnings.isEmpty());
#endif
  }

  void testEventPointFormattingNoPlaceholderReexpansion() {
    // Filenames containing literal "%3"/"%4"/"%5" sequences must NOT be re-expanded
    // by chained QString::arg() calls in effectiveTargetLabel() / effectiveTargetTooltip().
    EventPointSpec sameFileTp;
    sameFileTp.type = EventPointType::Timepoint;
    sameFileTp.file = QStringLiteral("/tmp/ws/solver%3Atest.cpp");
    sameFileTp.line = 12;
    sameFileTp.endFile = sameFileTp.file;
    sameFileTp.endLine = 48;
    sameFileTp.startScope = TriggerScope::rankList({1});
    sameFileTp.endScope = TriggerScope::rankList({1});
    QCOMPARE(sameFileTp.effectiveTargetLabel(), QStringLiteral("Rank 1 \u2022 solver%3Atest.cpp:12 -> :48"));
    QCOMPARE(sameFileTp.effectiveTargetTooltip(),
             QStringLiteral("Rank 1 \u2022 /tmp/ws/solver%3Atest.cpp:12 -> Rank 1 \u2022 /tmp/ws/solver%3Atest.cpp:48"));

    EventPointSpec crossRankTp = sameFileTp;
    crossRankTp.endFile = QStringLiteral("/tmp/ws/end%6Bfile.cpp");
    crossRankTp.endLine = 99;
    crossRankTp.endScope = TriggerScope::rankList({2});
    QCOMPARE(crossRankTp.effectiveTargetLabel(),
             QStringLiteral("Rank 1 \u2022 solver%3Atest.cpp:12 -> Rank 2 \u2022 end%6Bfile.cpp:99"));
    QCOMPARE(crossRankTp.effectiveTargetTooltip(),
             QStringLiteral("Rank 1 \u2022 /tmp/ws/solver%3Atest.cpp:12 -> Rank 2 \u2022 /tmp/ws/end%6Bfile.cpp:99"));

    EventPointSpec diffFileTp = sameFileTp;
    diffFileTp.endFile = QStringLiteral("/tmp/ws/other%5file.cpp");
    diffFileTp.endLine = 77;
    QCOMPARE(diffFileTp.effectiveTargetLabel(),
             QStringLiteral("Rank 1 \u2022 solver%3Atest.cpp:12 -> other%5file.cpp:77"));

    EventPointSpec pendingTp;
    pendingTp.type = EventPointType::Timepoint;
    pendingTp.file = QStringLiteral("/tmp/ws/pending%3.cpp");
    pendingTp.line = 21;
    pendingTp.startScope = TriggerScope::allRanks();
    QCOMPARE(pendingTp.effectiveTargetLabel(), QStringLiteral("All \u2022 pending%3.cpp:21 -> (pending T1)"));
    QCOMPARE(pendingTp.effectiveTargetTooltip(),
             QStringLiteral("All \u2022 /tmp/ws/pending%3.cpp:21 -> (pending T1)"));

    EventPointSpec srcBp;
    srcBp.type = EventPointType::SourceBreakpoint;
    srcBp.file = QStringLiteral("/tmp/ws/bp%2file.cpp");
    srcBp.line = 33;
    QCOMPARE(srcBp.effectiveTargetLabel(), QStringLiteral("bp%2file.cpp:33"));
    QCOMPARE(srcBp.effectiveTargetTooltip(), QStringLiteral("/tmp/ws/bp%2file.cpp:33"));
  }

  void testTimepointPathsReferToSameSource() {
    QVERIFY(!TimepointTracker::pathsReferToSameSource(QStringLiteral("/repo/a/main.cpp"),
                                                      QStringLiteral("/repo/b/main.cpp")));
    QVERIFY(TimepointTracker::pathsReferToSameSource(QStringLiteral("/repo/a/main.cpp"),
                                                     QStringLiteral("main.cpp")));
    QVERIFY(TimepointTracker::pathsReferToSameSource(QStringLiteral("main.cpp"),
                                                     QStringLiteral("/repo/b/main.cpp")));
    QVERIFY(TimepointTracker::pathsReferToSameSource(QStringLiteral("/repo/a/main.cpp"),
                                                     QStringLiteral("/repo/a/main.cpp")));
    QVERIFY(!TimepointTracker::pathsReferToSameSource(QStringLiteral("/repo/a/main.cpp"),
                                                      QStringLiteral("other.cpp")));
  }

  void testActionPipelineTracepointHitCountOnceAndSequence() {
    auto& reg = EventPointRegistry::instance();
    auto& hist = HitHistoryStore::instance();
    reg.clear();
    hist.clear();
    gridlock::core::BreakpointManager::instance().clearTraceTelemetry();

    EventPointSpec tp;
    tp.type = EventPointType::Tracepoint;
    tp.file = QStringLiteral("solver.cpp");
    tp.line = 77;
    tp.actions = {EventAction::logMessage(QStringLiteral("rank={rank} hit"))};
    const uint64_t tpId = reg.addEventPoint(tp);

    ActionPipeline pipeline(&reg);
    SessionRuntimeContext rt;
    rt.backend = DebuggerBackendKind::GdbMi3;

    const auto res = pipeline.processHit(tpId, TriggerContext{2, 1, {}}, rt);
    QVERIFY(res.fired);
    QCOMPARE(res.hitNumber, uint64_t{1});
    QCOMPARE(reg.eventPoint(tpId)->hitCount, uint64_t{1});
    QCOMPARE(pipeline.history().records().size(), 1);
    QCOMPARE(hist.records().size(), 0);
    QVERIFY(res.historyRecord.sequence > 0);
    QCOMPARE(res.historyRecord.sequence, pipeline.history().records().front().sequence);

    reg.clear();
    hist.clear();
  }

  void testEventPointSerializerReplaceEmitsRemovalAndAdvancesDisplayCode() {
    EventPointRegistry reg;
    const uint64_t origId = reg.addEventPoint(makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("old.cpp:10")));
    QVERIFY(origId > 0);

    // Export a JSON payload containing BP-005 so replace-mode import must emit removal and advance next BP sequence to BP-006.
    EventPointRegistry srcReg;
    EventPointSpec importedBp = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("new.cpp:20"));
    importedBp.id = 42;
    importedBp.displayCode = QStringLiteral("BP-005");
    (void)srcReg.addEventPoint(importedBp);
    const QByteArray payload = srcReg.exportToJson(QStringLiteral("replace_test"));

    QSignalSpy specRemovedSpy(&reg, &EventPointRegistry::eventPointSpecRemoved);
    QSignalSpy idRemovedSpy(&reg, &EventPointRegistry::eventPointRemoved);
    QString err;
    QVERIFY2(reg.importFromJson(payload, /*replaceExisting=*/true, &err), qPrintable(err));
    QCOMPARE(specRemovedSpy.count(), 1);
    QCOMPARE(idRemovedSpy.count(), 1);
    QCOMPARE(idRemovedSpy.at(0).at(0).toULongLong(), origId);

    // Adding a new SourceBreakpoint must get BP-006 rather than colliding with BP-001 or BP-005.
    const uint64_t nextId = reg.addEventPoint(makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("after.cpp:30")));
    QCOMPARE(reg.eventPoint(nextId)->displayCode, QStringLiteral("BP-006"));

    // Merge-mode import must remap dependsOnId BEFORE eventPointAdded fires.
    EventPointRegistry depSrc;
    EventPointSpec depA = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("a.cpp:1"));
    depA.file = QStringLiteral("a.cpp");
    depA.line = 1;
    depA.id = 100;
    const uint64_t aId = depSrc.addEventPoint(depA);
    EventPointSpec depB = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("b.cpp:2"));
    depB.file = QStringLiteral("b.cpp");
    depB.line = 2;
    depB.id = 200;
    depB.dependsOnId = aId;
    (void)depSrc.addEventPoint(depB);
    const QByteArray depJson = depSrc.exportToJson(QStringLiteral("merge_dep"));

    uint64_t observedDepOnAdd = 0;
    QObject::connect(&reg, &EventPointRegistry::eventPointAdded, [&](uint64_t addedId) {
      if (const auto sp = reg.eventPoint(addedId); sp && sp->file == QStringLiteral("b.cpp")) {
        observedDepOnAdd = sp->dependsOnId;
      }
    });
    QVERIFY(reg.importFromJson(depJson, /*replaceExisting=*/false, &err));
    QVERIFY(observedDepOnAdd > 0);
    QVERIFY(observedDepOnAdd != 100);
    QVERIFY(reg.contains(observedDepOnAdd));
  }

  void testExecuteLuaArgsTomlRoundTripAndHitTimeEvaluation() {
    // 1. Parse & format argument specs including Fortran subscripts and quoted commas.
    const QVector<LuaArgSpec> parsed = LuaArgSpec::parseArgList(
        QStringLiteral(R"(u_val=u(1, 5), err=residual, ptr=&buf[0], tag="step,check", threshold=1e-6, i, 42)"));
    QCOMPARE(parsed.size(), 7);
    QCOMPARE(parsed[0].name, QStringLiteral("u_val"));
    QCOMPARE(parsed[0].expression, QStringLiteral("u(1, 5)"));
    QCOMPARE(parsed[1].name, QStringLiteral("err"));
    QCOMPARE(parsed[1].expression, QStringLiteral("residual"));
    QCOMPARE(parsed[2].name, QStringLiteral("ptr"));
    QCOMPARE(parsed[2].expression, QStringLiteral("&buf[0]"));
    QCOMPARE(parsed[3].name, QStringLiteral("tag"));
    QCOMPARE(parsed[3].expression, QStringLiteral("\"step,check\""));
    QCOMPARE(parsed[4].name, QStringLiteral("threshold"));
    QCOMPARE(parsed[4].expression, QStringLiteral("1e-6"));
    QCOMPARE(parsed[5].name, QString());
    QCOMPARE(parsed[5].expression, QStringLiteral("i"));
    QCOMPARE(parsed[6].name, QString());
    QCOMPARE(parsed[6].expression, QStringLiteral("42"));

    // 2. TOML & JSON round-trip persistence of ExecuteLua lua_args.
    EventPointRegistry srcReg;
    EventPointSpec bp = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("solver.cpp:88"));
    bp.file = QStringLiteral("solver.cpp");
    bp.line = 88;
    bp.symbol = QStringLiteral("compute_step");
    bp.actions = {EventAction::executeLua(
        QStringLiteral(
            "local p1, p2 = ...\n"
            "assert(ctx.rank == 3)\n"
            "assert(ctx.hit_count == 1)\n"
            "assert(ctx.file == 'solver.cpp' and ctx.line == 88 and ctx['function'] == 'compute_step')\n"
            "assert(args.u_val == 3.25 and ctx.args.u_val == 3.25)\n"
            "assert(args.tag == 'step,check')\n"
            "assert(args.ptr == '0x7fff1234')\n"
            "assert(args.flag == true)\n"
            "assert(type(args.bad) == 'table' and args.bad.error ~= nil)\n"
            "assert(type(args.mut) == 'table' and string.find(args.mut.error, 'Read%-only') ~= nil)\n"
            "assert(p1 == 7 and p2 == 42 and arg[1] == 7 and arg[2] == 42)\n"
            "print(string.format('R%d u=%.2f p1=%d', ctx.rank, args.u_val, p1))\n"
            "return 'lua-return-ok'"),
        {
            LuaArgSpec{QStringLiteral("u_val"), QStringLiteral("u(1, 5)")},
            LuaArgSpec{QStringLiteral("tag"), QStringLiteral("\"step,check\"")},
            LuaArgSpec{QStringLiteral("ptr"), QStringLiteral("&buf[0]")},
            LuaArgSpec{QStringLiteral("flag"), QStringLiteral("is_converged")},
            LuaArgSpec{QStringLiteral("bad"), QStringLiteral("missing_sym")},
            LuaArgSpec{QStringLiteral("mut"), QStringLiteral("x = 99")},
            LuaArgSpec{QString(), QStringLiteral("i")},
            LuaArgSpec{QString(), QStringLiteral("42")},
        })};
    const uint64_t srcId = srcReg.addEventPoint(bp);
    QVERIFY(srcId > 0);

    const QString tomlText = srcReg.exportToToml(QStringLiteral("lua_args_test"));
    QVERIFY(tomlText.contains(QStringLiteral("lua_args")));
    EventPointRegistry dstReg;
    QString err;
    QVERIFY2(dstReg.importFromToml(tomlText, /*replaceExisting=*/true, &err), qPrintable(err));
    QCOMPARE(dstReg.allEventPoints().size(), 1);
    const EventPointSpec restored = dstReg.allEventPoints().front();
    QCOMPARE(restored.actions.size(), 1);
    QCOMPARE(restored.actions.front().luaArgs.size(), 8);
    QCOMPARE(restored.actions.front().luaArgs[0].name, QStringLiteral("u_val"));
    QCOMPARE(restored.actions.front().luaArgs[0].expression, QStringLiteral("u(1, 5)"));
    QCOMPARE(restored.actions.front().luaArgs[6].name, QString());
    QCOMPARE(restored.actions.front().luaArgs[6].expression, QStringLiteral("i"));

    // 3. Execute on hit with mock expression evaluator and verify ctx, args, ..., type coercion & print capture.
#if defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA
    ActionPipeline pipeline(&dstReg);
    QStringList loggedLines;
    ActionExecutionHooks hooks;
    hooks.evaluateExpression = [](int /*rank*/, const QString& expr) -> QString {
      if (expr == QStringLiteral("u(1, 5)")) return QStringLiteral("3.25");
      if (expr == QStringLiteral("&buf[0]")) return QStringLiteral("(double *) 0x7fff1234");
      if (expr == QStringLiteral("is_converged")) return QStringLiteral(".TRUE.");
      if (expr == QStringLiteral("i")) return QStringLiteral("7");
      return QStringLiteral("No symbol \"%1\" in current context.").arg(expr);
    };
    hooks.logMessage = [&](int /*rank*/, const QString& /*target*/, const QString& msg) {
      loggedLines.append(msg);
    };
    pipeline.setHooks(std::move(hooks));

    SessionRuntimeContext rt;
    rt.backend = DebuggerBackendKind::GdbMi3;
    TriggerContext tCtx{3, 2, {}};
    tCtx.file = QStringLiteral("solver.cpp");
    tCtx.line = 88;
    tCtx.function = QStringLiteral("compute_step");

    const ActionPipelineResult res = pipeline.processHit(restored.id, tCtx, rt);
    QVERIFY2(res.fired, "Expected EventPoint to fire");
    QVERIFY2(res.executedActions.contains(EventActionKind::ExecuteLua),
             qPrintable(res.historyRecord.warnings.join(QStringLiteral("; "))));
    QCOMPARE(res.historyRecord.luaOutputLines.size(), 2);
    QCOMPARE(res.historyRecord.luaOutputLines[0], QStringLiteral("R3 u=3.25 p1=7"));
    QCOMPARE(res.historyRecord.luaOutputLines[1], QStringLiteral("lua-return-ok"));
    QVERIFY(!loggedLines.isEmpty());
    QVERIFY(loggedLines.front().contains(QStringLiteral("R3 u=3.25 p1=7")));

    // 4. Watchdog aborts infinite loop even when arguments are supplied.
    EventPointSpec loopBp = makeSampleSpec(EventPointType::SourceBreakpoint, QStringLiteral("loop.cpp:10"));
    loopBp.actions = {EventAction::executeLua(
        QStringLiteral("while true do local _ = args.x end"),
        {LuaArgSpec{QStringLiteral("x"), QStringLiteral("1")}})};
    const uint64_t loopId = dstReg.addEventPoint(loopBp);
    const ActionPipelineResult loopRes = pipeline.processHit(loopId, TriggerContext{0, 1, {}}, rt);
    QVERIFY(!loopRes.executedActions.contains(EventActionKind::ExecuteLua));
    QVERIFY(!loopRes.historyRecord.warnings.isEmpty());
#endif
  }
};

QTEST_MAIN(TestExecutionControlCore)
#include "test_execution_control_core.moc"
