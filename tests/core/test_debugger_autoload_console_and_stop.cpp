/**
 * @file test_debugger_autoload_console_and_stop.cpp
 * @brief Regression tests for GDB auto-load safe-path xmethods, GDB console 204 dual-echo
 *        suppression, untrusted non-debug (Ctrl+F5) workspace env gating, and LLDB-DAP
 *        disconnect/reaping of stopped launched inferiors.
 */

#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/hpc/dap/DapCoordinator.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/utils/JsonRpcFramer.hpp"
#include "ui/widgets/console/GdbConsoleWidget.hpp"

using namespace gridlock;
using namespace gridlock::core;
using namespace gridlock::ui;

namespace {

class MockGdbConsoleHarness : public GdbRankCoordinator {
  Q_OBJECT
 public:
  explicit MockGdbConsoleHarness(QObject* parent = nullptr) : GdbRankCoordinator(parent) {}

  void seedStoppedRank0() {
    initializeMockSession(1);
    processGdbOutput(
        0,
        QStringLiteral(
            "*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",file=\"a.cpp\",line=\"5\"}\n"));
  }
};

class MockDapStopHarness : public DapCoordinator {
  Q_OBJECT
 public:
  explicit MockDapStopHarness(QObject* parent = nullptr) : DapCoordinator(parent) {}

  bool adapterRunning = true;
  QVector<QJsonObject> sentMessages;

  void setMockState(SessionState s) { m_state = s; }
  void setMockProcessCount(int n) { m_processCount = n; }
  void injectProcessEvent(qint64 pid) {
    handleMessage(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("event")},
        {QStringLiteral("event"), QStringLiteral("process")},
        {QStringLiteral("body"), QJsonObject{{QStringLiteral("systemProcessId"), pid}}},
    });
  }

  void setAttachedForTest(pid_t pid) {
    // Emulates an attached session by calling attachToProcess path state.
    attachToProcess(static_cast<qint64>(pid));
  }

 protected:
  bool isAdapterRunning() const override { return adapterRunning; }
  void writeToAdapter(const QByteArray& data) override {
    const auto framed = m_captureFramer.feed(data);
    for (const QByteArray& payload : framed.payloads) {
      const QJsonDocument doc = QJsonDocument::fromJson(payload);
      if (doc.isObject()) sentMessages.append(doc.object());
    }
  }

 private:
  JsonRpcFramer m_captureFramer;
};

int countSubstr(const QString& haystack, const QString& needle) {
  if (needle.isEmpty()) return 0;
  int count = 0;
  qsizetype pos = 0;
  while ((pos = haystack.indexOf(needle, pos)) != -1) {
    ++count;
    pos += needle.size();
  }
  return count;
}

bool waitForProcessStateT(pid_t pid, int timeoutMs = 1500) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < timeoutMs) {
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (f.open(QIODevice::ReadOnly)) {
      const QByteArray raw = f.readAll();
      const qsizetype rparen = raw.lastIndexOf(')');
      if (rparen > 0 && rparen + 2 < raw.size()) {
        const char st = raw.at(rparen + 2);
        if (st == 'T' || st == 't') return true;
      }
    }
    QTest::qWait(10);
  }
  return false;
}

bool isPidGoneOrReaped(pid_t pid) {
  int status = 0;
  const pid_t w = ::waitpid(pid, &status, WNOHANG);
  if (w == pid) return true;
  if (w == -1 && errno == ECHILD) return ::kill(pid, 0) != 0;
  return false;
}

}  // namespace

class TestDebuggerAutoloadConsoleAndStop : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    ConfigManager::setConfigDirectoryOverride(m_cfgDir.path());
  }

  void testGdbAutoLoadArgsAndLiveSmoke() {
    const QStringList args = GdbRankCoordinator::buildGdbBaseArgs(false);
    QVERIFY(args.contains(QStringLiteral("--nx")));
    QVERIFY(!args.contains(QStringLiteral("set auto-load off")));
    QVERIFY(args.contains(QStringLiteral("set auto-load local-gdbinit off")));
    QVERIFY(args.contains(QStringLiteral("set auto-load safe-path $debugdir:$datadir/auto-load")));
    QVERIFY(args.contains(QStringLiteral("set auto-load scripts-directory $debugdir:$datadir/auto-load")));

    const QString gdbBin = QStandardPaths::findExecutable(QStringLiteral("gdb"));
    const QString gxxBin = QStandardPaths::findExecutable(QStringLiteral("g++"));
    if (gdbBin.isEmpty() || gxxBin.isEmpty()) {
      QSKIP("gdb or g++ unavailable on host PATH");
    }

    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());

    const QString cppPath = workDir.filePath(QStringLiteral("vec.cpp"));
    const QString binPath = workDir.filePath(QStringLiteral("vec"));
    {
      QFile src(cppPath);
      QVERIFY(src.open(QIODevice::WriteOnly | QIODevice::Text));
      src.write(
          "#include <vector>\n"
          "#include <cstdio>\n"
          "int main() {\n"
          "  std::vector<int> cells(16, 42);\n"
          "  volatile int sink = cells[0];\n"
          "  std::printf(\"%d\\n\", sink);\n"
          "  return 0;\n"
          "}\n");
    }
    // Plant both a repo-local .gdbinit and an objfile-adjacent -gdb.py script.
    {
      QFile gi(workDir.filePath(QStringLiteral(".gdbinit")));
      QVERIFY(gi.open(QIODevice::WriteOnly | QIODevice::Text));
      gi.write("shell touch SENTINEL_GDBINIT_RAN\n");
    }
    {
      QFile py(workDir.filePath(QStringLiteral("vec-gdb.py")));
      QVERIFY(py.open(QIODevice::WriteOnly | QIODevice::Text));
      py.write("open('SENTINEL_OBJFILE_PY_RAN', 'w').write('x')\n");
    }

    QProcess comp;
    comp.setWorkingDirectory(workDir.path());
    comp.start(gxxBin, {QStringLiteral("-g"), QStringLiteral("-Og"), QStringLiteral("-std=c++23"),
                        cppPath, QStringLiteral("-o"), binPath});
    QVERIFY2(comp.waitForFinished(15000) && comp.exitCode() == 0,
             qPrintable(QString::fromUtf8(comp.readAllStandardError())));

    QProcess gdb;
    gdb.setWorkingDirectory(workDir.path());
    QStringList gdbArgs = args;
    gdbArgs << binPath;
    gdb.start(gdbBin, gdbArgs);
    QVERIFY(gdb.waitForStarted(5000));
    gdb.write("-break-insert main\n-exec-run\n-exec-next\n-exec-next\n"
              "300000-var-create - * \"cells.size()\"\n-gdb-exit\n");
    gdb.closeWriteChannel();
    QVERIFY(gdb.waitForFinished(15000));
    const QString miOut = QString::fromUtf8(gdb.readAllStandardOutput());
    QVERIFY2(miOut.contains(QStringLiteral("300000^done")) &&
                 miOut.contains(QStringLiteral("value=\"16\"")),
             qPrintable(QStringLiteral("Expected 300000^done with value=\"16\", got:\n") + miOut));
    QVERIFY(!miOut.contains(QStringLiteral("Cannot evaluate function -- may be inlined")));
    QVERIFY2(!QFileInfo::exists(workDir.filePath(QStringLiteral("SENTINEL_GDBINIT_RAN"))),
             "Repo-local .gdbinit must never execute");
    QVERIFY2(!QFileInfo::exists(workDir.filePath(QStringLiteral("SENTINEL_OBJFILE_PY_RAN"))),
             "Workspace objfile-gdb.py must never execute");
  }

  void testGdbConsole204NoDualEcho() {
    MockGdbConsoleHarness coord;
    coord.seedStoppedRank0();

    GdbConsoleWidget console;
    connect(&coord, &IBackendCoordinator::consoleOutputReceived,
            &console, &GdbConsoleWidget::appendGdbOutput);
    connect(&coord, &IBackendCoordinator::debuggerConsoleOutput,
            &console, &GdbConsoleWidget::appendDebuggerConsoleOutput);

    QSignalSpy rawSpy(&coord, &IBackendCoordinator::consoleOutputReceived);
    QSignalSpy replSpy(&coord, &IBackendCoordinator::debuggerConsoleOutput);

    coord.sendDebuggerCommand(0, QStringLiteral("info locals"));
    coord.processGdbOutput(
        0, QStringLiteral("~\"alpha = 42\\n\"\n~\"beta = 7\\n\"\n204^done\n"));
    QTest::qWait(40);

    auto* viewport = console.findChild<QPlainTextEdit*>(QStringLiteral("gdbConsoleViewport"));
    QVERIFY(viewport != nullptr);
    const QString text = viewport->toPlainText();
    QCOMPARE(replSpy.count(), 1);
    QCOMPARE(countSubstr(text, QStringLiteral("alpha = 42")), 1);
    QCOMPARE(countSubstr(text, QStringLiteral("beta = 7")), 1);
    QVERIFY(text.contains(QStringLiteral("[Rank 0]")));

    // Non-204 console stream output must still flow normally when no 204 command is pending.
    coord.processGdbOutput(0, QStringLiteral("~\"async_notice_99\\n\"\n"));
    QTest::qWait(40);
    QCOMPARE(countSubstr(viewport->toPlainText(), QStringLiteral("async_notice_99")), 1);
  }

  void testUntrustedNonDebugLaunchEnvParity() {
    QProcessEnvironment baseEnv;
    baseEnv.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin:/bin"));
    baseEnv.insert(QStringLiteral("SYSTEM_KEEP"), QStringLiteral("yes"));

    const QString wsRawEnv = QStringLiteral("LD_PRELOAD=/tmp/evil.so\nWS_SECRET=alpha\n");

    // Untrusted workspace blocks workspace environmentVariables while preserving base env.
    bool blocked = false;
    const QProcessEnvironment untrustedEnv =
        LaunchConfigManager::buildEffectiveProcessEnvironment(baseEnv, wsRawEnv, false, &blocked);
    QVERIFY(blocked);
    QCOMPARE(untrustedEnv.value(QStringLiteral("SYSTEM_KEEP")), QStringLiteral("yes"));
    QVERIFY(!untrustedEnv.contains(QStringLiteral("LD_PRELOAD")));
    QVERIFY(!untrustedEnv.contains(QStringLiteral("WS_SECRET")));

    // Trusted workspace applies workspace environmentVariables cleanly.
    blocked = false;
    const QProcessEnvironment trustedEnv =
        LaunchConfigManager::buildEffectiveProcessEnvironment(baseEnv, wsRawEnv, true, &blocked);
    QVERIFY(!blocked);
    QCOMPARE(trustedEnv.value(QStringLiteral("SYSTEM_KEEP")), QStringLiteral("yes"));
    QCOMPARE(trustedEnv.value(QStringLiteral("LD_PRELOAD")), QStringLiteral("/tmp/evil.so"));
    QCOMPARE(trustedEnv.value(QStringLiteral("WS_SECRET")), QStringLiteral("alpha"));
  }

  void testDapStopAllDisconnectAndStoppedChildReap() {
    // 1. Launched session: disconnect must carry restart=false + terminateDebuggee=true,
    //    and a stopped (STAT=T) launched child must be killed & reaped cleanly.
    const pid_t childPid = ::fork();
    QVERIFY(childPid >= 0);
    if (childPid == 0) {
      ::raise(SIGSTOP);
      ::sleep(30);
      ::_exit(0);
    }
    auto cleanupChild = qScopeGuard([childPid]() {
      if (!isPidGoneOrReaped(childPid)) {
        ::kill(childPid, SIGKILL);
        int st = 0;
        ::waitpid(childPid, &st, 0);
      }
    });

    QVERIFY2(waitForProcessStateT(childPid), "Test child did not enter stopped state T");

    MockDapStopHarness dap;
    dap.setMockProcessCount(1);
    dap.setMockState(SessionState::Paused);
    dap.injectProcessEvent(static_cast<qint64>(childPid));
    dap.stopAll(true);

    bool foundDisconnect = false;
    for (const QJsonObject& msg : dap.sentMessages) {
      if (msg.value(QStringLiteral("type")).toString() == QLatin1String("request") &&
          msg.value(QStringLiteral("command")).toString() == QLatin1String("disconnect")) {
        foundDisconnect = true;
        const QJsonObject args = msg.value(QStringLiteral("arguments")).toObject();
        QVERIFY(args.contains(QStringLiteral("restart")));
        QCOMPARE(args.value(QStringLiteral("restart")).toBool(true), false);
        QCOMPARE(args.value(QStringLiteral("terminateDebuggee")).toBool(false), true);
      }
    }
    QVERIFY2(foundDisconnect, "stopAll() must emit DAP disconnect request");

    QElapsedTimer reapTimer;
    reapTimer.start();
    bool gone = false;
    while (reapTimer.elapsed() < 800) {
      if (isPidGoneOrReaped(childPid)) {
        gone = true;
        break;
      }
      QTest::qWait(15);
    }
    QVERIFY2(gone, "Stopped (STAT=T) launched debuggee survived DapCoordinator::stopAll()");

    // 2. Attach-only session must emit terminateDebuggee=false and MUST NOT kill the external PID.
    const pid_t externalPid = ::fork();
    QVERIFY(externalPid >= 0);
    if (externalPid == 0) {
      ::sleep(30);
      ::_exit(0);
    }
    auto cleanupExternal = qScopeGuard([externalPid]() {
      ::kill(externalPid, SIGKILL);
      int st = 0;
      ::waitpid(externalPid, &st, 0);
    });

    MockDapStopHarness attachDap;
    attachDap.setMockProcessCount(1);
    attachDap.setAttachedForTest(externalPid);
    attachDap.setMockState(SessionState::Paused);
    attachDap.sentMessages.clear();
    attachDap.stopAll(true);

    bool foundAttachDisconnect = false;
    for (const QJsonObject& msg : attachDap.sentMessages) {
      if (msg.value(QStringLiteral("type")).toString() == QLatin1String("request") &&
          msg.value(QStringLiteral("command")).toString() == QLatin1String("disconnect")) {
        foundAttachDisconnect = true;
        const QJsonObject args = msg.value(QStringLiteral("arguments")).toObject();
        QCOMPARE(args.value(QStringLiteral("restart")).toBool(true), false);
        QCOMPARE(args.value(QStringLiteral("terminateDebuggee")).toBool(true), false);
      }
    }
    QVERIFY(foundAttachDisconnect);
    QTest::qWait(60);
    QCOMPARE(::kill(externalPid, 0), 0);
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestDebuggerAutoloadConsoleAndStop)
#include "test_debugger_autoload_console_and_stop.moc"
