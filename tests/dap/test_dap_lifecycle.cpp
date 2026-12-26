/**
 * @file test_dap_lifecycle.cpp
 * @brief Implementation of DAP session lifecycle and output stream unit tests.
 *
 * Simulates DAP adapter stdout events, session disconnect requests, and
 * thread stop notifications for MPI ranks.
 */

#include "test_dap_lifecycle.hpp"

#include <csignal>
#include <unistd.h>

#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "../../src/core/hpc/dap/DapCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"

/**
 * @class MockDapCoordinatorLifecycle
 * @brief Test double capturing outbound adapter messages for lifecycle testing.
 */
class MockDapCoordinatorLifecycle : public DapCoordinator {
public:
    MockDapCoordinatorLifecycle() { m_state = SessionState::Running; }

    void setMockState(SessionState st) { m_state = st; }
    void setMockProcessCount(int count) { m_processCount = count; }
    SessionState mockState() const { return m_state; }
    QByteArray lastWrittenData;
    QList<QByteArray> allWrittenData;

protected:
    /**
     * @brief Reports adapter as running for mock lifecycle checks.
     * @return Always true in mock environment.
     */
    bool isAdapterRunning() const override { return true; }

    /**
     * @brief Records outbound adapter byte payload.
     * @param data Raw outbound bytes.
     */
    void writeToAdapter(const QByteArray& data) override {
        lastWrittenData = data;
        allWrittenData.append(data);
    }
};

/**
 * @brief Tests target stdout stream output event parsing and signal emission.
 */
void TestDapLifecycle::testOutputEvent() {
    MockDapCoordinatorLifecycle coordinator;

    // Spy on targetOutputReceived signal.
    QSignalSpy spy(&coordinator, &DapCoordinator::targetOutputReceived);

    // Construct DAP output event carrying stdout text.
    QByteArray json = "{\"type\":\"event\",\"event\":\"output\",\"body\":{\"category\":\"stdout\",\"output\":\"MPI Task 0 started\\n\"}}";
    QByteArray data = "Content-Length: " + QByteArray::number(json.size()) + "\r\n\r\n" + json;

    // Feed message into coordinator.
    coordinator.processRawData(data);
    QTest::qWait(50);
    QTest::qWait(50);

    // Verify signal caught output category and text.
    QCOMPARE(spy.count(), 1);
    QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toString(), QString("stdout"));
    QCOMPARE(args.at(1).toString(), QString("MPI Task 0 started\n"));
}

/**
 * @brief Tests terminateSession sending disconnect command with terminateDebuggee: true.
 */
void TestDapLifecycle::testDisconnectRequest() {
    MockDapCoordinatorLifecycle coordinator;

    // Initiate session termination.
    coordinator.terminateSession();

    // Verify disconnect request payload.
    QVERIFY(coordinator.lastWrittenData.contains("\"command\":\"disconnect\""));
    QVERIFY(coordinator.lastWrittenData.contains("\"terminateDebuggee\":true"));

    // Verify real DapCoordinator emits zero "QIODevice::write (QProcess): device not open"
    // warnings when sendRawMessage / evaluateExpression / stepOver / continueExecution / terminateSession
    // are called BEFORE startAdapter() and AFTER the adapter process has exited.
    static QStringList s_dapWriteWarnings;
    s_dapWriteWarnings.clear();
    const QtMessageHandler prevHandler = qInstallMessageHandler(
        [](QtMsgType type, const QMessageLogContext&, const QString& msg) {
            if (type == QtWarningMsg &&
                (msg.contains(QStringLiteral("QIODevice::write"), Qt::CaseInsensitive) ||
                 msg.contains(QStringLiteral("device not open"), Qt::CaseInsensitive))) {
                s_dapWriteWarnings.append(msg);
            }
        });

    DapCoordinator realDap;
    realDap.evaluateExpression(0, QStringLiteral("rank"));
    realDap.stepOver(1);
    realDap.continueExecution(1);
    realDap.terminateSession();

    realDap.startAdapter(QStringLiteral("/bin/cat"));
    QTest::qWait(50);
    if (auto* dapProc = realDap.findChild<QProcess*>()) {
        dapProc->closeWriteChannel();
    }
    realDap.evaluateExpression(0, QStringLiteral("rank"));
    realDap.stepOver(1);
    realDap.continueExecution(1);
    realDap.terminateSession();

    qInstallMessageHandler(prevHandler);
    QVERIFY2(s_dapWriteWarnings.isEmpty(),
             qPrintable(QStringLiteral("Unexpected DAP QIODevice::write warnings: ") + s_dapWriteWarnings.join(QStringLiteral(" | "))));
}

/**
 * @brief Tests thread identifier mapping to MPI rank IDs during stopped events.
 */
void TestDapLifecycle::testRankStateBroadcasting() {
    MockDapCoordinatorLifecycle coordinator;

    QSignalSpy spy(&coordinator, &DapCoordinator::executionStopped);

    // Simulating Rank 1 (threadId = 2)
    QByteArray json1 = "{\"type\":\"event\",\"event\":\"stopped\",\"body\":{\"reason\":\"breakpoint\",\"threadId\":2}}";
    QByteArray data1 = "Content-Length: " + QByteArray::number(json1.size()) + "\r\n\r\n" + json1;

    coordinator.processRawData(data1);
    QTest::qWait(50);
    QTest::qWait(50);
    QTest::qWait(50); // allow QtConcurrent to process

    // Thread 2 maps to Rank 1.
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().at(0).toInt(), 1); // Rank 1
    QCOMPARE(spy.first().at(1).toString(), QString("breakpoint"));
    spy.clear();

    // Simulating Rank 3 (threadId = 4)
    QByteArray json3 = "{\"type\":\"event\",\"event\":\"stopped\",\"body\":{\"reason\":\"step\",\"threadId\":4}}";
    QByteArray data3 = "Content-Length: " + QByteArray::number(json3.size()) + "\r\n\r\n" + json3;

    coordinator.processRawData(data3);
    QTest::qWait(50);
    QTest::qWait(50);
    QTest::qWait(50);

    // Thread 4 maps to Rank 3.
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().at(0).toInt(), 3); // Rank 3
    QCOMPARE(spy.first().at(1).toString(), QString("step"));
}

void TestDapLifecycle::testDetachedSlurmCancel() {
    QVERIFY(!DapCoordinator::cancelSlurmJobDetached(-1));
    QVERIFY(!DapCoordinator::cancelSlurmJobDetached(0));

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString logFile = tmpDir.filePath(QStringLiteral("scancel_detached.log"));
    const QString fakeScancel = tmpDir.filePath(QStringLiteral("scancel"));
    {
        QFile f(fakeScancel);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(QStringLiteral("#!/bin/sh\necho \"$1\" > \"%1\"\n").arg(logFile).toUtf8());
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
    QVERIFY(DapCoordinator::cancelSlurmJobDetached(88123, fakeScancel));
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        QFile lf(logFile);
        return lf.open(QIODevice::ReadOnly | QIODevice::Text) &&
               QString::fromUtf8(lf.readAll()).trimmed() == QStringLiteral("88123");
    })(), 3000);
}

void TestDapLifecycle::testPreLaunchBinaryVerification() {
    struct DapPathGuard {
        QString prev = gridlock::core::ConfigManager::instance().globalDapAdapterPath();
        ~DapPathGuard() { gridlock::core::ConfigManager::instance().setGlobalDapAdapterPath(prev); }
    } guard;

    // 1. Missing explicit binary path fails immediately without starting QProcess.
    QString err;
    QVERIFY(DapCoordinator::resolveAdapterExecutable(QStringLiteral("/nonexistent/gridlock_missing_lldb_dap"), &err).isEmpty());
    QVERIFY(err.contains(QStringLiteral("does not exist or is not executable")));

    DapCoordinator dap;
    QSignalSpy errSpy(&dap, &DapCoordinator::errorOccurred);
    QSignalSpy sessErrSpy(&dap, &IBackendCoordinator::sessionErrorOccurred);
    dap.startAdapter(QStringLiteral("/nonexistent/gridlock_missing_lldb_dap"));
    QCOMPARE(errSpy.count(), 1);
    QCOMPARE(sessErrSpy.count(), 1);
    auto* proc = dap.findChild<QProcess*>();
    QVERIFY(proc != nullptr && proc->state() == QProcess::NotRunning);

    // 2. Existing but non-executable file is rejected across validateLaunchEnvironment, launch, and attach.
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString nonExecFile = tmpDir.filePath(QStringLiteral("lldb-dap-not-exec"));
    {
        QFile f(nonExecFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("not executable\n");
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
    gridlock::core::ConfigManager::instance().setGlobalDapAdapterPath(nonExecFile);
    err.clear();
    QVERIFY(!dap.validateLaunchEnvironment(1, &err));
    QVERIFY(err.contains(QStringLiteral("not executable")));

    errSpy.clear();
    sessErrSpy.clear();
    dap.launchParallelSession(QStringLiteral("/bin/true"), 1);
    QCOMPARE(errSpy.count(), 1);
    QCOMPARE(sessErrSpy.count(), 1);
    QCOMPARE(dap.processCount(), 0);
    QCOMPARE(proc->state(), QProcess::NotRunning);

    errSpy.clear();
    sessErrSpy.clear();
    QVERIFY(!dap.attachToProcess(static_cast<qint64>(::getpid())));
    QCOMPARE(errSpy.count(), 1);
    QCOMPARE(sessErrSpy.count(), 1);
    QCOMPARE(proc->state(), QProcess::NotRunning);

    // 3. Bare missing executable name fails via PATH lookup; valid executable resolves cleanly.
    err.clear();
    QVERIFY(DapCoordinator::resolveAdapterExecutable(QStringLiteral("gridlock_nonexistent_dap_bin_xyz"), &err).isEmpty());
    QVERIFY(err.contains(QStringLiteral("PATH")));
    QCOMPARE(DapCoordinator::resolveAdapterExecutable(QStringLiteral("/bin/cat"), &err), QStringLiteral("/bin/cat"));
}

void TestDapLifecycle::testRequestTimeoutExpiration() {
    MockDapCoordinatorLifecycle dap;
    dap.setRequestTimeout(std::chrono::milliseconds(60));
    QCOMPARE(dap.requestTimeout(), std::chrono::milliseconds(60));

    QSignalSpy timeoutSpy(&dap, &DapCoordinator::requestTimedOut);
    QSignalSpy errSpy(&dap, &DapCoordinator::errorOccurred);
    QSignalSpy sessErrSpy(&dap, &IBackendCoordinator::sessionErrorOccurred);
    QSignalSpy evalSpy(&dap, &IBackendCoordinator::expressionEvaluated);

    // 1. Answered request is removed cleanly and never times out.
    const int okSeq = dap.sendRequest(QStringLiteral("stackTrace"), QJsonObject{{QStringLiteral("threadId"), 1}});
    QCOMPARE(dap.pendingRequestCount(), 1);
    const QByteArray okResp =
        QStringLiteral("{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"stackTrace\",\"body\":{\"stackFrames\":[]}}")
            .arg(okSeq).toUtf8();
    dap.processRawData("Content-Length: " + QByteArray::number(okResp.size()) + "\r\n\r\n" + okResp);
    QCOMPARE(dap.pendingRequestCount(), 0);
    QTest::qWait(90);
    QCOMPARE(timeoutSpy.count(), 0);

    // 2. Unanswered initialize, stackTrace, and evaluate requests expire, fire callbacks/signals, and clean up pending state.
    QString callbackErr;
    const int initSeq = dap.sendRequest(QStringLiteral("initialize"), QJsonObject{},
                                        [&](const QString& msg) { callbackErr = msg; });
    QVERIFY(initSeq > 0);
    dap.requestStackTrace(0);
    dap.evaluateExpression(0, QStringLiteral("my_var"));
    QCOMPARE(dap.pendingRequestCount(), 3);

    QTRY_COMPARE_WITH_TIMEOUT(dap.pendingRequestCount(), 0, 1500);
    QCOMPARE(timeoutSpy.count(), 3);
    QVERIFY(errSpy.count() >= 3);
    QVERIFY(callbackErr.contains(QStringLiteral("initialize")) && callbackErr.contains(QStringLiteral("timed out")));
    QCOMPARE(sessErrSpy.count(), 1);
    QCOMPARE(evalSpy.count(), 1);
    QVERIFY(evalSpy.first().at(2).toString().contains(QStringLiteral("timed out")));
}

void TestDapLifecycle::testDetachedHeatmapReadSafeAfterDestroy() {
    std::vector<double> sampleBuf = {1.5, 2.5, 3.5, 4.5};
    {
        auto dap = std::make_unique<MockDapCoordinatorLifecycle>();
        dap->dispatchAsyncHeatmapRead(::getpid(), reinterpret_cast<uintptr_t>(sampleBuf.data()), 2, 2);
        // Destroy immediately while detached QtConcurrent::run task may still be running or posting queued event.
        dap.reset();
    }
    QTest::qWait(80);
    QCoreApplication::processEvents();
    QVERIFY(true);
}

void TestDapLifecycle::testAttachedSessionDetachDoesNotKillExternalPid() {
    struct DapPathGuard {
        QString prev = gridlock::core::ConfigManager::instance().globalDapAdapterPath();
        ~DapPathGuard() { gridlock::core::ConfigManager::instance().setGlobalDapAdapterPath(prev); }
    } pathGuard;

    // Spawn an independent external OS process that must survive attached DAP session teardown.
    QProcess sleeper;
    sleeper.start(QStringLiteral("/bin/sleep"), {QStringLiteral("30")});
    QVERIFY(sleeper.waitForStarted(2000));
    const qint64 extPid = sleeper.processId();
    QVERIFY(extPid > 0);
    struct SleeperGuard {
        QProcess* p;
        ~SleeperGuard() {
            if (p && p->state() != QProcess::NotRunning) { p->kill(); p->waitForFinished(1000); }
        }
    } sg{&sleeper};

    gridlock::core::ConfigManager::instance().setGlobalDapAdapterPath(QStringLiteral("/bin/cat"));
    MockDapCoordinatorLifecycle dap;
    dap.setMockState(SessionState::Disconnected);
    QVERIFY(dap.attachToProcess(extPid));
    QVERIFY(QTest::qWaitFor([&]() { return dap.mockState() == SessionState::Running; }, 1000));

    // Simulate initialize response which clears m_pendingAttachPid and dispatches DAP attach.
    const QByteArray initResp = "{\"type\":\"response\",\"request_seq\":1,\"success\":true,\"command\":\"initialize\"}";
    dap.processRawData("Content-Length: " + QByteArray::number(initResp.size()) + "\r\n\r\n" + initResp);
    QVERIFY(dap.lastWrittenData.contains("\"command\":\"attach\""));

    // Stopping an attached session must pass terminateDebuggee=false and leave extPid alive.
    dap.lastWrittenData.clear();
    dap.stopSession();
    QVERIFY(dap.lastWrittenData.contains("\"command\":\"disconnect\""));
    QVERIFY(dap.lastWrittenData.contains("\"terminateDebuggee\":false"));
    QTest::qWait(50);
    QCOMPARE(::kill(static_cast<pid_t>(extPid), 0), 0);
    QCOMPARE(sleeper.state(), QProcess::Running);
}

void TestDapLifecycle::testFailedResponsesStateTransitionsAndFrameInvalidation() {
    MockDapCoordinatorLifecycle dap;

    // 1. Launching and Queued states transmit frames and register pending requests instead of silently dropping them.
    dap.setMockState(SessionState::Launching);
    const int launchInitSeq = dap.sendRequest(QStringLiteral("initialize"));
    QVERIFY(launchInitSeq > 0);
    QVERIFY(dap.lastWrittenData.contains("\"command\":\"initialize\""));
    QCOMPARE(dap.pendingRequestCount(), 1);

    dap.setMockState(SessionState::Queued);
    dap.lastWrittenData.clear();
    const int queuedCfgSeq = dap.sendRequest(QStringLiteral("configurationDone"));
    QVERIFY(queuedCfgSeq > 0);
    QVERIFY(dap.lastWrittenData.contains("\"command\":\"configurationDone\""));
    QCOMPARE(dap.pendingRequestCount(), 2);

    // Disconnected state rejects non-disconnect requests without inserting bogus keys.
    dap.setMockState(SessionState::Disconnected);
    dap.lastWrittenData.clear();
    dap.evaluateExpression(0, QStringLiteral("ignored_when_disconnected"));
    QVERIFY(dap.lastWrittenData.isEmpty());

    // 2. Frame cache invalidates before stateChanged(Paused)/executionStopped, on empty stackTrace, and on continue/continued.
    dap.setMockState(SessionState::Running);
    auto feedJson = [&](const QByteArray& json) {
        dap.processRawData("Content-Length: " + QByteArray::number(json.size()) + "\r\n\r\n" + json);
    };

    dap.requestStackTrace(0);
    const QJsonObject stDoc = QJsonDocument::fromJson(dap.lastWrittenData.mid(dap.lastWrittenData.indexOf("\r\n\r\n") + 4)).object();
    const int stSeq = stDoc["seq"].toInt();
    feedJson(QStringLiteral("{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"stackTrace\",\"body\":{\"stackFrames\":[{\"id\":77,\"name\":\"solve\",\"line\":12}]}}")
                 .arg(stSeq).toUtf8());
    QCOMPARE(dap.activeFrameId(0), 77);

    int frameIdSeenDuringStop = 999;
    connect(&dap, &DapCoordinator::executionStopped, [&](int rank, const QString&) {
        frameIdSeenDuringStop = dap.activeFrameId(rank);
    });
    feedJson("{\"type\":\"event\",\"event\":\"stopped\",\"body\":{\"reason\":\"step\",\"threadId\":1}}");
    QCOMPARE(frameIdSeenDuringStop, -1);
    QCOMPARE(dap.mockState(), SessionState::Paused);

    // Populate frame 88, then verify continueExecution transitions Paused -> Running and clears frame 88.
    const QJsonObject stDoc2 = QJsonDocument::fromJson(dap.lastWrittenData.mid(dap.lastWrittenData.indexOf("\r\n\r\n") + 4)).object();
    feedJson(QStringLiteral("{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"stackTrace\",\"body\":{\"stackFrames\":[{\"id\":88,\"name\":\"solve\",\"line\":13}]}}")
                 .arg(stDoc2["seq"].toInt()).toUtf8());
    QCOMPARE(dap.activeFrameId(0), 88);
    dap.continueExecution(1);
    QCOMPARE(dap.mockState(), SessionState::Running);
    QCOMPARE(dap.activeFrameId(0), -1);

    // DAP continued event also transitions Paused -> Running and clears active frame.
    dap.setMockState(SessionState::Paused);
    feedJson("{\"type\":\"event\",\"event\":\"continued\",\"body\":{\"threadId\":1,\"allThreadsContinued\":true}}");
    QCOMPARE(dap.mockState(), SessionState::Running);

    // 3. Failed DAP responses (success == false) clean up correlation maps and emit failure/empty completions.
    QSignalSpy evalSpy(&dap, &IBackendCoordinator::expressionEvaluated);
    QSignalSpy childSpy(&dap, &IBackendCoordinator::variableChildrenUpdated);
    QSignalSpy scopeSpy(&dap, &DapCoordinator::scopesUpdated);
    QSignalSpy stackSpy(&dap, &IBackendCoordinator::stackTraceUpdated);
    QSignalSpy errSpy(&dap, &DapCoordinator::errorOccurred);

    dap.evaluateExpression(0, QStringLiteral("missing_sym"));
    const int evalSeq = QJsonDocument::fromJson(dap.lastWrittenData.mid(dap.lastWrittenData.indexOf("\r\n\r\n") + 4)).object()["seq"].toInt();
    feedJson(QStringLiteral("{\"type\":\"response\",\"request_seq\":%1,\"success\":false,\"command\":\"evaluate\",\"message\":\"no symbol\"}").arg(evalSeq).toUtf8());
    QCOMPARE(evalSpy.count(), 1);
    QVERIFY(evalSpy.first().at(2).toString().contains(QStringLiteral("no symbol")));

    dap.requestVariableChildren(0, QStringLiteral("dapref:42:node"));
    const int vcSeq = QJsonDocument::fromJson(dap.lastWrittenData.mid(dap.lastWrittenData.indexOf("\r\n\r\n") + 4)).object()["seq"].toInt();
    feedJson(QStringLiteral("{\"type\":\"response\",\"request_seq\":%1,\"success\":false,\"command\":\"variables\",\"message\":\"expired varRef\"}").arg(vcSeq).toUtf8());
    QCOMPARE(childSpy.count(), 1);
    QVERIFY(childSpy.first().at(2).toList().isEmpty());

    dap.requestScopes(77, 0);
    const int scSeq = QJsonDocument::fromJson(dap.lastWrittenData.mid(dap.lastWrittenData.indexOf("\r\n\r\n") + 4)).object()["seq"].toInt();
    feedJson(QStringLiteral("{\"type\":\"response\",\"request_seq\":%1,\"success\":false,\"command\":\"scopes\",\"message\":\"invalid frame\"}").arg(scSeq).toUtf8());
    QCOMPARE(scopeSpy.count(), 1);
    QVERIFY(scopeSpy.first().at(1).toJsonArray().isEmpty());

    dap.requestStackTrace(0);
    const int stFailSeq = QJsonDocument::fromJson(dap.lastWrittenData.mid(dap.lastWrittenData.indexOf("\r\n\r\n") + 4)).object()["seq"].toInt();
    feedJson(QStringLiteral("{\"type\":\"response\",\"request_seq\":%1,\"success\":false,\"command\":\"stackTrace\",\"message\":\"thread running\"}").arg(stFailSeq).toUtf8());
    QVERIFY(stackSpy.count() >= 1 && stackSpy.last().at(1).value<QVector<StackFrameEntry>>().isEmpty());
    QVERIFY(errSpy.count() >= 4);
}

void TestDapLifecycle::testWriteVariableLocalsRefFallbackAndInstructionBroadcast() {
    MockDapCoordinatorLifecycle dap;
    dap.setMockState(SessionState::Paused);
    dap.setMockProcessCount(3);

    auto feedJson = [&](const QByteArray& json) {
        dap.processRawData("Content-Length: " + QByteArray::number(json.size()) + "\r\n\r\n" + json);
    };
    auto parseDapObj = [](const QByteArray& framed) -> QJsonObject {
        const int sep = framed.indexOf("\r\n\r\n");
        return (sep >= 0) ? QJsonDocument::fromJson(framed.mid(sep + 4)).object() : QJsonObject{};
    };

    // 1. Capture Locals variablesReference=42 from `scopes` response and verify writeVariableValue uses 42 (not 1).
    dap.requestScopes(7, 0);
    const int scSeq = parseDapObj(dap.lastWrittenData)["seq"].toInt();
    dap.allWrittenData.clear();
    feedJson(QStringLiteral(
                 "{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"scopes\","
                 "\"body\":{\"scopes\":[{\"name\":\"Locals\",\"variablesReference\":42},{\"name\":\"Registers\",\"variablesReference\":99}]}}")
                 .arg(scSeq)
                 .toUtf8());

    dap.allWrittenData.clear();
    dap.writeVariableValue(0, QStringLiteral("alpha"), QStringLiteral("123"));
    QCOMPARE(dap.allWrittenData.size(), 1);  // Must NOT unconditionally fire REPL `expr` alongside `setVariable`.
    const QJsonObject svReq = parseDapObj(dap.allWrittenData.first());
    QCOMPARE(svReq["command"].toString(), QStringLiteral("setVariable"));
    QCOMPARE(svReq["arguments"].toObject()["variablesReference"].toInt(), 42);
    QCOMPARE(svReq["arguments"].toObject()["name"].toString(), QStringLiteral("alpha"));
    QCOMPARE(svReq["arguments"].toObject()["value"].toString(), QStringLiteral("123"));

    // Only when `setVariable` returns success=false should DAP fall back to REPL `expr alpha = 123`.
    dap.allWrittenData.clear();
    feedJson(QStringLiteral(
                 "{\"type\":\"response\",\"request_seq\":%1,\"success\":false,\"command\":\"setVariable\",\"message\":\"unsupported\"}")
                 .arg(svReq["seq"].toInt())
                 .toUtf8());
    QCOMPARE(dap.allWrittenData.size(), 1);
    const QJsonObject fallbackReq = parseDapObj(dap.allWrittenData.first());
    QCOMPARE(fallbackReq["command"].toString(), QStringLiteral("evaluate"));
    QCOMPARE(fallbackReq["arguments"].toObject()["expression"].toString(), QStringLiteral("expr alpha = 123"));

    // 2. stepInstruction(-1) and nextInstruction(-1) broadcast across all 3 active ranks.
    dap.allWrittenData.clear();
    dap.stepInstruction(-1);
    QCOMPARE(dap.allWrittenData.size(), 3);
    for (int i = 0; i < 3; ++i) {
        const QJsonObject req = parseDapObj(dap.allWrittenData[i]);
        QCOMPARE(req["command"].toString(), QStringLiteral("stepIn"));
        QCOMPARE(req["arguments"].toObject()["threadId"].toInt(), i + 1);
        QCOMPARE(req["arguments"].toObject()["granularity"].toString(), QStringLiteral("instruction"));
    }

    dap.allWrittenData.clear();
    dap.nextInstruction(-1);
    QCOMPARE(dap.allWrittenData.size(), 3);
    for (int i = 0; i < 3; ++i) {
        const QJsonObject req = parseDapObj(dap.allWrittenData[i]);
        QCOMPARE(req["command"].toString(), QStringLiteral("next"));
        QCOMPARE(req["arguments"].toObject()["threadId"].toInt(), i + 1);
        QCOMPARE(req["arguments"].toObject()["granularity"].toString(), QStringLiteral("instruction"));
    }
}

void TestDapLifecycle::testReverseStepUnsupportedAndWatchpointFailureHandling() {
    MockDapCoordinatorLifecycle dap;
    dap.setMockProcessCount(2);
    dap.setMockState(SessionState::Paused);

    auto parseDapObj = [](const QByteArray& frame) -> QJsonObject {
        const int sep = frame.indexOf("\r\n\r\n");
        if (sep < 0) return {};
        return QJsonDocument::fromJson(frame.mid(sep + 4)).object();
    };
    auto feedJson = [&](const QByteArray& json) {
        const QByteArray frame = "Content-Length: " + QByteArray::number(json.size()) + "\r\n\r\n" + json;
        dap.processRawData(frame);
    };

    QSignalSpy errSpy(&dap, &DapCoordinator::errorOccurred);
    QSignalSpy sessErrSpy(&dap, &IBackendCoordinator::sessionErrorOccurred);
    QSignalSpy wpHitSpy(&dap, &IBackendCoordinator::watchpointHit);

    // 1. Reverse stepping commands emit DAP stepBack / reverseContinue; adapter unsupported errors must NOT kill session.
    dap.allWrittenData.clear();
    dap.reverseStepOver(0);
    dap.reverseContinue(0);
    dap.reverseStepInstruction(0);
    QCOMPARE(dap.allWrittenData.size(), 3);

    const QJsonObject revStepReq = parseDapObj(dap.allWrittenData[0]);
    const QJsonObject revContReq = parseDapObj(dap.allWrittenData[1]);
    const QJsonObject revInstReq = parseDapObj(dap.allWrittenData[2]);
    QCOMPARE(revStepReq["command"].toString(), QStringLiteral("stepBack"));
    QCOMPARE(revStepReq["arguments"].toObject()["threadId"].toInt(), 1);
    QCOMPARE(revContReq["command"].toString(), QStringLiteral("reverseContinue"));
    QCOMPARE(revInstReq["command"].toString(), QStringLiteral("stepBack"));
    QCOMPARE(revInstReq["arguments"].toObject()["granularity"].toString(), QStringLiteral("instruction"));

    for (const QJsonObject& req : {revStepReq, revContReq, revInstReq}) {
        feedJson(QStringLiteral(
                     "{\"type\":\"response\",\"request_seq\":%1,\"success\":false,\"command\":\"%2\",\"message\":\"Reverse execution unsupported\"}")
                     .arg(req["seq"].toInt())
                     .arg(req["command"].toString())
                     .toUtf8());
    }
    QCOMPARE(errSpy.count(), 3);
    QCOMPARE(sessErrSpy.count(), 0);
    QVERIFY(dap.mockState() == SessionState::Running || dap.mockState() == SessionState::Paused);

    // 2. Data watchpoint failure path A: dataBreakpointInfo returns success=false (cannot watch expression).
    errSpy.clear();
    dap.allWrittenData.clear();
    dap.setDataWatchpoint(QStringLiteral("bad_expr"), WatchpointAccessMode::Write, 0);
    QCOMPARE(dap.allWrittenData.size(), 1);
    const QJsonObject infoReqA = parseDapObj(dap.allWrittenData.first());
    QCOMPARE(infoReqA["command"].toString(), QStringLiteral("dataBreakpointInfo"));
    QCOMPARE(infoReqA["arguments"].toObject()["name"].toString(), QStringLiteral("bad_expr"));

    dap.allWrittenData.clear();
    feedJson(QStringLiteral(
                 "{\"type\":\"response\",\"request_seq\":%1,\"success\":false,\"command\":\"dataBreakpointInfo\",\"message\":\"Expression is not watchable\"}")
                 .arg(infoReqA["seq"].toInt())
                 .toUtf8());
    QCOMPARE(errSpy.count(), 1);
    QVERIFY(errSpy.first().at(0).toString().contains(QStringLiteral("not watchable")));
    QVERIFY(dap.allWrittenData.isEmpty());  // Must NOT issue setDataBreakpoints on info failure.

    // 3. Data watchpoint failure path B: dataBreakpointInfo succeeds, then setDataBreakpoints fails cleanly.
    errSpy.clear();
    dap.allWrittenData.clear();
    dap.setDataWatchpoint(QStringLiteral("halo[0]"), WatchpointAccessMode::ReadWrite, 0);
    QCOMPARE(dap.allWrittenData.size(), 1);
    const QJsonObject infoReqB = parseDapObj(dap.allWrittenData.first());
    dap.allWrittenData.clear();
    feedJson(QStringLiteral(
                 "{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"dataBreakpointInfo\",\"body\":{\"dataId\":\"0x7000:8\",\"description\":\"halo[0]\"}}")
                 .arg(infoReqB["seq"].toInt())
                 .toUtf8());
    QCOMPARE(dap.allWrittenData.size(), 1);
    const QJsonObject setBpReq = parseDapObj(dap.allWrittenData.first());
    QCOMPARE(setBpReq["command"].toString(), QStringLiteral("setDataBreakpoints"));

    feedJson(QStringLiteral(
                 "{\"type\":\"response\",\"request_seq\":%1,\"success\":false,\"command\":\"setDataBreakpoints\",\"message\":\"Hardware watchpoint registers exhausted\"}")
                 .arg(setBpReq["seq"].toInt())
                 .toUtf8());
    QCOMPARE(errSpy.count(), 1);
    QVERIFY(errSpy.first().at(0).toString().contains(QStringLiteral("exhausted")));
    QCOMPARE(sessErrSpy.count(), 0);

    // Removing the failed watchpoint sends an empty setDataBreakpoints list cleanly without crashing.
    dap.allWrittenData.clear();
    dap.removeDataWatchpoint(QStringLiteral("halo[0]"));
    QCOMPARE(dap.allWrittenData.size(), 1);
    const QJsonObject clearReq = parseDapObj(dap.allWrittenData.first());
    QCOMPARE(clearReq["command"].toString(), QStringLiteral("setDataBreakpoints"));
    QVERIFY(clearReq["arguments"].toObject()["breakpoints"].toArray().isEmpty());
    QCOMPARE(wpHitSpy.count(), 0);
}

void TestDapLifecycle::testLaunchEnvironmentNewlineParsing() {
    const QString rawEnv = QStringLiteral("FOO=bar baz\nEQ=a=b\nEMPTY=\n\n# ignored\nBADLINE\r\n");
    const QJsonArray parsed = DapCoordinator::buildLaunchEnvArray(rawEnv);
    QCOMPARE(parsed, (QJsonArray{QStringLiteral("EMPTY="), QStringLiteral("EQ=a=b"), QStringLiteral("FOO=bar baz")}));

    // End-to-end check: `initialize` response builds `launch` JSON with newline-parsed `arguments.env` in trusted workspace.
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    cfg.loadConfig();
    auto restoreCfg = qScopeGuard([&]() {
        cfg.setWorkspace(prevWs);
        if (hadCfgEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfgEnv);
        else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        cfg.loadConfig();
    });
    cfg.setWorkspace(wsDir.path());
    cfg.trustWorkspace(wsDir.path());
    auto ps = cfg.loadProjectSettings();
    ps.targetBinary = wsDir.filePath(QStringLiteral("demo_bin")).toStdString();
    ps.environmentVariables = rawEnv.toStdString();
    cfg.saveProjectSettings(ps);

    MockDapCoordinatorLifecycle dap;
    dap.allWrittenData.clear();
    const QByteArray initResp =
        "{\"type\":\"response\",\"request_seq\":1,\"success\":true,\"command\":\"initialize\",\"body\":{}}";
    const QByteArray framed =
        "Content-Length: " + QByteArray::number(initResp.size()) + "\r\n\r\n" + initResp;
    dap.processRawData(framed);

    QVERIFY(!dap.allWrittenData.isEmpty());
    const QByteArray& rawOut = dap.allWrittenData.last();
    const int hdrEnd = rawOut.indexOf("\r\n\r\n");
    QVERIFY(hdrEnd > 0);
    const QJsonObject launchReq = QJsonDocument::fromJson(rawOut.mid(hdrEnd + 4)).object();
    QCOMPARE(launchReq[QStringLiteral("command")].toString(), QStringLiteral("launch"));
    const QJsonArray envArr = launchReq[QStringLiteral("arguments")].toObject()[QStringLiteral("env")].toArray();
    QCOMPARE(envArr, (QJsonArray{QStringLiteral("EMPTY="), QStringLiteral("EQ=a=b"), QStringLiteral("FOO=bar baz")}));
}

void TestDapLifecycle::testLinuxThreadIdMappingSymbolicBreakpointsAndInitialScopes() {
    auto parseDapObj = [](const QByteArray& framed) -> QJsonObject {
        const int hdrEnd = framed.indexOf("\r\n\r\n");
        if (hdrEnd < 0) return {};
        return QJsonDocument::fromJson(framed.mid(hdrEnd + 4)).object();
    };
    auto feedJson = [](MockDapCoordinatorLifecycle& dap, const QByteArray& json) {
        dap.processRawData("Content-Length: " + QByteArray::number(json.size()) + "\r\n\r\n" + json);
    };

    // 1. Symbolic breakpoints queued before `initialized` must emit `setFunctionBreakpoints` before `configurationDone`.
    MockDapCoordinatorLifecycle dap;
    dap.setMockProcessCount(1);
    dap.setMockState(SessionState::Launching);
    dap.allWrittenData.clear();

    dap.setSymbolicBreakpoint(QStringLiteral("main"), QStringLiteral("argc > 0"), -1, true);
    dap.setSymbolicBreakpoint(QStringLiteral("GridField<double>::sum"), QString(), -1, true);
    QVERIFY(dap.allWrittenData.isEmpty());  // Queued until adapter `initialized` event.

    feedJson(dap, "{\"type\":\"event\",\"event\":\"initialized\"}");
    int funcBpIdx = -1;
    int cfgDoneIdx = -1;
    QJsonObject funcBpReq;
    for (int i = 0; i < dap.allWrittenData.size(); ++i) {
        const QJsonObject obj = parseDapObj(dap.allWrittenData[i]);
        const QString cmd = obj[QStringLiteral("command")].toString();
        if (cmd == QLatin1String("setFunctionBreakpoints")) {
            funcBpIdx = i;
            funcBpReq = obj;
        } else if (cmd == QLatin1String("configurationDone")) {
            cfgDoneIdx = i;
        }
    }
    QVERIFY2(funcBpIdx >= 0, "Expected setFunctionBreakpoints on initialized event");
    QVERIFY2(cfgDoneIdx > funcBpIdx, "setFunctionBreakpoints must be sent before configurationDone");
    const QJsonArray sentBps = funcBpReq[QStringLiteral("arguments")].toObject()[QStringLiteral("breakpoints")].toArray();
    QCOMPARE(sentBps.size(), 2);
    QCOMPARE(sentBps.at(0).toObject()[QStringLiteral("name")].toString(), QStringLiteral("GridField<double>::sum"));
    QCOMPARE(sentBps.at(1).toObject()[QStringLiteral("name")].toString(), QStringLiteral("main"));
    QCOMPARE(sentBps.at(1).toObject()[QStringLiteral("condition")].toString(), QStringLiteral("argc > 0"));

    // Live disable and remove resend updated setFunctionBreakpoints payloads.
    dap.allWrittenData.clear();
    dap.setSymbolicBreakpointEnabled(QStringLiteral("main"), false);
    QCOMPARE(dap.allWrittenData.size(), 1);
    QCOMPARE(parseDapObj(dap.allWrittenData.first())[QStringLiteral("arguments")].toObject()[QStringLiteral("breakpoints")].toArray().size(), 1);

    dap.allWrittenData.clear();
    dap.removeSymbolicBreakpoint(QStringLiteral("GridField<double>::sum"));
    QCOMPARE(dap.allWrittenData.size(), 1);
    QCOMPARE(parseDapObj(dap.allWrittenData.first())[QStringLiteral("arguments")].toObject()[QStringLiteral("breakpoints")].toArray().size(), 0);

    // 2. Large Linux OS kernel TID (e.g. 3727440) maps to logical rankId 0, preserves raw OS TID for stackTrace.
    QSignalSpy stopSpy(&dap, &DapCoordinator::executionStopped);
    dap.allWrittenData.clear();
    feedJson(dap, "{\"type\":\"event\",\"event\":\"stopped\",\"body\":{\"reason\":\"breakpoint\",\"threadId\":3727440}}");
    QCOMPARE(stopSpy.count(), 1);
    QCOMPARE(stopSpy.first().at(0).toInt(), 0);
    QCOMPARE(stopSpy.first().at(1).toString(), QStringLiteral("breakpoint"));

    QJsonObject stackReq;
    for (const QByteArray& raw : dap.allWrittenData) {
        const QJsonObject obj = parseDapObj(raw);
        if (obj[QStringLiteral("command")].toString() == QLatin1String("stackTrace")) stackReq = obj;
    }
    QVERIFY(!stackReq.isEmpty());
    QCOMPARE(stackReq[QStringLiteral("arguments")].toObject()[QStringLiteral("threadId")].toInt(), 3727440);

    // 3. Initial stackTrace response triggers `scopes` fetch automatically even without prior selectStackFrame().
    dap.allWrittenData.clear();
    feedJson(dap, QStringLiteral(
                      "{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"stackTrace\","
                      "\"body\":{\"stackFrames\":[{\"id\":901,\"name\":\"main\",\"source\":{\"path\":\"/tmp/demo.c\"},\"line\":14}]}}")
                      .arg(stackReq[QStringLiteral("seq")].toInt())
                      .toUtf8());
    QJsonObject scopesReq;
    for (const QByteArray& raw : dap.allWrittenData) {
        const QJsonObject obj = parseDapObj(raw);
        if (obj[QStringLiteral("command")].toString() == QLatin1String("scopes")) scopesReq = obj;
    }
    QVERIFY2(!scopesReq.isEmpty(), "Expected automatic initial scopes request on first stopped stackTrace");
    QCOMPARE(scopesReq[QStringLiteral("arguments")].toObject()[QStringLiteral("frameId")].toInt(), 901);

    // 3b. Nested lldb-dap Registers scope groups expand cleanly into flat leaf registers for RegisterView.
    QSignalSpy regSpy(&dap, &IBackendCoordinator::registersUpdated);
    dap.allWrittenData.clear();
    feedJson(dap, QStringLiteral(
                      "{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"scopes\","
                      "\"body\":{\"scopes\":[{\"name\":\"Locals\",\"variablesReference\":10},"
                      "{\"name\":\"Registers\",\"variablesReference\":20}]}}")
                      .arg(scopesReq[QStringLiteral("seq")].toInt())
                      .toUtf8());
    QCOMPARE(dap.allWrittenData.size(), 1);
    const QJsonObject regScopeReq = parseDapObj(dap.allWrittenData.first());
    QCOMPARE(regScopeReq[QStringLiteral("arguments")].toObject()[QStringLiteral("variablesReference")].toInt(), 20);

    dap.allWrittenData.clear();
    feedJson(dap, QStringLiteral(
                      "{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"variables\","
                      "\"body\":{\"variables\":[{\"name\":\"General Purpose Registers\",\"value\":\"\",\"variablesReference\":201},"
                      "{\"name\":\"Floating Point Registers\",\"value\":\"\",\"variablesReference\":202}]}}")
                      .arg(regScopeReq[QStringLiteral("seq")].toInt())
                      .toUtf8());
    QCOMPARE(regSpy.count(), 0);
    QCOMPARE(dap.allWrittenData.size(), 2);
    const QJsonObject grpReq1 = parseDapObj(dap.allWrittenData[0]);
    const QJsonObject grpReq2 = parseDapObj(dap.allWrittenData[1]);
    feedJson(dap, QStringLiteral(
                      "{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"variables\","
                      "\"body\":{\"variables\":[{\"name\":\"rip\",\"value\":\"0x0000000000401234\",\"variablesReference\":0},"
                      "{\"name\":\"rsp\",\"value\":\"0x00007fffffffdf00\",\"variablesReference\":0}]}}")
                      .arg(grpReq1[QStringLiteral("seq")].toInt())
                      .toUtf8());
    QCOMPARE(regSpy.count(), 0);
    feedJson(dap, QStringLiteral(
                      "{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"variables\","
                      "\"body\":{\"variables\":[{\"name\":\"xmm0\",\"value\":\"0x0000000000000000\",\"variablesReference\":0}]}}")
                      .arg(grpReq2[QStringLiteral("seq")].toInt())
                      .toUtf8());
    QCOMPARE(regSpy.count(), 1);
    QCOMPARE(regSpy.first().at(0).toInt(), 0);
    QCOMPARE(regSpy.first().at(1).toJsonArray().size(), 3);

    // 3c. Registered Watch expression evaluates immediately when Paused and falls back cleanly on inlined `.size()`.
    QSignalSpy evalSpy(&dap, &IBackendCoordinator::expressionEvaluated);
    dap.allWrittenData.clear();
    dap.registerWatchVariable(QStringLiteral("this->cells_.size()"));
    QCOMPARE(dap.allWrittenData.size(), 1);
    const QJsonObject watchReq = parseDapObj(dap.allWrittenData.first());
    QCOMPARE(watchReq[QStringLiteral("command")].toString(), QStringLiteral("evaluate"));
    QCOMPARE(watchReq[QStringLiteral("arguments")].toObject()[QStringLiteral("expression")].toString(),
             QStringLiteral("this->cells_.size()"));

    dap.allWrittenData.clear();
    feedJson(dap, QStringLiteral(
                      "{\"type\":\"response\",\"request_seq\":%1,\"success\":false,\"command\":\"evaluate\","
                      "\"body\":{\"error\":{\"id\":3,\"format\":\"error: Couldn't look up symbols: _ZNKSt6vectorIdSaIdEE4sizeEv\"}}}")
                      .arg(watchReq[QStringLiteral("seq")].toInt())
                      .toUtf8());
    QCOMPARE(evalSpy.count(), 0);
    QCOMPARE(dap.allWrittenData.size(), 1);
    const QJsonObject fallbackReq = parseDapObj(dap.allWrittenData.first());
    QCOMPARE(fallbackReq[QStringLiteral("arguments")].toObject()[QStringLiteral("expression")].toString(),
             QStringLiteral("this->cells_"));

    feedJson(dap, QStringLiteral(
                      "{\"type\":\"response\",\"request_seq\":%1,\"success\":true,\"command\":\"evaluate\","
                      "\"body\":{\"result\":\"size=16\"}}")
                      .arg(fallbackReq[QStringLiteral("seq")].toInt())
                      .toUtf8());
    QCOMPARE(evalSpy.count(), 1);
    QCOMPARE(evalSpy.first().at(0).toInt(), 0);
    QCOMPARE(evalSpy.first().at(1).toString(), QStringLiteral("this->cells_.size()"));
    QCOMPARE(evalSpy.first().at(2).toString(), QStringLiteral("16"));
    dap.unregisterWatchVariable(QStringLiteral("this->cells_.size()"));

    // 4. next, stepIn, and continue must send stored OS threadId 3727440 instead of hardcoded 1.
    dap.allWrittenData.clear();
    dap.stepOver(1);
    dap.stepInto(1);
    dap.continueExecution(0);
    dap.continueExecution(1);
    QCOMPARE(dap.allWrittenData.size(), 4);
    for (const QByteArray& raw : dap.allWrittenData) {
        const QJsonObject obj = parseDapObj(raw);
        QCOMPARE(obj[QStringLiteral("arguments")].toObject()[QStringLiteral("threadId")].toInt(), 3727440);
    }

    // 5. Global config.toml `[debugger] engine` is respected by ConfigManager::debuggerEngine().
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir cfgTmp;
    QTemporaryDir wsTmp;
    QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    auto restoreCfg = qScopeGuard([&]() {
        gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
        if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
        cfg.setWorkspace(prevWs);
        cfg.loadConfig();
    });
    {
        QFile f(cfgTmp.filePath(QStringLiteral("config.toml")));
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("schema_version = 1\n[debugger]\nengine = \"lldb-dap\"\n");
    }
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
    cfg.setWorkspace(wsTmp.path());
    cfg.loadConfig();
    QCOMPARE(cfg.debuggerEngine(), QStringLiteral("lldb-dap"));
}

int run_dap_lifecycle(int argc, char** argv) {
  TestDapLifecycle tc;
  return QTest::qExec(&tc, argc, argv);
}
