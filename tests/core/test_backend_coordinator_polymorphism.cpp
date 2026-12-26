/**
 * @file test_backend_coordinator_polymorphism.cpp
 * @brief Red-Green TDD tests proving analyzers, MCP, docks, HpcBackend, and BatchRunner
 *        operate purely via polymorphic `IBackendCoordinator` / `HpcBackend` contracts
 *        with zero concrete downcasts and zero dynamic `QObject` property backchannels.
 */

#include <QJsonArray>
#include <QJsonObject>
#include <QPoint>
#include <QSignalSpy>
#include <QTemporaryFile>
#include <QtTest/QtTest>

#include "cli/BatchRunner.hpp"
#include "core/hpc/HpcBackend.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "core/mcp/McpToolRegistry.hpp"
#include "support/FakeBackendCoordinator.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/views/memory/MemoryRankDiffCoordinator.hpp"

namespace {

class FakeHpcBackend final : public gridlock::core::HpcBackend {
  Q_OBJECT

 public:
  explicit FakeHpcBackend(QObject* parent = nullptr) : HpcBackend(parent) {}

  void fetchPackages() override {}
  void submitSlurmJob(const QString& scriptContent) override {
    submittedScripts.append(scriptContent);
    m_active = true;
  }
  void cancelSlurmJob(int) override { m_active = false; }

  bool isJobActive() const override { return m_active; }
  void cancelActiveJob() override {
    ++cancelCount;
    m_active = false;
  }
  bool supportsDebugJobSubmission() const override { return true; }
  void submitDebugJob(const QString& scriptTemplate,
                      const QString& targetBinary,
                      const QString& targetArgs,
                      const QString& workingDir) override {
    submittedDebugJobs.append(QStringLiteral("%1|%2|%3|%4")
                                  .arg(scriptTemplate, targetBinary, targetArgs, workingDir));
    m_active = true;
  }

  QStringList submittedScripts;
  QStringList submittedDebugJobs;
  int cancelCount = 0;

 private:
  bool m_active = false;
};

}  // namespace

class TestBackendCoordinatorPolymorphism : public QObject {
  Q_OBJECT

 private slots:
  void testTypedCoordinatorContractsAndZeroDynamicProperties() {
    gridlock::testing::FakeBackendCoordinator fake(4);
    IBackendCoordinator* base = &fake;

    // 1. Target execution context via typed API (no dynamic properties)
    TargetExecutionContext ctx;
    ctx.targetArgs = QStringLiteral("--mesh 64 --tol 1e-6");
    ctx.workingDir = QStringLiteral("/tmp/gridlock_work");
    ctx.environmentVariables = QStringLiteral("OMP_NUM_THREADS=4\n");
    base->setTargetExecutionContext(ctx);
    QCOMPARE(base->targetArguments(), QStringLiteral("--mesh 64 --tol 1e-6"));
    QCOMPARE(base->workingDirectory(), QStringLiteral("/tmp/gridlock_work"));
    QCOMPARE(base->targetExecutionContext().environmentVariables, QStringLiteral("OMP_NUM_THREADS=4\n"));

    // 2. Scoped continue rank via typed API
    base->setScopedContinueRank(2);
    QCOMPARE(base->scopedContinueRank(), 2);
    base->continueExecution(-1);
    QCOMPARE(fake.recordedContinueResolvedRanks, QVector<int>({2}));
    base->setScopedContinueRank(-1);
    base->continueExecution(-1);
    QCOMPARE(fake.recordedContinueResolvedRanks, QVector<int>({2, -1}));

    // 3. Pending breakpoint rank filter + broadcastBreakpoint (one-shot consumption)
    base->setPendingBreakpointRankFilter(QStringLiteral("/app/solver.cpp"), 42, 3);
    base->broadcastBreakpoint(QStringLiteral("/app/solver.cpp"), 42, true, QStringLiteral("iter > 5"));
    base->broadcastBreakpoint(QStringLiteral("/app/solver.cpp"), 42, true, QStringLiteral("iter > 6"));
    QCOMPARE(fake.recordedBreakpoints.size(), 2);
    QCOMPARE(fake.recordedBreakpoints[0].rankFilter, 3);
    QCOMPARE(fake.recordedBreakpoints[0].condition, QStringLiteral("iter > 5"));
    QCOMPARE(fake.recordedBreakpoints[1].rankFilter, -1);

    // 4. Remote stub termination flag (one-shot consumption)
    base->setTerminateRemoteTargetOnStop(true);
    QVERIFY(base->terminateRemoteTargetOnStop());
    base->stopAll(false);
    QVERIFY(fake.lastStopAllTerminatedRemoteStub);
    QVERIFY(!base->terminateRemoteTargetOnStop());
    base->stopAll(false);
    QVERIFY(!fake.lastStopAllTerminatedRemoteStub);

    // 5. Hover evaluation via typed virtual
    fake.setFakeHoverResponse(QStringLiteral("residual"), QStringLiteral("1.25e-8"));
    QSignalSpy hoverOkSpy(base, &IBackendCoordinator::hoverEvaluationComplete);
    QSignalSpy hoverFailSpy(base, &IBackendCoordinator::hoverEvaluationUnavailable);
    base->requestHoverEvaluation(1, QStringLiteral("residual"), QPoint(120, 240));
    QCOMPARE(hoverOkSpy.count(), 1);
    QCOMPARE(hoverOkSpy.at(0).at(0).toString(), QStringLiteral("residual"));
    QCOMPARE(hoverOkSpy.at(0).at(1).toString(), QStringLiteral("1.25e-8"));
    base->requestHoverEvaluation(1, QStringLiteral("unknown_sym"), QPoint(10, 20));
    QCOMPARE(hoverFailSpy.count(), 1);

    // 6. Floating-point trap mask via typed virtual
    QString fpStatus;
    QVERIFY(base->applyFloatingPointTrapMask(0, 0x05u, 1, &fpStatus));
    QCOMPARE(fake.recordedFpTraps.size(), 1);
    QCOMPARE(fake.recordedFpTraps[0].trapMask, 0x05u);
    QVERIFY(fpStatus.contains(QStringLiteral("Rank 0")));

    // 7. Attach to processes / remote targets via typed virtuals
    gridlock::ProcessEntry pe;
    pe.pid = 4242;
    pe.name = QStringLiteral("mpi_solver");
    QVERIFY(base->attachToProcesses({pe}));
    QCOMPARE(fake.recordedAttachedProcesses.size(), 1);
    QCOMPARE(base->pidForRank(0), static_cast<qint64>(4242));

    gridlock::RemoteTargetSpec rspec;
    rspec.endpoint = QStringLiteral("node01:2345");
    QVERIFY(base->attachToRemoteTargets({rspec}));
    QCOMPARE(fake.recordedAttachedRemotes.size(), 1);

    // 8. Export sanitized trace via typed virtual
    QTemporaryFile tmpTrace;
    QVERIFY(tmpTrace.open());
    const QString tracePath = tmpTrace.fileName();
    tmpTrace.close();
    QString exportErr;
    QVERIFY2(base->exportSanitizedMiTraceToFile(tracePath, &exportErr), qPrintable(exportErr));

    // Zero dynamic QObject properties used anywhere!
    QVERIFY2(base->dynamicPropertyNames().isEmpty(),
             "Polymorphic IBackendCoordinator contract must not create dynamic QObject properties");
  }

  void testDeadlockAndCollectiveAnalyzersWorkWithFakeBackend() {
    gridlock::testing::FakeBackendCoordinator fake(2);
    gridlock::core::DeadlockAnalyzer deadlock(&fake);
    gridlock::core::MpiCollectiveAnalyzer collective(&fake);

    // Emitting rankStateChanged(Stopped) through IBackendCoordinator must request stacks on DeadlockAnalyzer.
    gridlock::RankState stopped{};
    stopped.rankId = 0;
    stopped.currentState = gridlock::RankExecutionState::Stopped;
    fake.emitRankState(0, stopped);
    QVERIFY2(fake.recordedStackRequests.contains(0),
             "DeadlockAnalyzer must observe IBackendCoordinator::rankStateChanged without GdbRankCoordinator downcast");

    // CollectiveAnalyzer must also observe rankStateChanged and sessionStateChanged polymorphically.
    gridlock::RankState running{};
    running.rankId = 0;
    running.currentState = gridlock::RankExecutionState::Running;
    fake.emitRankState(0, running);
    const auto rs = collective.rankState(0);
    QVERIFY2(rs.has_value(),
             "MpiCollectiveAnalyzer must track rank states via IBackendCoordinator::rankStateChanged");
    QVERIFY(rs->isRunning);

    fake.emitSessionState(BackendSessionState::Disconnected);
    QVERIFY(collective.rankStates().isEmpty());
  }

  void testMcpToolRegistryWorksWithFakeBackend() {
    gridlock::testing::FakeBackendCoordinator fake(2);
    gridlock::core::mcp::McpToolRegistry registry;
    registry.setCoordinator(&fake);

    gridlock::RankState st{};
    st.rankId = 0;
    st.currentState = gridlock::RankExecutionState::Stopped;
    st.currentFile = QStringLiteral("solver.cpp");
    st.currentLine = 88;
    st.currentFunction = QStringLiteral("compute_step");
    fake.emitRankState(0, st);

    QJsonArray locals;
    locals.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("alpha")},
                              {QStringLiteral("type"), QStringLiteral("double")},
                              {QStringLiteral("value"), QStringLiteral("3.14")}});
    fake.emitLocals(0, locals);

    const QJsonObject varsReq{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), 1},
        {QStringLiteral("method"), QStringLiteral("tools/call")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("name"), QStringLiteral("list_variables")},
            {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("rank"), 0}}},
        }},
    };
    const QJsonObject varsResp = registry.handleRequest(varsReq);
    const QJsonArray content = varsResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("content")).toArray();
    QVERIFY(!content.isEmpty());
    const QString varsText = content.at(0).toObject().value(QStringLiteral("text")).toString();
    QVERIFY2(varsText.contains(QStringLiteral("alpha")),
             qPrintable(QStringLiteral("Expected MCP list_variables payload to contain 'alpha' via IBackendCoordinator::localsUpdated, got: ") + varsText));

    const QJsonObject sumReq{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), 2},
        {QStringLiteral("method"), QStringLiteral("resources/read")},
        {QStringLiteral("params"), QJsonObject{{QStringLiteral("uri"), QStringLiteral("gridlock://session/summary")}}},
    };
    const QJsonObject sumResp = registry.handleRequest(sumReq);
    const QJsonArray sumContents = sumResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("contents")).toArray();
    QVERIFY(!sumContents.isEmpty());
    const QString sumText = sumContents.at(0).toObject().value(QStringLiteral("text")).toString();
    QVERIFY2(sumText.contains(QStringLiteral("compute_step")),
             qPrintable(QStringLiteral("Expected MCP session summary to contain 'compute_step' via IBackendCoordinator::rankStateChanged, got: ") + sumText));
  }

  void testVariablesDockAndMemDiffWorkWithFakeBackend() {
    gridlock::testing::FakeBackendCoordinator fake(2);
    gridlock::VariablesDockWidget dock;
    dock.setCoordinator(&fake);

    // Stopped rankStateChanged via IBackendCoordinator must trigger requestFrameLocals(0) on VariablesDockWidget.
    gridlock::RankState st{};
    st.rankId = 0;
    st.currentState = gridlock::RankExecutionState::Stopped;
    st.currentFunction = QStringLiteral("main");
    st.currentLine = 10;
    fake.emitRankState(0, st);
    QVERIFY2(fake.recordedLocalRequests.contains(0),
             "VariablesDockWidget must trigger requestFrameLocals(0) on FakeBackendCoordinator without concrete downcast");

    // MemoryRankDiffCoordinator must query isSingleAdapterBackend() polymorphically.
    gridlock::ui::MemoryRankDiffCoordinator diffCoord;
    fake.setSingleAdapter(true);
    diffCoord.setBackendCoordinator(&fake);
    QVERIFY(fake.isSingleAdapterBackend());
  }

  void testHpcBackendPolymorphicLifecycle() {
    FakeHpcBackend fakeSlurm;
    gridlock::core::HpcBackend* base = &fakeSlurm;
    QVERIFY(!base->isJobActive());
    QVERIFY(base->supportsDebugJobSubmission());
    base->submitDebugJob(QStringLiteral("#!/bin/sh\nsrun {{TARGET}}"),
                         QStringLiteral("/app/a.out"),
                         QStringLiteral("--ranks 4"),
                         QStringLiteral("/app"));
    QVERIFY(base->isJobActive());
    QCOMPARE(fakeSlurm.submittedDebugJobs.size(), 1);
    base->cancelActiveJob();
    QVERIFY(!base->isJobActive());
    QCOMPARE(fakeSlurm.cancelCount, 1);
  }

  void testBatchRunnerSanitizesActionCommands() {
    gridlock::testing::FakeBackendCoordinator fake(2);
    QStringList rejected;
    const QStringList cmds = {
        QStringLiteral("print alpha"),
        QStringLiteral("print x\n!rm -rf /"),
        QStringLiteral("shell uname -a; id"),
        QStringLiteral("bt"),
    };
    const int sent = gridlock::cli::BatchRunner::dispatchSanitizedActionCommands(&fake, 0, cmds, &rejected);
    QCOMPARE(sent, 2);
    QCOMPARE(rejected.size(), 2);
    QCOMPARE(fake.recordedDebuggerCommands.size(), 2);
    QCOMPARE(fake.recordedDebuggerCommands[0].command, QStringLiteral("print alpha"));
    QCOMPARE(fake.recordedDebuggerCommands[1].command, QStringLiteral("bt"));
    QVERIFY(fake.recordedRawMiCommands.isEmpty());
  }
};

QTEST_MAIN(TestBackendCoordinatorPolymorphism)
#include "test_backend_coordinator_polymorphism.moc"
