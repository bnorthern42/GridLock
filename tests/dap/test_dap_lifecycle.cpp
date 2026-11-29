/**
 * @file test_dap_lifecycle.cpp
 * @brief Implementation of DAP session lifecycle and output stream unit tests.
 *
 * Simulates DAP adapter stdout events, session disconnect requests, and
 * thread stop notifications for MPI ranks.
 */

#include "test_dap_lifecycle.hpp"

#include <unistd.h>

#include <QByteArray>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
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

    QByteArray lastWrittenData;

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
        QString prev = gridlock::core::ConfigManager::instance().getGlobalDapAdapterPath();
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
    QCOMPARE(dap.getProcessCount(), 0);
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
    dap.setRequestTimeoutMs(60);
    QCOMPARE(dap.requestTimeoutMs(), 60);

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

QTEST_GUILESS_MAIN(TestDapLifecycle)
