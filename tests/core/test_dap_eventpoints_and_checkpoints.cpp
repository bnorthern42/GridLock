/**
 * @file test_dap_eventpoints_and_checkpoints.cpp
 * @brief Regression tests for Slice 2A: DAP rankStopped/osTid/watchpoint deferral/stopSession,
 *        GDB path-aware BP matching/checkpoints/multi-rank sync/stopAll, single-hit EventPoints,
 *        gutter preservation, CheckpointManager binding, ActionPipeline QPointer/non-reentrancy,
 *        and BackendCapabilities/EventPointEditorDialog gating.
 */

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/ActionPipelineLua.hpp"
#include "core/execution_control/BackendCapabilities.hpp"
#include "core/execution_control/CheckpointManager.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/hpc/dap/DapCoordinator.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

namespace {

using namespace gridlock::core::execution;

QJsonObject parseDapFrame(const QByteArray& frame) {
  const int sep = frame.indexOf("\r\n\r\n");
  if (sep < 0) return {};
  return QJsonDocument::fromJson(frame.mid(sep + 4)).object();
}

QByteArray encodeDapJson(const QJsonObject& obj) {
  const QByteArray body = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  return "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
}

class MockDapHarness : public DapCoordinator {
  Q_OBJECT
 public:
  explicit MockDapHarness(QObject* parent = nullptr) : DapCoordinator(parent) {}
  QList<QByteArray> written;
  bool adapterRunning = true;

  void setMockState(SessionState s) { m_state = s; }
  void setMockProcessCount(int n) { m_processCount = n; }
  SessionState mockState() const { return m_state; }

 protected:
  bool isAdapterRunning() const override { return adapterRunning; }
  void writeToAdapter(const QByteArray& data) override { written.append(data); }
};

class MockGdbHarness : public gridlock::GdbRankCoordinator {
  Q_OBJECT
 public:
  explicit MockGdbHarness(QObject* parent = nullptr) : gridlock::GdbRankCoordinator(parent) {}
  QHash<int, QStringList> rankCommands;
  bool hookedCommands = false;

  void seedRanks(int count) {
    initializeMockSession(count);
    for (int r = 0; r < count; ++r) {
      processGdbOutput(
          r, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",file=\"a.cpp\",line=\"5\"}\n"));
    }
    if (!hookedCommands) {
      hookedCommands = true;
      connect(this, &gridlock::GdbRankCoordinator::commandSentToGdb, this,
              [this](int rankId, const QString& cmd) { rankCommands[rankId].append(cmd); });
    }
  }
};

class AsyncNoOpCoordinator : public IBackendCoordinator {
  Q_OBJECT
 public:
  explicit AsyncNoOpCoordinator(QObject* parent = nullptr) : IBackendCoordinator(parent) {}
  int evalCalls = 0;

  void stepOver(int) override {}
  void stepInto(int) override {}
  void stepInstruction(int) override {}
  void continueExecution(int) override {}
  void pauseExecution(int) override {}
  void haltAll() override {}
  void launchParallelSession(const QString&, int) override {}
  void setBreakpoint(const QString&, int, const QString&, int) override {}
  void clearBreakpoints() override {}
  void evaluateExpression(int, const QString&) override { ++evalCalls; }
  void readMemory(int, const QString&, int) override {}
  void terminateSession() override {}
  int processCount() const override { return 1; }
  void requestStackAndThreads(int) override {}
  void selectStackFrame(int, int, int) override {}
  void sendDebuggerCommand(int, const QString&) override {}
  QString activeEngineName() const override { return QStringLiteral("gdb"); }
  qint64 pidForRank(int) const override { return 0; }
  bool attachToProcess(qint64) override { return false; }
  QString currentBinaryPath() const override { return {}; }
};

}  // namespace

class TestDapEventPointsAndCheckpoints : public QObject {
  Q_OBJECT

 private slots:
  void testDapRankStoppedOsTidReverseAndDeferredWatchpoints() {
    MockDapHarness dap;
    dap.setMockProcessCount(1);
    dap.setMockState(SessionState::Running);

    QSignalSpy rankStoppedSpy(&dap, &IBackendCoordinator::rankStopped);
    QSignalSpy threadsSpy(&dap, &IBackendCoordinator::threadsUpdated);
    QSignalSpy errSpy(&dap, &DapCoordinator::errorOccurred);

    // 1. DAP `stopped` -> `stackTrace` response must emit IBackendCoordinator::rankStopped with exact location.
    dap.written.clear();
    dap.processRawData(encodeDapJson(QJsonObject{
        {"type", "event"},
        {"event", "stopped"},
        {"body", QJsonObject{{"reason", "breakpoint"}, {"threadId", 1}}},
    }));
    QCOMPARE(rankStoppedSpy.count(), 0);
    int stackSeq = -1;
    for (const QByteArray& raw : dap.written) {
      const QJsonObject req = parseDapFrame(raw);
      if (req["command"].toString() == QLatin1String("stackTrace")) stackSeq = req["seq"].toInt(-1);
    }
    QVERIFY(stackSeq > 0);

    dap.processRawData(encodeDapJson(QJsonObject{
        {"type", "response"},
        {"request_seq", stackSeq},
        {"success", true},
        {"command", "stackTrace"},
        {"body",
         QJsonObject{{"stackFrames",
                      QJsonArray{QJsonObject{{"id", 10},
                                             {"name", "solve_step"},
                                             {"source", QJsonObject{{"path", "/tmp/solver.cpp"}}},
                                             {"line", 42},
                                             {"instructionPointerReference", "0x401234"}}}}}},
    }));
    QCOMPARE(rankStoppedSpy.count(), 1);
    const QList<QVariant> args = rankStoppedSpy.takeFirst();
    QCOMPARE(args.at(0).toInt(), 0);
    QCOMPARE(args.at(1).toInt(), 1);
    QCOMPARE(args.at(2).toString(), QStringLiteral("breakpoint"));
    QCOMPARE(args.at(3).toString(), QStringLiteral("/tmp/solver.cpp"));
    QCOMPARE(args.at(4).toInt(), 42);
    QCOMPARE(args.at(5).toString(), QStringLiteral("solve_step"));
    QCOMPARE(args.at(6).toULongLong(), 0x401234ULL);

    // 2. DAP `threads` without OS LWP in name must leave ThreadEntry::osTid == 0 (never logical threadId).
    threadsSpy.clear();
    dap.processRawData(encodeDapJson(QJsonObject{
        {"type", "response"},
        {"request_seq", 999},
        {"success", true},
        {"command", "threads"},
        {"body",
         QJsonObject{{"threads",
                      QJsonArray{QJsonObject{{"id", 7}, {"name", "worker-thread"}},
                                 QJsonObject{{"id", 8}, {"name", "Thread 0x7f00 (LWP 54321)"}}}}}},
    }));
    QCOMPARE(threadsSpy.count(), 1);
    const auto threads = threadsSpy.takeFirst().at(1).value<QVector<ThreadEntry>>();
    QCOMPARE(threads.size(), 2);
    QCOMPARE(threads[0].threadId, 7);
    QCOMPARE(threads[0].osTid, static_cast<int64_t>(0));
    QCOMPARE(threads[1].osTid, static_cast<int64_t>(54321));

    // 3. reverseStepInto must NOT call reverseStepOver (no stepBack sent), and reverse recording reports false.
    dap.written.clear();
    errSpy.clear();
    dap.setReverseRecordingEnabled(0, true);
    QVERIFY(!dap.isReverseRecordingEnabled(0));
    dap.reverseStepInto(0);
    QVERIFY2(dap.written.isEmpty(), "reverseStepInto on DAP must not send stepBack/reverseStepOver");
    QVERIFY(errSpy.count() >= 1);

    // 4. Deferred data watchpoints: queued when disconnected, flushed with real Locals variablesReference on scopes.
    dap.stopSession(true);
    QVERIFY(dap.currentBinaryPath().isEmpty());
    dap.written.clear();
    dap.adapterRunning = false;
    dap.setDataWatchpoint(QStringLiteral("residual"), IBackendCoordinator::WatchpointAccessMode::Write, 0);
    QVERIFY2(dap.written.isEmpty(), "setDataWatchpoint while disconnected must queue instead of sending");

    dap.adapterRunning = true;
    dap.setMockState(SessionState::Paused);
    dap.requestScopes(10, 0);
    int scopesSeq = -1;
    for (const QByteArray& raw : dap.written) {
      const QJsonObject req = parseDapFrame(raw);
      if (req["command"].toString() == QLatin1String("scopes")) scopesSeq = req["seq"].toInt(-1);
    }
    QVERIFY(scopesSeq > 0);
    dap.written.clear();
    dap.processRawData(encodeDapJson(QJsonObject{
        {"type", "response"},
        {"request_seq", scopesSeq},
        {"success", true},
        {"command", "scopes"},
        {"body", QJsonObject{{"scopes", QJsonArray{QJsonObject{{"name", "Locals"}, {"variablesReference", 77}}}}}},
    }));
    bool sentDataBpInfo = false;
    for (const QByteArray& raw : dap.written) {
      const QJsonObject req = parseDapFrame(raw);
      if (req["command"].toString() == QLatin1String("dataBreakpointInfo")) {
        sentDataBpInfo = true;
        QCOMPARE(req["arguments"].toObject()["name"].toString(), QStringLiteral("residual"));
        QCOMPARE(req["arguments"].toObject()["variablesReference"].toInt(), 77);
      }
    }
    QVERIFY2(sentDataBpInfo, "Queued watchpoint must flush with real Locals variablesReference after scopes");

    // 5. Base IBackendCoordinator::hasSymbolicBreakpoint default must be false.
    AsyncNoOpCoordinator baseCoord;
    QVERIFY(!baseCoord.hasSymbolicBreakpoint(QStringLiteral("main")));
  }

  void testGdbPathMatchingCheckpointsMultiRankAndStopAll() {
    MockGdbHarness gdb;
    gdb.seedRanks(3);

    // 1. Multi-rank setBreakpointForRanks({0, 2}) installs on BOTH rank 0 and rank 2 without deleting rank 0!
    gdb.rankCommands.clear();
    gdb.setBreakpointForRanks(QStringLiteral("/proj/a/util.cpp"), 10, QStringLiteral("x > 0"), {0, 2});
    QVERIFY(gdb.rankCommands[0].join('\n').contains(QStringLiteral("-break-insert")));
    QVERIFY(gdb.rankCommands[2].join('\n').contains(QStringLiteral("-break-insert")));
    QVERIFY(!gdb.rankCommands[1].join('\n').contains(QStringLiteral("-break-insert")));
    QVERIFY(!gdb.rankCommands[0].join('\n').contains(QStringLiteral("-break-delete")));

    // 2. Same-basename files in different directories must NOT collide on delete.
    gdb.processGdbOutput(
        0, QStringLiteral("^done,bkpt={number=\"1\",fullname=\"/proj/a/util.cpp\",line=\"10\"}\n"));
    gdb.processGdbOutput(
        0, QStringLiteral("^done,bkpt={number=\"2\",fullname=\"/proj/b/util.cpp\",line=\"10\"}\n"));
    gdb.rankCommands.clear();
    gdb.broadcastBreakpoint(QStringLiteral("/proj/a/util.cpp"), 10, false);
    const QString delCmds = gdb.rankCommands[0].join('\n');
    QVERIFY(delCmds.contains(QStringLiteral("-break-delete 1")));
    QVERIFY2(!delCmds.contains(QStringLiteral("-break-delete 2")),
             "Removing /proj/a/util.cpp:10 must not delete /proj/b/util.cpp:10");

    // 3. setReverseRecordingEnabled updates m_schedulerLockingMode accurately.
    gdb.setReverseRecordingEnabled(0, true);
    QCOMPARE(gdb.schedulerLockingMode(), QStringLiteral("on"));
    gdb.setReverseRecordingEnabled(0, false);
    QCOMPARE(gdb.schedulerLockingMode(), QStringLiteral("off"));

    // 4. Bare `^done` must NOT complete a pending 212 checkpoint creation; only `212^done` does.
    QSignalSpy cpSpy(&gdb, &IBackendCoordinator::checkpointsReady);
    gdb.createCheckpoint(0, QStringLiteral("snap-1"));
    gdb.processGdbOutput(0, QStringLiteral("~\"checkpoint 1: fork returned pid 4242\\n\"\n"));
    gdb.processGdbOutput(0, QStringLiteral("^done\n"));
    QCOMPARE(cpSpy.count(), 0);
    gdb.processGdbOutput(0, QStringLiteral("212^done\n"));
    QCOMPARE(cpSpy.count(), 1);

    // 5. Monotonic hover tokens allow concurrent hover evaluations without colliding on token 100.
    gdb.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={func=\"main\",file=\"a.cpp\",line=\"5\"}\n"));
    gdb.rankCommands.clear();
    gdb.evaluateHoverVariable(0, QStringLiteral("alpha"), QPoint(10, 20));
    gdb.evaluateHoverVariable(0, QStringLiteral("beta"), QPoint(30, 40));
    QVERIFY(gdb.rankCommands[0].size() >= 2);
    const QString hoverCmd1 = gdb.rankCommands[0][0];
    const QString hoverCmd2 = gdb.rankCommands[0][1];
    QVERIFY(!hoverCmd1.startsWith(QStringLiteral("100-")));
    QVERIFY(!hoverCmd2.startsWith(QStringLiteral("100-")));
    QVERIFY(hoverCmd1.section(QLatin1Char('-'), 0, 0) != hoverCmd2.section(QLatin1Char('-'), 0, 0));

    // 6. stopAll(true) outside destructor must not leave m_shuttingDown stuck true.
    gdb.stopAll(true);
    gdb.seedRanks(1);
    gdb.rankCommands.clear();
    gdb.setBreakpoint(QStringLiteral("/proj/a/util.cpp"), 20, QString(), 0);
    QVERIFY(!gdb.rankCommands[0].isEmpty());
  }

  void testSingleHitEventPointsGutterPreservationAndCheckpointBinding() {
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
      CheckpointManager::instance().setCoordinator(nullptr);
      reg.clear();
      hist.clear();
      cfg.setWorkspace(prevWs);
      cfg.setConfigDirectoryOverride(prevCfgDir);
    });

    // 1. SourceCodeViewGutter refresh must preserve rich EventPointRegistry specs (actions, hitPolicy, rank scope, condition).
    const QString srcPath = wsDir.filePath(QStringLiteral("solver.cpp"));
    {
      QFile f(srcPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("int main() {\n  int x = 1;\n  int y = x + 2;\n  return y;\n}\n");
    }
    EventPointSpec rich;
    rich.type = EventPointType::SourceBreakpoint;
    rich.file = QFileInfo(srcPath).absoluteFilePath();
    rich.line = 3;
    rich.condition = QStringLiteral("x == 1");
    rich.hitPolicy = HitPolicy::everyNth(3);
    rich.scope = TriggerScope::rankList({0, 2});
    rich.actions = {EventAction::captureStack(), EventAction::createCheckpoint(QStringLiteral("c1")),
                    EventAction::suspend()};
    rich.target = rich.effectiveTargetLabel();
    const uint64_t richId = reg.addEventPoint(rich);
    QVERIFY(richId > 0);

    gridlock::ui::SourceCodeView view;
    view.setCurrentFile(srcPath);
    view.setSourceCode(QStringLiteral("int main() {\n  int x = 1;\n  int y = x + 2;\n  return y;\n}\n"));
    QVERIFY(view.setBreakpointQuietly(3, true, true));

    const auto afterGutter = reg.eventPoint(richId);
    QVERIFY(afterGutter.has_value());
    QCOMPARE(afterGutter->condition, QStringLiteral("x == 1"));
    QCOMPARE(afterGutter->hitPolicy.kind, HitPolicyKind::EveryNthHit);
    QCOMPARE(afterGutter->hitPolicy.threshold, 3u);
    QCOMPARE(afterGutter->scope.kind, TriggerScopeKind::RankList);
    QCOMPARE(afterGutter->scope.ranks, QVector<int>({0, 2}));
    QCOMPARE(afterGutter->actions.size(), 3);

    // 2. MainWindow::setCoordinator binds CheckpointManager::instance() and clears it on nullptr;
    //    emitting both rankStopped and onRankStateChanged records exactly ONE hit!
    AsyncNoOpCoordinator coord;
    gridlock::ui::MainWindow mw;
    mw.setCoordinator(&coord);
    QCOMPARE(CheckpointManager::instance().coordinator(), static_cast<IBackendCoordinator*>(&coord));

    EventPointSpec bp;
    bp.type = EventPointType::SourceBreakpoint;
    bp.file = QFileInfo(srcPath).absoluteFilePath();
    bp.line = 2;
    bp.target = bp.effectiveTargetLabel();
    bp.actions = {EventAction::suspend()};
    const uint64_t bpId = reg.addEventPoint(bp);

    gridlock::RankState st;
    st.rankId = 0;
    st.setExecutionState(gridlock::RankExecutionState::Stopped);
    st.currentFile = bp.file;
    st.currentLine = 2;
    st.currentFunction = QStringLiteral("main");
    emit coord.rankStopped(0, 1, QStringLiteral("breakpoint-hit"), bp.file, 2, QStringLiteral("main"), 0x401000ULL);
    mw.onRankStateChanged(0, st);
    QApplication::processEvents();
    QCOMPARE(reg.eventPoint(bpId)->hitCount, static_cast<uint64_t>(1));
    QCOMPARE(hist.recordsForEventPoint(bpId).size(), 1);

    mw.setCoordinator(nullptr);
    QCOMPARE(CheckpointManager::instance().coordinator(), nullptr);
  }

  void testActionPipelineQPointerAndNonReentrantLuaEval() {
    auto* tempReg = new EventPointRegistry();
    auto* tempCoord = new AsyncNoOpCoordinator();
    auto* tempCkpt = new CheckpointManager();
    ActionPipeline pipeline(tempReg);
    pipeline.setCoordinator(tempCoord);
    pipeline.setCheckpointManager(tempCkpt);

    // Non-reentrant evaluateLuaActionArgs must NOT spin a nested QEventLoop on an async coordinator.
    const auto args = evaluateLuaActionArgs({LuaArgSpec{QStringLiteral("x"), QStringLiteral("x")}}, 0, {}, tempCoord,
                                            false, 50);
    QCOMPARE(tempCoord->evalCalls, 1);
    QCOMPARE(args.size(), 1);
    QCOMPARE(args[0].kind, LuaEvaluatedKind::Error);
    QVERIFY(args[0].strVal.contains(QStringLiteral("nested event-loop")));

    // Deleting registry/coordinator/checkpointManager must leave QPointer members null and processHit safe.
    delete tempCkpt;
    delete tempCoord;
    delete tempReg;
    QCOMPARE(pipeline.checkpointManager(), nullptr);
    const ActionPipelineResult res = pipeline.processHit(1, TriggerContext{0, 1, {}}, {});
    QVERIFY(!res.fired);
  }

  void testLldbDapCapabilitiesAndEventPointEditorDialogValidation() {
    SessionRuntimeContext lldbCtx{DebuggerBackendKind::LldbDap, true, false, true, 1};
    const auto caps = BackendCapabilities::query(DebuggerBackendKind::LldbDap, lldbCtx);
    QVERIFY(caps.sourceBreakpoints);
    QVERIFY(caps.symbolicPendingBreakpoints);
    QVERIFY(caps.hardwareWatchpoints);
    QVERIFY(caps.readWatchpoints);
    QVERIFY(caps.nonStoppingTracepoints);
    QVERIFY(caps.debuggerCommandLists);
    QVERIFY(!caps.mpiEventPoints);
    QVERIFY(!caps.cppExceptionCatchpoints);
    QVERIFY(!caps.syscallCatchpoints);
    QVERIFY(!caps.forkExecCatchpoints);
    QVERIFY(!caps.libraryCatchpoints);
    QVERIFY(!caps.cowProcessCheckpoints);
    QVERIFY(!caps.signalDispositionMatrix);
    QVERIFY(!caps.schedulerLocking);

    EventPointRegistry reg;
    gridlock::ui::EventPointEditorDialog dlg(&reg);
    dlg.setRuntimeContext(lldbCtx);

    // Catchpoint and MPI Event must be disabled in eventTypeCombo under LLDB-DAP.
    auto* typeModel = qobject_cast<QStandardItemModel*>(dlg.eventTypeCombo()->model());
    QVERIFY(typeModel != nullptr);
    const int catchIdx = dlg.eventTypeCombo()->findData(static_cast<int>(EventPointType::Catchpoint));
    const int mpiIdx = dlg.eventTypeCombo()->findData(static_cast<int>(EventPointType::MpiEvent));
    QVERIFY(catchIdx >= 0 && mpiIdx >= 0);
    QVERIFY(!(typeModel->item(catchIdx)->flags() & Qt::ItemIsEnabled));
    QVERIFY(!(typeModel->item(mpiIdx)->flags() & Qt::ItemIsEnabled));

    // Attempting to accept an unsupported Catchpoint on LLDB-DAP must fail validation cleanly without mutating registry.
    dlg.setEventType(EventPointType::Catchpoint);
    dlg.setTargetInputText(QStringLiteral("std::runtime_error"));
    dlg.accept();
    QCOMPARE(dlg.createdEventPointId(), static_cast<uint64_t>(0));
    QCOMPARE(reg.size(), static_cast<size_t>(0));
    QVERIFY(dlg.validationLabel() != nullptr && !dlg.validationLabel()->text().isEmpty());
  }
};

QTEST_MAIN(TestDapEventPointsAndCheckpoints)
#include "test_dap_eventpoints_and_checkpoints.moc"
