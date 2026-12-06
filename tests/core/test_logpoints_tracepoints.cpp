/**
 * @file test_logpoints_tracepoints.cpp
 * @brief Unit tests for zero-recompile tracepoints, non-stopping MPI logpoints,
 *        `[log]` serialization, timestamped telemetry, and immediate `-exec-continue`.
 */

#include <QDir>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/BreakpointManager.hpp"
#include "../../src/core/managers/ConfigManager.hpp"

using gridlock::core::BreakpointConfig;
using gridlock::core::BreakpointManager;
using gridlock::core::ConfigManager;

namespace {
class ScopedEnvGuard {
 public:
  ScopedEnvGuard(const char* name, const QByteArray& value)
      : m_name(name), m_hadPrev(qEnvironmentVariableIsSet(name)), m_prev(qgetenv(name)) {
    qputenv(name, value);
  }
  ~ScopedEnvGuard() {
    if (m_hadPrev) qputenv(m_name, m_prev);
    else qunsetenv(m_name);
  }
 private:
  const char* m_name;
  bool m_hadPrev;
  QByteArray m_prev;
};
}  // namespace

class TestLogpointsTracepoints : public QObject {
  Q_OBJECT

 private slots:
  void testLogpointSerializationAndDistinctDisplayLabel() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = ConfigManager::instance().workspacePath();
    ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { ConfigManager::instance().setWorkspace(prevWs); });

    auto& mgr = BreakpointManager::instance();
    mgr.clearSymbolicBreakpoints();
    mgr.clearLogpoints();

    QVERIFY(mgr.addSymbolicBreakpoint(QStringLiteral("mfem::GMRESSolver::Mult")));
    QVERIFY(mgr.addLogpoint(QStringLiteral("/tmp/solver.cpp"), 42,
                            QStringLiteral("iter={iter}, norm={norm}"), -1, QString(), true));

    QCOMPARE(mgr.logpoints().size(), 1);
    const auto& lp = mgr.logpoints().first();
    QVERIFY(lp.isLogpoint);
    QVERIFY(lp.autoContinue);
    QCOMPARE(lp.logTemplate, QStringLiteral("iter={iter}, norm={norm}"));
    QVERIFY(BreakpointManager::formatDisplayLabel(lp).startsWith(QStringLiteral("[log]")));

    mgr.saveToConfig(QStringLiteral("/tmp/app"));
    mgr.clearSymbolicBreakpoints();
    mgr.clearLogpoints();
    QVERIFY(mgr.logpoints().isEmpty());

    mgr.loadFromConfig(QStringLiteral("/tmp/app"));
    QCOMPARE(mgr.symbolicBreakpoints().size(), 1);
    QCOMPARE(mgr.logpoints().size(), 1);
    QVERIFY(mgr.logpoints().first().isLogpoint);
    QVERIFY(mgr.logpoints().first().autoContinue);
    QCOMPARE(mgr.logpoints().first().logTemplate, QStringLiteral("iter={iter}, norm={norm}"));
  }

  void testAutoContinueLogpointRecordsTelemetryAndResumesImmediately() {
    auto& mgr = BreakpointManager::instance();
    mgr.clearTraceTelemetry();

    gridlock::GdbRankCoordinator coord;
    QStringList sentCmds;
    QStringList logOutputs;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb,
            [&](int rank, const QString& cmd) {
              sentCmds.append(QStringLiteral("R%1:%2").arg(rank).arg(cmd.trimmed()));
            });
    connect(&coord, &gridlock::GdbRankCoordinator::programOutputReceived,
            [&](int rank, const QString& text, bool) {
              logOutputs.append(QStringLiteral("R%1:%2").arg(rank).arg(text.trimmed()));
            });

    coord.initializeMockSession(2);
    // Acknowledge initial stop so setBreakpoint installs immediately (as in a live GDB session).
    coord.processGdbOutput(
        1, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/solver.cpp\",line=\"1\",args=[]}\n"));
    coord.setBreakpoint(QStringLiteral("/tmp/solver.cpp"), 42);
    coord.configureBreakpointOptions(QStringLiteral("/tmp/solver.cpp"), 42, 0,
                                     QStringLiteral("iter={iter}, norm={norm}"));
    sentCmds.clear();
    logOutputs.clear();

    // Simulate breakpoint hit on rank 1 with inline frame args {iter, norm}.
    coord.processGdbOutput(
        1,
        QStringLiteral("*stopped,reason=\"breakpoint-hit\",bkptno=\"1\","
                       "frame={addr=\"0x401200\",func=\"solve\",fullname=\"/tmp/solver.cpp\",line=\"42\","
                       "args=[{name=\"iter\",value=\"14\"},{name=\"norm\",value=\"3.2e-9\"}]}\n"));

    // Must immediately issue -exec-continue on rank 1 without pausing!
    QVERIFY2(sentCmds.contains(QStringLiteral("R1:-exec-continue")), qPrintable(sentCmds.join(" | ")));
    QVERIFY2(!logOutputs.isEmpty() && logOutputs.last().contains(QStringLiteral("iter=14, norm=3.2e-9")),
             qPrintable(logOutputs.join(" | ")));

    // Must append a timestamped rank telemetry record to BreakpointManager.
    const auto& telemetry = mgr.traceTelemetry();
    QCOMPARE(telemetry.size(), 1);
    QCOMPARE(telemetry.first().rank, 1);
    QVERIFY(telemetry.first().timestampMs > 0);
    QVERIFY(telemetry.first().message.contains(QStringLiteral("iter=14, norm=3.2e-9")));
  }
};

QTEST_GUILESS_MAIN(TestLogpointsTracepoints)
#include "test_logpoints_tracepoints.moc"
