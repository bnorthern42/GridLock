/**
 * @file test_symbolic_breakpoints.cpp
 * @brief Gate 1/2 tests for `BreakpointManager` symbolic function breakpoints,
 *        multi-rank GDB/MI `-break-insert -f '<symbol>'` replay, and Lua `gl.dbg.eval` / `gl.dbg.add_breakpoint`.
 */

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/BreakpointManager.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/plugins/PluginHostBridge.hpp"
#include "../../src/core/plugins/loader/PluginManager.hpp"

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

bool writeTextFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

}  // namespace

class TestSymbolicBreakpoints : public QObject {
  Q_OBJECT

 private slots:
  void testSymbolicBreakpointFormattingPersistenceAndMultiRankSync() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QString sym = QStringLiteral("mfem::GMRESSolver::Mult(mfem::Vector const&, mfem::Vector&) const");
    const QString symWithQuote = QStringLiteral("ns::Box<std::vector<double>>::op'()");

    // Verify MI formatting preserves spaces, const&, template brackets, and escapes embedded single quotes.
    QCOMPARE(gridlock::core::BreakpointManager::formatSymbolicBreakInsertMi(sym).trimmed(),
             QStringLiteral("-break-insert -f 'mfem::GMRESSolver::Mult(mfem::Vector const&, mfem::Vector&) const'"));
    QCOMPARE(gridlock::core::BreakpointManager::formatSymbolicBreakInsertMi(symWithQuote).trimmed(),
             QStringLiteral("-break-insert -f 'ns::Box<std::vector<double>>::op\\'()'"));

    gridlock::core::BreakpointManager mgr;
    QSignalSpy changedSpy(&mgr, &gridlock::core::BreakpointManager::breakpointsChanged);
    QVERIFY(mgr.addSymbolicBreakpoint(sym));
    QCOMPARE(changedSpy.count(), 1);
    QCOMPARE(mgr.symbolicBreakpoints().size(), 1);
    QVERIFY(mgr.symbolicBreakpoints().first().file.isEmpty());
    QCOMPARE(mgr.symbolicBreakpoints().first().line, 0);
    QCOMPARE(mgr.symbolicBreakpoints().first().symbol, sym);
    QVERIFY(mgr.symbolicBreakpoints().first().pending);

    // Persistence round-trip through ConfigManager (.gridlock/workspace.toml).
    mgr.saveToConfig(QStringLiteral("/tmp/app_solver"));
    gridlock::core::BreakpointManager reloaded;
    reloaded.loadFromConfig(QStringLiteral("/tmp/app_solver"));
    QCOMPARE(reloaded.symbolicBreakpoints().size(), 1);
    QCOMPARE(reloaded.symbolicBreakpoints().first().symbol, sym);
    QVERIFY(reloaded.symbolicBreakpoints().first().pending);

    // Multi-rank GDB/MI sync replays -break-insert -f '<symbol>' to all ranks.
    gridlock::GdbRankCoordinator coord;
    QStringList rankCmds;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb,
            [&](int rank, const QString& cmd) { rankCmds.append(QStringLiteral("R%1:%2").arg(rank).arg(cmd)); });
    coord.initializeMockSession(4);
    for (int r = 0; r < 4; ++r) {
      coord.processGdbOutput(
          r, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/app.cpp\",line=\"10\",args=[]}\n"));
    }
    rankCmds.clear();
    reloaded.syncToCoordinator(&coord);

    for (int r = 0; r < 4; ++r) {
      const QString expected = QStringLiteral("R%1:-break-insert -f '%2'").arg(r).arg(sym);
      QVERIFY2(rankCmds.contains(expected), qPrintable(QStringLiteral("Missing %1 in %2").arg(expected, rankCmds.join(" | "))));
    }
  }

  void testSymbolicBreakpointPerRankTrackingToggleAndRemoval() {
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(2);
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/a.cpp\",line=\"10\",args=[]}\n"));
    coord.processGdbOutput(
        1, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/a.cpp\",line=\"10\",args=[]}\n"));

    QStringList sent;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb,
            [&](int rank, const QString& cmd) { sent.append(QStringLiteral("R%1:%2").arg(rank).arg(cmd.trimmed())); });

    const QString sym = QStringLiteral("mfem::Solver::Solve");
    coord.setSymbolicBreakpoint(sym, QString(), -1, true);
    coord.processGdbOutput(
        0, QStringLiteral("=breakpoint-created,bkpt={number=\"7\",type=\"breakpoint\",pending=\"\\\"mfem::Solver::Solve\\\"\"}\n"));
    coord.processGdbOutput(
        1, QStringLiteral("=breakpoint-created,bkpt={number=\"11\",type=\"breakpoint\",func=\"mfem::Solver::Solve\",fullname=\"/tmp/s.cpp\",line=\"42\"}\n"));

    sent.clear();
    coord.setSymbolicBreakpointEnabled(sym, false);
    QVERIFY(sent.contains(QStringLiteral("R0:-break-disable 7")));
    QVERIFY(sent.contains(QStringLiteral("R1:-break-disable 11")));

    sent.clear();
    coord.removeSymbolicBreakpoint(sym);
    QVERIFY(sent.contains(QStringLiteral("R0:-break-delete 7")));
    QVERIFY(sent.contains(QStringLiteral("R1:-break-delete 11")));
  }

  void testFnPrefixNormalizationAndResolvedSymbolMiIdTracking() {
    // 1. UI `[fn] ` display prefix must be stripped cleanly in BreakpointManager and MI formatting.
    QCOMPARE(gridlock::core::BreakpointManager::formatSymbolicBreakInsertMi(QStringLiteral("[fn] main")).trimmed(),
             QStringLiteral("-break-insert -f 'main'"));

    gridlock::core::BreakpointManager mgr;
    QVERIFY(mgr.addSymbolicBreakpoint(QStringLiteral("[fn] main")));
    QCOMPARE(mgr.symbolicBreakpoints().size(), 1);
    QCOMPARE(mgr.symbolicBreakpoints().first().symbol, QStringLiteral("main"));
    QVERIFY(mgr.setSymbolicBreakpointEnabled(QStringLiteral("[fn] main"), false));
    QVERIFY(!mgr.symbolicBreakpoints().first().enabled);
    QVERIFY(mgr.removeSymbolicBreakpoint(QStringLiteral("[fn] main")));
    QVERIFY(mgr.symbolicBreakpoints().isEmpty());

    // 2. Config-launched GDB MI responses (where m_pendingBreakpoints is empty, func="main()",
    //    and file/line resolved immediately, or multi-location addr="<MULTIPLE>") must still record
    //    parent GDB breakpoint IDs under the symbol key without touching unrelated line breakpoints.
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/a.cpp\",line=\"10\",args=[]}\n"));
    coord.processGdbOutput(
        0, QStringLiteral("^done,bkpt={number=\"1\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",addr=\"0x0000000000401100\",func=\"main()\",file=\"a.cpp\",fullname=\"/tmp/a.cpp\",line=\"12\",original-location=\"/tmp/a.cpp:12\"}\n"));
    coord.processGdbOutput(
        0, QStringLiteral("^done,bkpt={number=\"2\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",addr=\"0x0000000000401126\",func=\"main()\",file=\"a.cpp\",fullname=\"/tmp/a.cpp\",line=\"10\",original-location=\"main\"}\n"));
    coord.processGdbOutput(
        0, QStringLiteral("^done,bkpt={number=\"4\",type=\"breakpoint\",disp=\"keep\",enabled=\"y\",addr=\"<MULTIPLE>\",original-location=\"ns::foo\",locations=[{number=\"4.1\",enabled=\"y\",addr=\"0x401200\",func=\"ns::foo(int)\",fullname=\"/tmp/a.cpp\",line=\"20\"},{number=\"4.2\",enabled=\"y\",addr=\"0x401240\",func=\"ns::foo(double)\",fullname=\"/tmp/a.cpp\",line=\"30\"}]}\n"));

    QStringList sent;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb,
            [&](int rank, const QString& cmd) { sent.append(QStringLiteral("R%1:%2").arg(rank).arg(cmd.trimmed())); });

    coord.setSymbolicBreakpointEnabled(QStringLiteral("[fn] main"), false);
    QCOMPARE(sent, QStringList{QStringLiteral("R0:-break-disable 2")});

    sent.clear();
    coord.setSymbolicBreakpointEnabled(QStringLiteral("ns::foo"), false);
    QCOMPARE(sent, QStringList{QStringLiteral("R0:-break-disable 4")});

    sent.clear();
    coord.setSymbolicBreakpointEnabled(QStringLiteral("main"), true);
    coord.setSymbolicBreakpointEnabled(QStringLiteral("ns::foo"), true);
    QVERIFY(sent.contains(QStringLiteral("R0:-break-enable 2")));
    QVERIFY(sent.contains(QStringLiteral("R0:-break-enable 4")));
    QVERIFY(!sent.contains(QStringLiteral("R0:-break-enable 1")));
  }

  void testWatchCreationMonotonicTokensPastIndex100AndClearPreservesWatchpoints() {
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/a.cpp\",line=\"10\",args=[]}\n"));

    int lastTok = -1;
    QStringList sent;
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb,
            [&](int, const QString& cmd) {
              const QString t = cmd.trimmed();
              sent.append(t);
              static const QRegularExpression re(QStringLiteral("^(\\d+)-var-create - \\* \"w104\"$"));
              if (const auto m = re.match(t); m.hasMatch()) lastTok = m.captured(1).toInt();
            });

    for (int i = 0; i <= 104; ++i) {
      coord.registerWatchVariable(QStringLiteral("w%1").arg(i));
    }
    QVERIFY2(lastTok >= 300000, qPrintable(QStringLiteral("Expected monotonic token >= 300000, got %1").arg(lastTok)));

    // Unregister earlier watches to shift m_watchVariables indices before w104's response arrives.
    for (int i = 0; i < 6; ++i) coord.unregisterWatchVariable(QStringLiteral("w%1").arg(i));
    coord.processGdbOutput(0, QStringLiteral("%1^done,name=\"var104\",numchild=\"0\",value=\"999\",type=\"int\"\n").arg(lastTok));
    QCOMPARE(coord.getRankState(0).variableWatches.value(QStringLiteral("w104")), QStringLiteral("999"));

    // clearBreakpoints() must delete tracked source breakpoints explicitly without wiping watchpoints.
    coord.processGdbOutput(
        0, QStringLiteral("=breakpoint-created,bkpt={number=\"3\",type=\"breakpoint\",fullname=\"/tmp/a.cpp\",line=\"20\"}\n"));
    coord.processGdbOutput(
        0, QStringLiteral("206^done,wpt={number=\"4\",exp=\"x\"}\n"));
    sent.clear();
    coord.clearBreakpoints();
    QVERIFY(sent.contains(QStringLiteral("-break-delete 3")));
    QVERIFY(!sent.contains(QStringLiteral("-break-delete")));
  }

#ifdef GRIDLOCK_LUA_PLUGIN_SO
  void testLuaDbgEvalAndAddBreakpointBindings() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua =
        "assert(type(gl.dbg.eval) == 'function', 'gl.dbg.eval must be a function')\n"
        "assert(type(gl.dbg.add_breakpoint) == 'function', 'gl.dbg.add_breakpoint must be a function')\n"
        "local ok_bad_eval = pcall(function() gl.dbg.eval('') end)\n"
        "assert(not ok_bad_eval, 'gl.dbg.eval must reject empty expr')\n"
        "local ok_bad_bp = pcall(function() gl.dbg.add_breakpoint('') end)\n"
        "assert(not ok_bad_bp, 'gl.dbg.add_breakpoint must reject empty target')\n"
        "local bp_id = gl.dbg.add_breakpoint('mfem::GMRESSolver::Mult', {\n"
        "  rank = 1,\n"
        "  on_hit = function(rank, frame)\n"
        "    gl.ui.set_status_segment('bp_hit_rank', tostring(rank) .. ':' .. tostring(frame.line))\n"
        "  end\n"
        "})\n"
        "assert(type(bp_id) == 'number' and bp_id > 0, 'add_breakpoint must return positive id')\n"
        "local r_running = gl.dbg.eval('m', 0)\n"
        "assert(type(r_running) == 'table' and type(r_running.error) == 'string', 'eval must return error when not stopped')\n"
        "local r_stopped = gl.dbg.eval('m', 1)\n"
        "assert(type(r_stopped) == 'table' and r_stopped.error == nil, 'eval on stopped rank must succeed')\n"
        "assert(r_stopped.value == '42' and r_stopped.number == 42, 'eval must parse numeric value')\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(2);
    // Stop rank 1 so gl.dbg.eval('m', 1) can execute synchronously over the local QEventLoop!
    coord.processGdbOutput(
        1, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"mfem::GMRESSolver::Mult\",fullname=\"/tmp/gmres.cpp\",line=\"88\",args=[]}\n"));
    connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb,
            [&coord](int rank, const QString& cmd) {
              static const QRegularExpression evalRe(QStringLiteral("^(\\d+)-data-evaluate-expression\\s+\"m\"$"));
              if (const auto m = evalRe.match(cmd.trimmed()); m.hasMatch()) {
                const QString reply = QStringLiteral("%1^done,value=\"42\"\n").arg(m.captured(1));
                QTimer::singleShot(0, &coord, [&coord, rank, reply]() {
                  coord.processGdbOutput(rank, reply);
                });
              }
            });

    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY2(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)),
             "gridlock_lua must load and pass gl.dbg.eval / gl.dbg.add_breakpoint checks");
    // Dispatch BreakpointHit on rank 0 (filtered out) then rank 1 (fires on_hit).
    mgr.hostBridge()->autocmdDispatcher()->dispatchRankStopped(0, QStringLiteral("/tmp/gmres.cpp"), 88u, QStringLiteral("breakpoint-hit"));
    QVERIFY(!mgr.hostBridge()->uiRegistry()->statusSegment(QStringLiteral("bp_hit_rank")).has_value());
    mgr.hostBridge()->autocmdDispatcher()->dispatchRankStopped(1, QStringLiteral("/tmp/gmres.cpp"), 88u, QStringLiteral("breakpoint-hit"));
    const auto hitSeg = mgr.hostBridge()->uiRegistry()->statusSegment(QStringLiteral("bp_hit_rank"));
    QVERIFY2(hitSeg.has_value() && hitSeg->text == QLatin1String("1:88"),
             "gl.dbg.add_breakpoint on_hit callback must fire for matching rank");
    mgr.unloadAll();
  }
#endif
};

QTEST_GUILESS_MAIN(TestSymbolicBreakpoints)
#include "test_symbolic_breakpoints.moc"
