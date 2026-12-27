/**
 * @file test_process_runner.cpp
 * @brief Unit tests for `IProcessRunner`, `TrustedProcessRunner` (trust gates, Git hardening,
 *        locale guards, output byte caps, timeouts, POSIX process-group grandchild teardown,
 *        destructor safety), and `MockProcessRunner`.
 */

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <atomic>
#include <cerrno>
#include <memory>
#include <mutex>

#if defined(__unix__) || defined(__APPLE__)
#include <signal.h>
#endif

#include "core/binary/ElfBinaryInspector.hpp"
#include "core/hpc/analysis/CaliperQueryRunner.hpp"
#include "core/hpc/system/LocalSlurmBackend.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/process/IProcessRunner.hpp"
#include "core/process/MockProcessRunner.hpp"
#include "core/process/ProcessTypes.hpp"
#include "core/process/TrustedProcessRunner.hpp"

using namespace gridlock::core::process;

namespace {

bool isPidAlive(qint64 pid) {
#if defined(__unix__) || defined(__APPLE__)
  if (pid <= 0) return false;
  if (::kill(static_cast<pid_t>(pid), 0) == 0) return true;
  return errno == EPERM;
#else
  (void)pid;
  return false;
#endif
}

struct ScopedMergedChannelWarningCapture {
  inline static std::mutex s_mutex;
  inline static QStringList s_warnings;
  inline static QtMessageHandler s_prev = nullptr;

  ScopedMergedChannelWarningCapture() {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_warnings.clear();
    s_prev = qInstallMessageHandler(&ScopedMergedChannelWarningCapture::handleMessage);
  }

  ~ScopedMergedChannelWarningCapture() {
    std::lock_guard<std::mutex> lock(s_mutex);
    qInstallMessageHandler(s_prev);
    s_prev = nullptr;
  }

  static void handleMessage(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    QtMessageHandler prev = nullptr;
    {
      std::lock_guard<std::mutex> lock(s_mutex);
      if (msg.contains(QStringLiteral("readAllStandardError: Called with MergedChannels"))) {
        s_warnings.append(msg);
      }
      prev = s_prev;
    }
    if (prev) prev(type, ctx, msg);
  }

  [[nodiscard]] QStringList matchedWarnings() const {
    std::lock_guard<std::mutex> lock(s_mutex);
    return s_warnings;
  }

  void clear() {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_warnings.clear();
  }
};

}  // namespace

class TestProcessRunner : public QObject {
  Q_OBJECT

 private:
  QTemporaryDir m_cfgDir;

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(m_cfgDir.path());
  }

  void cleanupTestCase() {
    qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
  }

  // 1. Trust policy: WorkspaceTrustedRequired refuses untrusted workspaces without spawning
  void testWorkspaceTrustPolicyBlocksUntrusted() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString markerFile = wsDir.filePath(QStringLiteral("should_not_exist.txt"));

    TrustedProcessRunner runner([](const QString&) { return false; });

    ProcessRequest req;
    req.program = QStringLiteral("/bin/sh");
    req.args = {QStringLiteral("-c"), QStringLiteral("touch \"$1\""), QStringLiteral("sh"), markerFile};
    req.workspaceRoot = wsDir.path();
    req.trustPolicy = ProcessTrustPolicy::WorkspaceTrustedRequired;

    const ProcessResult syncRes = runner.runBoundedSync(req);
    QVERIFY(syncRes.trustBlocked);
    QVERIFY(!syncRes.started);
    QVERIFY(!QFile::exists(markerFile));

    bool asyncCalled = false;
    ProcessResult asyncRes;
    (void)runner.runAsync(req, [&](ProcessResult r) {
      asyncCalled = true;
      asyncRes = std::move(r);
    });
    QTRY_VERIFY_WITH_TIMEOUT(asyncCalled, 3000);
    QVERIFY(asyncRes.trustBlocked);
    QVERIFY(!asyncRes.started);
    QVERIFY(!QFile::exists(markerFile));
  }

  // 2. HardenedUntrustedGitReadOnly injects safe -c overrides and non-interactive env
  void testHardenedUntrustedGitInjectsSafeFlags() {
    QTemporaryDir scriptDir;
    QVERIFY(scriptDir.isValid());
    const QString fakeGit = scriptDir.filePath(QStringLiteral("fake_git.sh"));
    {
      QFile f(fakeGit);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("#!/bin/sh\n");
      f.write("echo \"PROMPT=$GIT_TERMINAL_PROMPT\"\n");
      f.write("echo \"PAGER=$GIT_PAGER\"\n");
      f.write("printf '%s\\n' \"$@\"\n");
    }
    QVERIFY(QFile::setPermissions(fakeGit,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

    TrustedProcessRunner runner([](const QString&) { return false; });
    ProcessRequest req;
    req.program = fakeGit;
    req.args = {QStringLiteral("status"), QStringLiteral("--porcelain")};
    req.trustPolicy = ProcessTrustPolicy::HardenedUntrustedGitReadOnly;
    req.localePolicy = ProcessLocalePolicy::MachineParseUtf8;

    const ProcessResult res = runner.runBoundedSync(req);
    QVERIFY2(res.succeeded(), qPrintable(res.errorString));
    const QString out = QString::fromUtf8(res.stdoutBytes);
    QVERIFY(out.contains(QStringLiteral("PROMPT=0")));
    QVERIFY(out.contains(QStringLiteral("PAGER=cat")));
    QVERIFY(out.contains(QStringLiteral("core.fsmonitor=false")));
    QVERIFY(out.contains(QStringLiteral("core.hooksPath=/dev/null")));
    QVERIFY(out.contains(QStringLiteral("core.sshCommand=false")));
    QVERIFY(out.contains(QStringLiteral("diff.external=")));
    QVERIFY(out.contains(QStringLiteral("gpg.program=false")));
    QVERIFY(out.contains(QStringLiteral("status")));
  }

  // 3. MachineParseUtf8 sets LC_MESSAGES=C and LC_NUMERIC=C while preserving UTF-8 paths
  void testMachineParseUtf8LocaleGuard() {
    QTemporaryDir utfDir;
    QVERIFY(utfDir.isValid());
    const QString utfFile = utfDir.filePath(QStringLiteral("caf\u00e9_\u03b1.txt"));
    {
      QFile f(utfFile);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("ok");
    }

    TrustedProcessRunner runner;
    ProcessRequest req;
    req.program = QStringLiteral("/bin/sh");
    req.args = {QStringLiteral("-c"),
                QStringLiteral("printf 'MSG=%s\\nNUM=%s\\nALL=%s\\nEXISTS=%d\\n' "
                               "\"$LC_MESSAGES\" \"$LC_NUMERIC\" \"$LC_ALL\" \"$(test -f \"$1\" && echo 1 || echo 0)\""),
                QStringLiteral("sh"), utfFile};
    req.trustPolicy = ProcessTrustPolicy::SystemToolReadOnly;
    req.localePolicy = ProcessLocalePolicy::MachineParseUtf8;

    const ProcessResult res = runner.runBoundedSync(req);
    QVERIFY2(res.succeeded(), qPrintable(res.errorString));
    const QString out = QString::fromUtf8(res.stdoutBytes);
    QVERIFY2(out.contains(QStringLiteral("MSG=C")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("NUM=C")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("ALL=\n")), qPrintable(out));
    QVERIFY2(out.contains(QStringLiteral("EXISTS=1")), qPrintable(out));
  }

  // 4. Output cap bounds stdout and flags truncated = true without OOM or pipe deadlock
  void testBoundedOutputCapSetsTruncated() {
    TrustedProcessRunner runner;
    ProcessRequest req;
    req.program = QStringLiteral("/bin/sh");
    // Emit ~128 KiB (> OS pipe buffer) while capping retained stdout at 4 KiB.
    req.args = {QStringLiteral("-c"), QStringLiteral("head -c 131072 /dev/zero | tr '\\0' 'A'")};
    req.trustPolicy = ProcessTrustPolicy::SystemToolReadOnly;
    req.maxStdoutBytes = 4096;
    req.timeoutMs = 5000;

    const ProcessResult syncRes = runner.runBoundedSync(req);
    QVERIFY2(syncRes.succeeded(), qPrintable(syncRes.errorString));
    QVERIFY(syncRes.truncated);
    QCOMPARE(syncRes.stdoutBytes.size(), 4096);

    bool done = false;
    ProcessResult asyncRes;
    (void)runner.runAsync(req, [&](ProcessResult r) {
      asyncRes = std::move(r);
      done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY2(asyncRes.succeeded(), qPrintable(asyncRes.errorString));
    QVERIFY(asyncRes.truncated);
    QCOMPARE(asyncRes.stdoutBytes.size(), 4096);
  }

  // 5. Timeout terminates sleepy child cleanly and sets timedOut = true
  void testTimeoutTerminatesProcess() {
    TrustedProcessRunner runner;
    ProcessRequest req;
    req.program = QStringLiteral("/bin/sleep");
    req.args = {QStringLiteral("30")};
    req.trustPolicy = ProcessTrustPolicy::SystemToolReadOnly;
    req.timeoutMs = 200;

    const ProcessResult syncRes = runner.runBoundedSync(req);
    QVERIFY(syncRes.started);
    QVERIFY(syncRes.timedOut);
    QVERIFY(!syncRes.succeeded());

    bool done = false;
    ProcessResult asyncRes;
    (void)runner.runAsync(req, [&](ProcessResult r) {
      asyncRes = std::move(r);
      done = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(done, 4000);
    QVERIFY(asyncRes.started);
    QVERIFY(asyncRes.timedOut);
    QVERIFY(!asyncRes.succeeded());
  }

  // 6. POSIX process-group teardown kills both parent and background sleep grandchild
  void testCancelKillsGrandchildInProcessGroup() {
#if !defined(__unix__) && !defined(__APPLE__)
    QSKIP("POSIX process-group test only applies on Unix/Linux.");
#else
    QTemporaryDir pidDir;
    QVERIFY(pidDir.isValid());
    const QString pidFile = pidDir.filePath(QStringLiteral("grandchild.pid"));

    TrustedProcessRunner runner;
    ProcessRequest req;
    req.program = QStringLiteral("/bin/sh");
    req.args = {QStringLiteral("-c"),
                QStringLiteral("sleep 60 & echo $! > \"$1\"; wait"),
                QStringLiteral("sh"), pidFile};
    req.trustPolicy = ProcessTrustPolicy::SystemToolReadOnly;
    req.timeoutMs = 15000;

    bool done = false;
    ProcessResult res;
    auto handle = runner.runAsync(req, [&](ProcessResult r) {
      res = std::move(r);
      done = true;
    });

    qint64 grandchildPid = 0;
    QTRY_VERIFY_WITH_TIMEOUT([&]() {
      QFile f(pidFile);
      if (!f.open(QIODevice::ReadOnly)) return false;
      bool ok = false;
      const qint64 p = QString::fromUtf8(f.readAll()).trimmed().toLongLong(&ok);
      if (ok && p > 0) {
        grandchildPid = p;
        return true;
      }
      return false;
    }(), 4000);

    QVERIFY2(isPidAlive(grandchildPid), "Expected background sleep grandchild to be alive before cancel");
    handle->cancel();
    QTRY_VERIFY_WITH_TIMEOUT(done, 4000);
    QVERIFY(res.canceled);
    QTRY_VERIFY_WITH_TIMEOUT(!isPidAlive(grandchildPid), 4000);
#endif
  }

  // 7. Destroying TrustedProcessRunner while a child runs tears down cleanly with zero dangling callback
  void testDestructorCancelsActiveProcessWithoutDanglingCallback() {
    std::atomic<bool> callbackFired{false};
    {
      TrustedProcessRunner runner;
      ProcessRequest req;
      req.program = QStringLiteral("/bin/sleep");
      req.args = {QStringLiteral("30")};
      req.trustPolicy = ProcessTrustPolicy::SystemToolReadOnly;
      req.timeoutMs = 15000;

      (void)runner.runAsync(req, [&callbackFired](ProcessResult) {
        callbackFired.store(true);
      });
      QTest::qWait(80);
    }
    QTest::qWait(100);
    QVERIFY2(!callbackFired.load(),
             "Callbacks must never fire after TrustedProcessRunner destruction");
  }

  // 8. MockProcessRunner records requests and supports deferred async completion & cancellation
  void testMockProcessRunnerDelayedAsyncAndCancel() {
    MockProcessRunner mock;
    mock.setDeferAsyncCompletion(true);
    mock.setDefaultWorkspaceTrusted(false);
    mock.setWorkspaceTrusted(QStringLiteral("/trusted/ws"), true);

    ProcessRequest untrustedReq;
    untrustedReq.program = QStringLiteral("clang-format");
    untrustedReq.workspaceRoot = QStringLiteral("/untrusted/ws");
    untrustedReq.trustPolicy = ProcessTrustPolicy::WorkspaceTrustedRequired;
    bool blockedFired = false;
    (void)mock.runAsync(untrustedReq, [&](ProcessResult r) {
      blockedFired = r.trustBlocked;
    });
    QVERIFY(blockedFired);

    ProcessRequest req1;
    req1.program = QStringLiteral("squeue");
    req1.args = {QStringLiteral("-j"), QStringLiteral("42")};
    bool done1 = false;
    ProcessResult res1;
    auto h1 = mock.runAsync(req1, [&](ProcessResult r) {
      res1 = std::move(r);
      done1 = true;
    });

    ProcessRequest req2;
    req2.program = QStringLiteral("objdump");
    bool done2 = false;
    ProcessResult res2;
    auto h2 = mock.runAsync(req2, [&](ProcessResult r) {
      res2 = std::move(r);
      done2 = true;
    });

    QCOMPARE(mock.pendingAsyncCount(), 2);
    h1->cancel();
    QVERIFY(done1);
    QVERIFY(res1.canceled);
    QCOMPARE(mock.pendingAsyncCount(), 1);

    ProcessResult ok;
    ok.started = true;
    ok.exitCode = 0;
    ok.exitStatus = QProcess::NormalExit;
    ok.stdoutBytes = QByteArrayLiteral("disasm_ok");
    QVERIFY(mock.completeNextAsync(ok));
    QVERIFY(done2);
    QVERIFY(res2.succeeded());
    QCOMPARE(res2.stdoutBytes, QByteArrayLiteral("disasm_ok"));
    QCOMPARE(mock.recordedRequests().size(), 3);
  }

  // 9. Mock seam: LocalSlurmBackend recovers m_pollInFlight on simulated squeue timeout
  void testLocalSlurmBackendRecoversPollInFlightOnTimeout() {
    QTemporaryDir stageDir;
    QVERIFY(stageDir.isValid());

    MockProcessRunner mock;
    mock.setDeferAsyncCompletion(true);

    gridlock::core::LocalSlurmBackend slurm;
    slurm.setProcessRunner(&mock);
    slurm.setStagingDirectory(stageDir.path());
    slurm.setPollInterval(std::chrono::milliseconds(25));

    QSignalSpy stateSpy(&slurm, &gridlock::core::LocalSlurmBackend::jobStateChanged);
    QSignalSpy statusSpy(&slurm, &gridlock::core::LocalSlurmBackend::statusMessage);

    slurm.submitDebugJob(QStringLiteral("#!/bin/sh\n#SBATCH --nodes=1\n"),
                         QStringLiteral("/bin/true"));
    QCOMPARE(mock.recordedRequests().size(), 1);
    QVERIFY(mock.recordedRequests().at(0).args.contains(QStringLiteral("--parsable")));
    QVERIFY(mock.recordedRequests().at(0).timeoutMs > 0);

    // Complete sbatch -> job 4242.
    ProcessResult sbatchOk;
    sbatchOk.started = true;
    sbatchOk.exitCode = 0;
    sbatchOk.exitStatus = QProcess::NormalExit;
    sbatchOk.stdoutBytes = QByteArrayLiteral("4242\n");
    QVERIFY(mock.completeNextAsync(sbatchOk));
    QCOMPARE(slurm.activeJobId(), 4242);

    // Wait for first squeue poll to be dispatched.
    QTRY_VERIFY_WITH_TIMEOUT(mock.recordedRequests().size() >= 2, 2000);
    QVERIFY(slurm.isPollInFlight());

    // Simulate squeue timeout; m_pollInFlight MUST recover to false so subsequent polls run!
    ProcessResult squeueTimeout;
    squeueTimeout.started = true;
    squeueTimeout.timedOut = true;
    squeueTimeout.errorString = QStringLiteral("squeue timed out");
    QVERIFY(mock.completeNextAsync(squeueTimeout));
    QVERIFY2(!slurm.isPollInFlight(),
             "LocalSlurmBackend must release m_pollInFlight when squeue times out");
    QCOMPARE(slurm.activeJobId(), 4242);

    // Next timer tick must dispatch a fresh squeue poll.
    QTRY_VERIFY_WITH_TIMEOUT(mock.recordedRequests().size() >= 3, 2000);
    QVERIFY(slurm.isPollInFlight());

    ProcessResult pendingRes;
    pendingRes.started = true;
    pendingRes.exitCode = 0;
    pendingRes.exitStatus = QProcess::NormalExit;
    pendingRes.stdoutBytes = QByteArrayLiteral("PENDING\n");
    QVERIFY(mock.completeNextAsync(pendingRes));
    QVERIFY(!slurm.isPollInFlight());
    QVERIFY(stateSpy.count() >= 2);
  }

  // 10. Mock seam: ElfBinaryInspector passes MachineParseUtf8 locale and -- to objdump
  void testElfBinaryInspectorObjdumpLocaleAndTimeoutSeam() {
    const QString binPath = QStandardPaths::findExecutable(QStringLiteral("true"));
    if (binPath.isEmpty()) QSKIP("/bin/true not found on PATH");

    gridlock::core::ElfBinaryInspector inspector;
    QVERIFY(inspector.loadFile(binPath));
    inspector.setUseCapstone(false);
    inspector.setUseLibdw(false);

    MockProcessRunner mock;
    ProcessResult disasmOk;
    disasmOk.started = true;
    disasmOk.exitCode = 0;
    disasmOk.exitStatus = QProcess::NormalExit;
    disasmOk.stdoutBytes = QByteArrayLiteral(
        "0000000000401000 <main>:\n"
        "  401000: nop\n"
        "  401001: ret\n");
    mock.enqueueResult(disasmOk);

    ProcessResult dwarfTimeout;
    dwarfTimeout.started = true;
    dwarfTimeout.timedOut = true;
    mock.enqueueResult(dwarfTimeout);

    inspector.setProcessRunner(&mock);
    const QString disasm = inspector.disassembleRange(inspector.entryPoint(), 64);
    QVERIFY(disasm.contains(QStringLiteral("nop")));
    QVERIFY(disasm.contains(QStringLiteral("ret")));

    (void)inspector.sourceLocationToAddress(QStringLiteral("main.c"), 10);

    QCOMPARE(mock.recordedRequests().size(), 2);
    for (const ProcessRequest& req : mock.recordedRequests()) {
      QCOMPARE(req.localePolicy, ProcessLocalePolicy::MachineParseUtf8);
      QCOMPARE(req.trustPolicy, ProcessTrustPolicy::SystemToolReadOnly);
      QVERIFY(req.timeoutMs > 0);
      const qsizetype ddIdx = req.args.indexOf(QStringLiteral("--"));
      QVERIFY2(ddIdx >= 0 && ddIdx + 1 < req.args.size(),
               "objdump invocation must place '--' before binary path operand");
      QCOMPARE(req.args.at(ddIdx + 1), binPath);
    }
  }

  // 11. Mock seam: CaliperQueryRunner enforces -- before file operand, LC_NUMERIC=C locale, and fallback
  void testCaliperQueryRunnerDoubleDashLocaleAndFallback() {
    MockProcessRunner mock;
    // Primary JSON attempt fails -> triggers tabular `-t -- <file>` fallback.
    ProcessResult primaryFail;
    primaryFail.started = true;
    primaryFail.exitCode = 1;
    primaryFail.exitStatus = QProcess::NormalExit;
    primaryFail.stdoutBytes = QByteArrayLiteral("unsupported format");
    mock.enqueueResult(primaryFail);

    ProcessResult fallbackOk;
    fallbackOk.started = true;
    fallbackOk.exitCode = 0;
    fallbackOk.exitStatus = QProcess::NormalExit;
    fallbackOk.stdoutBytes = QByteArrayLiteral(
        "Path          Time (s)\n"
        "main          1.250\n"
        "main/compute  0.900\n");
    mock.enqueueResult(fallbackOk);

    const QString trickyPath = QStringLiteral("-weird_leading_dash.cali");
    bool done = false;
    gridlock::core::CaliperQueryRunResult runRes;
    (void)gridlock::core::CaliperQueryRunner::runAsync(
        QStringLiteral("cali-query"), trickyPath,
        [&](gridlock::core::CaliperQueryRunResult r) {
          runRes = std::move(r);
          done = true;
        },
        &mock);

    QVERIFY(done);
    QVERIFY(runRes.succeeded);
    QVERIFY(runRes.usedFallbackTabular);
    QCOMPARE(mock.recordedRequests().size(), 2);

    const ProcessRequest& req0 = mock.recordedRequests().at(0);
    const ProcessRequest& req1 = mock.recordedRequests().at(1);
    QCOMPARE(req0.localePolicy, ProcessLocalePolicy::MachineParseUtf8);
    QCOMPARE(req1.localePolicy, ProcessLocalePolicy::MachineParseUtf8);
    QCOMPARE(req0.args, QStringList({QStringLiteral("-q"), QStringLiteral("FORMAT json(object)"),
                                     QStringLiteral("--"), trickyPath}));
    QCOMPARE(req1.args, QStringList({QStringLiteral("-t"), QStringLiteral("--"), trickyPath}));
  }

  // 12. MergedChannels in runBoundedSync and runAsync must emit 0 Qt readAllStandardError warnings
  //     while preserving interleaved stdout + stderr output in stdoutBytes.
  void testMergedChannelsSyncAndAsyncZeroWarningsAndInterleavedOutput() {
    const QString sh = QStandardPaths::findExecutable(QStringLiteral("sh"));
    if (sh.isEmpty()) QSKIP("sh not found on PATH");

    TrustedProcessRunner runner([](const QString&) { return true; });
    ProcessRequest req;
    req.program = sh;
    req.args = {QStringLiteral("-c"),
                QStringLiteral("printf 'out-1\\n'; printf 'err-1\\n' >&2; sleep 0.08; "
                               "printf 'out-2\\n'; printf 'err-2\\n' >&2")};
    req.trustPolicy = ProcessTrustPolicy::SystemToolReadOnly;
    req.mergeStderrIntoStdout = true;
    req.timeoutMs = 5000;

    ScopedMergedChannelWarningCapture capture;

    const ProcessResult syncRes = runner.runBoundedSync(req);
    const QStringList syncWarnings = capture.matchedWarnings();
    QVERIFY(syncRes.succeeded());
    const QString syncOut = QString::fromUtf8(syncRes.stdoutBytes);
    QVERIFY2(syncOut.contains(QStringLiteral("out-1")), qPrintable(syncOut));
    QVERIFY2(syncOut.contains(QStringLiteral("err-1")), qPrintable(syncOut));
    QVERIFY2(syncOut.contains(QStringLiteral("out-2")), qPrintable(syncOut));
    QVERIFY2(syncOut.contains(QStringLiteral("err-2")), qPrintable(syncOut));
    QVERIFY(syncRes.stderrBytes.isEmpty());
    QVERIFY2(syncWarnings.isEmpty(),
             qPrintable(QStringLiteral("runBoundedSync emitted %1 MergedChannels warning(s)")
                            .arg(syncWarnings.size())));

    capture.clear();
    bool asyncDone = false;
    ProcessResult asyncRes;
    auto handle = runner.runAsync(req, [&](ProcessResult r) {
      asyncRes = std::move(r);
      asyncDone = true;
    });
    QVERIFY(handle != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(asyncDone, 5000);
    const QStringList asyncWarnings = capture.matchedWarnings();
    QVERIFY(asyncRes.succeeded());
    const QString asyncOut = QString::fromUtf8(asyncRes.stdoutBytes);
    QVERIFY2(asyncOut.contains(QStringLiteral("out-1")), qPrintable(asyncOut));
    QVERIFY2(asyncOut.contains(QStringLiteral("err-1")), qPrintable(asyncOut));
    QVERIFY2(asyncOut.contains(QStringLiteral("out-2")), qPrintable(asyncOut));
    QVERIFY2(asyncOut.contains(QStringLiteral("err-2")), qPrintable(asyncOut));
    QVERIFY(asyncRes.stderrBytes.isEmpty());
    QVERIFY2(asyncWarnings.isEmpty(),
             qPrintable(QStringLiteral("runAsync emitted %1 MergedChannels warning(s)")
                            .arg(asyncWarnings.size())));
  }

  // 13. SeparateChannels (default) in runBoundedSync and runAsync must keep stdout and stderr distinct
  //     and emit 0 MergedChannels warnings.
  void testSeparateChannelsSyncAndAsyncPreserveDistinctStreams() {
    const QString sh = QStandardPaths::findExecutable(QStringLiteral("sh"));
    if (sh.isEmpty()) QSKIP("sh not found on PATH");

    TrustedProcessRunner runner([](const QString&) { return true; });
    ProcessRequest req;
    req.program = sh;
    req.args = {QStringLiteral("-c"),
                QStringLiteral("printf 'sep-out-1\\n'; printf 'sep-err-1\\n' >&2; sleep 0.05; "
                               "printf 'sep-out-2\\n'; printf 'sep-err-2\\n' >&2")};
    req.trustPolicy = ProcessTrustPolicy::SystemToolReadOnly;
    req.mergeStderrIntoStdout = false;
    req.timeoutMs = 5000;

    ScopedMergedChannelWarningCapture capture;

    const ProcessResult syncRes = runner.runBoundedSync(req);
    QVERIFY(syncRes.succeeded());
    const QString syncOut = QString::fromUtf8(syncRes.stdoutBytes);
    const QString syncErr = QString::fromUtf8(syncRes.stderrBytes);
    QVERIFY(syncOut.contains(QStringLiteral("sep-out-1")));
    QVERIFY(syncOut.contains(QStringLiteral("sep-out-2")));
    QVERIFY(!syncOut.contains(QStringLiteral("sep-err-1")));
    QVERIFY(syncErr.contains(QStringLiteral("sep-err-1")));
    QVERIFY(syncErr.contains(QStringLiteral("sep-err-2")));
    QVERIFY(!syncErr.contains(QStringLiteral("sep-out-1")));
    QVERIFY(capture.matchedWarnings().isEmpty());

    bool asyncDone = false;
    ProcessResult asyncRes;
    auto handle = runner.runAsync(req, [&](ProcessResult r) {
      asyncRes = std::move(r);
      asyncDone = true;
    });
    QVERIFY(handle != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(asyncDone, 5000);
    QVERIFY(asyncRes.succeeded());
    const QString asyncOut = QString::fromUtf8(asyncRes.stdoutBytes);
    const QString asyncErr = QString::fromUtf8(asyncRes.stderrBytes);
    QVERIFY(asyncOut.contains(QStringLiteral("sep-out-1")));
    QVERIFY(asyncOut.contains(QStringLiteral("sep-out-2")));
    QVERIFY(!asyncOut.contains(QStringLiteral("sep-err-1")));
    QVERIFY(asyncErr.contains(QStringLiteral("sep-err-1")));
    QVERIFY(asyncErr.contains(QStringLiteral("sep-err-2")));
    QVERIFY(!asyncErr.contains(QStringLiteral("sep-out-1")));
    QVERIFY(capture.matchedWarnings().isEmpty());
  }
};

QTEST_MAIN(TestProcessRunner)
#include "test_process_runner.moc"
