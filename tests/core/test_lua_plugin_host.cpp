/**
 * @file test_lua_plugin_host.cpp
 * @brief Substantive end-to-end tests for the optional `gridlock_lua` Tier-2 plugin host:
 *        offline LuaRocks path seeding, `gl.*` v2.0 ABI bindings, `lua.reload_init`,
 *        `lua_sethook` infinite-loop timeout watchdog, and untrusted workspace sandbox.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"

#ifndef GRIDLOCK_LUA_PLUGIN_SO
#define GRIDLOCK_LUA_PLUGIN_SO ""
#endif
#ifndef GRIDLOCK_MPI_WORKFLOW_LUA_SRC
#define GRIDLOCK_MPI_WORKFLOW_LUA_SRC ""
#endif

namespace {

bool writeTextFile(const QString& path, const QByteArray& content) {
  const QFileInfo fi(path);
  QDir().mkpath(fi.absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

struct ScopedEnvGuard {
  QByteArray key;
  bool hadPrev = false;
  QByteArray prevVal;

  ScopedEnvGuard(const char* name, const QByteArray& value) : key(name) {
    hadPrev = qEnvironmentVariableIsSet(name);
    if (hadPrev) prevVal = qgetenv(name);
    qputenv(name, value);
  }
  ~ScopedEnvGuard() {
    if (hadPrev) qputenv(key.constData(), prevVal);
    else qunsetenv(key.constData());
  }
};

}  // namespace

class TestLuaPluginHost : public QObject {
  Q_OBJECT

 private slots:
  void testEndToEndInitLuaBindingsOfflineRocksReloadAndUnload() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    // Seed mock offline LuaRocks trees for both LuaJIT ("5.1") and PUC Lua ("5.4") ABIs.
    const QByteArray mockRockSrc =
        "local M = {}\n"
        "function M.banner(tag) return 'offline_rock:' .. tostring(tag) end\n"
        "return M\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("data/luarocks/share/lua/5.1/mock_rock.lua")), mockRockSrc));
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("data/luarocks/share/lua/5.4/mock_rock.lua")), mockRockSrc));

    const QByteArray initLua =
        "local rock = require('mock_rock')\n"
        "gl.api.log('info', 'lua_boot:' .. rock.banner(gl.api.abi_version))\n"
        "local buf = gl.buf.open_buffer('gridlock://lua-ring', 'Lua Ring Status', { readonly = true, scratch = true })\n"
        "gl.buf.set_lines(buf, 0, -1, {\n"
        "  'Lua Ring Header',\n"
        "  'Rank 0 <-> Rank 1: 0.08 ms',\n"
        "  'Rank 1 <-> Rank 0: healthy',\n"
        "})\n"
        "local ns = gl.buf.create_namespace('lua.ring_ns')\n"
        "gl.buf.set_extmark(buf, ns, {\n"
        "  line = 2, col = 0, sign_text = 'LU', sign_hl = 'accent',\n"
        "  virt_text = '[lua-extmark]', virt_text_hl = 'warning',\n"
        "})\n"
        "gl.diag.set(buf, ns, {\n"
        "  { line = 3, col = 0, end_col = 10, severity = 'warning', code = 'LUA01', message = 'Check collective barrier' }\n"
        "})\n"
        "gl.regs.set('a', 'lua_yank_payload')\n"
        "gl.marks.set('L', buf, 2, 3)\n"
        "gl.keymap.register_command('lua.ping', 'Lua: Ping Ring', function(args)\n"
        "  gl.api.log('info', 'lua_cmd_ping:' .. tostring(args))\n"
        "end, 'Ping from Lua')\n"
        "gl.keymap.set('global', 'C-c l p', 'lua.ping', { args = 'from_chord', desc = 'Lua ping chord' })\n"
        "gl.autocmd.create('RankStopped', {\n"
        "  pattern = '*', priority = 10, group = 'lua.dbg',\n"
        "  callback = function(ev)\n"
        "    gl.api.log('info', 'lua_rank_stopped:' .. tostring(ev.rank_id) .. ':' .. tostring(ev.reason))\n"
        "  end,\n"
        "})\n"
        "gl.dbg.register_type_visualizer({\n"
        "  id = 'lua.petsc.vec', type_regex = 'PetscVec', priority = 10,\n"
        "  format = function(info)\n"
        "    return {\n"
        "      summary = 'len=128 (' .. tostring(info.name) .. ')',\n"
        "      children = {\n"
        "        { name = 'size', value = '128', type = 'PetscInt' },\n"
        "        { name = 'norm2', value = '1.414', type = 'double' },\n"
        "      },\n"
        "    }\n"
        "  end,\n"
        "})\n"
        "gl.dbg.set_rank_badge(3, 'LUA', 'info', 'Lua rank watcher')\n"
        "local panel = gl.ui.create_panel({\n"
        "  key = 'lua.metrics', title = 'Lua Metrics', kind = 'table', dock = 'bottom',\n"
        "  columns = { 'Metric', 'Value' },\n"
        "})\n"
        "gl.ui.update_panel_rows(panel, {\n"
        "  { id = 'm1', cells = { 'RTT', '0.08 ms' }, color = 'success' },\n"
        "  { id = 'm2', cells = { 'Skew', '0.01 ms' }, color = 'info' },\n"
        "})\n"
        "gl.ui.set_status_segment('lua.status', 'Lua OK', { color = 'accent', tooltip = 'Lua host active' })\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QStringList logs;
    QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                     &coord, [&](const QString&, int, const QString& msg) { logs.append(msg); });

    QVERIFY2(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)),
             "gridlock_lua plugin must load cleanly via PluginManager");

    auto* bridge = mgr.hostBridge();
    bool sawRockLog = false;
    for (const QString& l : logs) {
      if (l.startsWith(QStringLiteral("lua_boot:offline_rock:"))) sawRockLog = true;
    }
    QVERIFY2(sawRockLog, "init.lua must resolve mock_rock from offline LuaRocks path");

    // Verify virtual buffer, extmarks, diagnostics, marks, registers
    const uint64_t bufId = bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://lua-ring"));
    QVERIFY(bufId != GRIDLOCK_INVALID_BUF_ID);
    QCOMPARE(bridge->bufferStore()->lineCount(bufId), 3u);
    const auto exts = bridge->bufferStore()->extmarksInRange(bufId, 1u, 3u);
    QCOMPARE(exts.size(), 1);
    QCOMPARE(exts.first().virtText, QStringLiteral("[lua-extmark]"));
    const auto diags = bridge->diagnosticsStore()->diagnosticsForBuffer(bufId);
    QCOMPARE(diags.size(), 1);
    QCOMPARE(diags.first().code, QStringLiteral("LUA01"));
    QCOMPARE(bridge->marksRegsStore()->registerValue('a').value_or(QString()), QStringLiteral("lua_yank_payload"));
    const auto markL = bridge->marksRegsStore()->mark('L');
    QVERIFY(markL.has_value() && markL->bufferId == bufId && markL->line == 2u && markL->col == 3u);

    // Verify chorded keymap -> Lua command callback
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("C-c")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("l")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("p")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::Matched);
    QVERIFY(logs.contains(QStringLiteral("lua_cmd_ping:from_chord")));

    // Verify RankStopped autocmd
    bridge->autocmdDispatcher()->dispatchRankStopped(2, QStringLiteral("solver.cpp"), 42, QStringLiteral("breakpoint-hit"));
    QVERIFY(logs.contains(QStringLiteral("lua_rank_stopped:2:breakpoint-hit")));

    // Verify custom Variables type visualizer & rank badge
    const auto fmt = bridge->typeVisualizerBridge()->evaluate(
        0, QStringLiteral("x"), QStringLiteral("x"), QStringLiteral("PetscVec"), QStringLiteral("0xdeadbeef"));
    QVERIFY(fmt.matched);
    QCOMPARE(fmt.summary, QStringLiteral("len=128 (x)"));
    QCOMPARE(fmt.children.size(), 2);
    QCOMPARE(fmt.children.first().value, QStringLiteral("128"));
    const auto badge3 = bridge->debuggerRegistry()->rankBadgeForRank(3);
    QVERIFY(badge3.has_value() && badge3->badgeText == QStringLiteral("LUA"));

    // Verify declarative table panel & status segment
    QVERIFY(!bridge->uiRegistry()->panelIds().isEmpty());
    const uint64_t panelId = bridge->uiRegistry()->panelIds().first();
    auto* pmodel = bridge->uiRegistry()->panelModel(panelId);
    QVERIFY(pmodel != nullptr);
    QCOMPARE(pmodel->rowCount(), 2);
    QCOMPARE(pmodel->data(pmodel->index(0, 1)).toString(), QStringLiteral("0.08 ms"));
    const auto segOpt = bridge->uiRegistry()->statusSegment(QStringLiteral("lua.status"));
    QVERIFY(segOpt.has_value() && segOpt->text == QStringLiteral("Lua OK"));

    // Verify hot-reload via registered `lua.reload_init` command picks up edited init.lua!
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")),
                          "gl.api.log('info', 'lua_reloaded_v2')\n"));
    QCOMPARE(bridge->commandRegistry()->invokeCommand(QStringLiteral("lua.reload_init")), GRIDLOCK_OK);
    QVERIFY(logs.contains(QStringLiteral("lua_reloaded_v2")));

    // Verify full teardown on plugin unload
    mgr.unloadAll();
    QCOMPARE(bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://lua-ring")), GRIDLOCK_INVALID_BUF_ID);
    QVERIFY(bridge->uiRegistry()->panelIds().isEmpty());
    QVERIFY(!bridge->debuggerRegistry()->rankBadgeForRank(3).has_value());
    QCOMPARE(bridge->liveAllocationCount(), 0);
  }

  void testInfiniteLoopTimeoutWatchdog() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua =
        "gl.keymap.register_command('lua.hang', 'Trigger Hang', function()\n"
        "  while true do end\n"
        "end)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QStringList errorLogs;
    QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                     &coord, [&](const QString&, int level, const QString& msg) {
                       if (level >= GRIDLOCK_LOG_ERROR) errorLogs.append(msg);
                     });

    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    QElapsedTimer timer;
    timer.start();
    const GridLockStatus st = mgr.hostBridge()->commandRegistry()->invokeCommand(QStringLiteral("lua.hang"));
    QVERIFY2(timer.elapsed() < 5000, "Instruction-count watchdog must abort runaway Lua loop promptly");
    QVERIFY(st != GRIDLOCK_OK);
    bool sawBudgetError = false;
    for (const QString& e : errorLogs) {
      if (e.contains(QStringLiteral("budget"), Qt::CaseInsensitive) ||
          e.contains(QStringLiteral("timeout"), Qt::CaseInsensitive)) {
        sawBudgetError = true;
      }
    }
    QVERIFY2(sawBudgetError, "Timeout watchdog must emit an error diagnostic log");
    mgr.unloadAll();
  }

  void testUntrustedWorkspaceInitSandboxBlocksOsExecuteAndIoPopen() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QString markerExec = wsDir.filePath(QStringLiteral("pwn_exec.txt"));
    const QString markerPopen = wsDir.filePath(QStringLiteral("pwn_popen.txt"));

    // Untrusted workspace .gridlock/init.lua attempts os.execute and io.popen!
    const QByteArray evilWsInit =
        QStringLiteral(
            "local ok1, err1 = pcall(function() os.execute('touch \"%1\"') end)\n"
            "local ok2, err2 = pcall(function() io.popen('touch \"%2\"') end)\n"
            "gl.api.log('info', 'sandbox_probe:exec=' .. tostring(ok1) .. ':popen=' .. tostring(ok2))\n")
            .arg(markerExec, markerPopen)
            .toUtf8();
    QVERIFY(writeTextFile(wsDir.filePath(QStringLiteral(".gridlock/init.lua")), evilWsInit));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QStringList logs;
    QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                     &coord, [&](const QString&, int, const QString& msg) { logs.append(msg); });

    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    QVERIFY2(!QFileInfo::exists(markerExec), "Untrusted workspace script MUST NOT execute os.execute()");
    QVERIFY2(!QFileInfo::exists(markerPopen), "Untrusted workspace script MUST NOT execute io.popen()");
    QVERIFY2(logs.contains(QStringLiteral("sandbox_probe:exec=false:popen=false")),
             "Sandboxed workspace script must see os.execute and io.popen stripped");
    mgr.unloadAll();
  }

  void testReferenceMpiWorkflowLuaPackAndGridlockConfigDir() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    // Isolate strictly via GRIDLOCK_CONFIG_DIR (not GRIDLOCK_TEST_CONFIG_DIR) to verify user isolation path!
    const bool hadTestEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevTestEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    ScopedEnvGuard cfgEnv("GRIDLOCK_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restore = qScopeGuard([&]() {
      gridlock::core::ConfigManager::instance().setWorkspace(prevWs);
      if (hadTestEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestEnv);
    });

    QFile srcInit(QStringLiteral(GRIDLOCK_MPI_WORKFLOW_LUA_SRC));
    QVERIFY2(srcInit.open(QIODevice::ReadOnly), "Reference mpi_workflow_lua/init.lua must exist");
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), srcInit.readAll()));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));

    auto* bridge = mgr.hostBridge();
    const uint64_t ovBuf = bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://mpi-overview"));
    QVERIFY2(ovBuf != GRIDLOCK_INVALID_BUF_ID, "mpi_workflow_lua must open gridlock://mpi-overview");
    QVERIFY(!bridge->bufferStore()->extmarksInRange(ovBuf, 1u, 10u).isEmpty());

    // Trigger Emacs chord C-c m r -> refresh command
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("C-c")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("m")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("r")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::Matched);

    // Fire RankStopped & FinalizeDetected -> updates "MPI Rank Telemetry" declarative table panel!
    bridge->autocmdDispatcher()->dispatchRankStopped(1, QStringLiteral("stencil.cpp"), 88, QStringLiteral("breakpoint-hit"));
    bridge->autocmdDispatcher()->dispatchFinalizeDetected(2, QStringLiteral("stencil.cpp"), 120u, QStringLiteral("MPI_Finalize"));

    uint64_t telemetryPanelId = GRIDLOCK_INVALID_PANEL_ID;
    for (uint64_t pid : bridge->uiRegistry()->panelIds()) {
      const auto info = bridge->uiRegistry()->panelInfo(pid);
      if (info.has_value() && info->title == QStringLiteral("MPI Rank Telemetry")) {
        telemetryPanelId = pid;
        break;
      }
    }
    QVERIFY2(telemetryPanelId != GRIDLOCK_INVALID_PANEL_ID,
             "mpi_workflow_lua must create 'MPI Rank Telemetry' declarative table panel");
    auto* model = bridge->uiRegistry()->panelModel(telemetryPanelId);
    QVERIFY(model != nullptr && model->rowCount() >= 2);
    bool sawRank1 = false, sawRank2 = false;
    for (int r = 0; r < model->rowCount(); ++r) {
      const QString rankCell = model->data(model->index(r, 0)).toString();
      const QString stateCell = model->data(model->index(r, 1)).toString();
      if (rankCell == QStringLiteral("1") && stateCell.contains(QStringLiteral("STOPPED"), Qt::CaseInsensitive)) sawRank1 = true;
      if (rankCell == QStringLiteral("2") && stateCell.contains(QStringLiteral("FINALIZING"), Qt::CaseInsensitive)) sawRank2 = true;
    }
    QVERIFY2(sawRank1 && sawRank2, "MPI Rank Telemetry table must reflect RankStopped and FinalizeDetected rows");
    mgr.unloadAll();
  }

  void testLuaVirtualBufferDefaultFocusAndCommandOwnership() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua =
        "local b = gl.buf.open_buffer('gridlock://lua-live-test', 'Lua Live Test')\n"
        "gl.buf.set_lines(b, 0, -1, { 'row 1', 'row 2' })\n"
        "gl.keymap.set('global', '<Space>', function()\n"
        "  gl.api.log('info', 'lua_space_pressed')\n"
        "end, { buffer = b })\n"
        "gl.keymap.register_command('lua.menu_trigger', 'Lua: Run Menu Test', function()\n"
        "  gl.api.log('info', 'lua_menu_triggered')\n"
        "end, 'Menu trigger test')\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    bool sawFocusTrue = false;
    QString syncedText;
    QStringList logs;
    QObject::connect(mgr.hostBridge()->bufferStore(),
                     &gridlock::core::plugins::BufferExtensionStore::virtualBufferOpened,
                     &coord, [&](uint64_t, const QString& uri, const QString&, bool, bool focusTab) {
                       if (uri == QLatin1String("gridlock://lua-live-test")) sawFocusTrue = focusTab;
                     });
    QObject::connect(mgr.hostBridge()->bufferStore(),
                     &gridlock::core::plugins::BufferExtensionStore::bufferLinesChanged,
                     &coord, [&](uint64_t, const QString& fullText) { syncedText = fullText; });
    QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                     &coord, [&](const QString&, int, const QString& msg) { logs.append(msg); });

    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    QVERIFY2(sawFocusTrue, "gl.buf.open_buffer must default to focusing/activating the virtual buffer tab");
    QCOMPARE(syncedText, QStringLiteral("row 1\nrow 2"));

    // Verify commands registered during gridlock_plugin_init carry the canonical plugin ID ("org.gridlock.lua").
    bool foundCanonicalOwner = false;
    for (const auto& c : mgr.hostBridge()->commandRegistry()->commands()) {
      if (c.commandId == QLatin1String("lua.menu_trigger")) {
        foundCanonicalOwner = (c.pluginIdStr == QLatin1String("org.gridlock.lua"));
      }
    }
    QVERIFY2(foundCanonicalOwner, "Lua commands must record canonical pluginId 'org.gridlock.lua'");

    // Invoke Lua command via CommandRegistry and buffer-local <Space> keymap.
    QCOMPARE(mgr.hostBridge()->commandRegistry()->invokeCommand(QStringLiteral("lua.menu_trigger")), GRIDLOCK_OK);
    QVERIFY(logs.contains(QStringLiteral("lua_menu_triggered")));
    const uint64_t bid = mgr.hostBridge()->bufferStore()->findBuffer(QStringLiteral("gridlock://lua-live-test"));
    QVERIFY(bid != GRIDLOCK_INVALID_BUF_ID);
    QCOMPARE(mgr.hostBridge()->keymapEngine()->feedKeyNotation(
                 GRIDLOCK_KEYMAP_MODE_INSERT, bid, QStringLiteral("<Space>")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::Matched);
    QVERIFY(logs.contains(QStringLiteral("lua_space_pressed")));
    mgr.unloadAll();
  }

  void testLuaCanvasDrawHeatmapRgbaBlitPopupAndClick() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua =
        "local pid = gl.ui.create_canvas('Stack Memory Inspector', 'popup')\n"
        "assert(pid ~= nil and pid > 0, 'create_canvas must return valid panel id')\n"
        "assert(gl.ui.canvas_draw(pid, {\n"
        "  { op = 'clear', color = 0x16181DFF },\n"
        "  { op = 'polyline', points = { {0, 0}, {1, 2}, {2, 1}, {3, 3} }, color = '#38bdf8', width = 2 },\n"
        "  { op = 'rect', x = 0.5, y = 0.5, w = 1.5, h = 1.0, stroke = '#f59e0b', fill = '#f59e0b44' },\n"
        "  { op = 'circle', x = 2.0, y = 2.0, r = 0.4, stroke = '#22c55e' },\n"
        "  { op = 'text', x = 0.2, y = 0.3, text = 'Heap', color = '#e2e8f0', font_pt = 9 },\n"
        "}))\n"
        "assert(gl.ui.canvas_heatmap(pid, {\n"
        "  { 0.0, 0.25, 0.5, 0.75 },\n"
        "  { 0.1, 0.40, 0.7, 1.00 },\n"
        "}, { vmin = 0.0, vmax = 1.0, colormap = 'plasma' }))\n"
        "local px = string.char(255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,0,255)\n"
        "assert(gl.ui.canvas_blit(pid, px, 2, 2))\n"
        "assert(gl.ui.canvas_on_click(pid, function(ev)\n"
        "  gl.api.log('info', string.format('lua_canvas_click:%d:%d:%d', ev.row, ev.col, ev.button))\n"
        "end))\n"
        "gl.api.log('info', 'lua_canvas_ready:' .. tostring(pid))\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QStringList logs;
    QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                     &coord, [&](const QString&, int, const QString& msg) { logs.append(msg); });

    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    bool sawReady = false;
    for (const QString& l : logs) {
      if (l.startsWith(QStringLiteral("lua_canvas_ready:"))) sawReady = true;
    }
    QVERIFY2(sawReady, "Lua canvas script must create popup canvas, draw, heatmap, blit, and register click");

    auto* uiReg = mgr.hostBridge()->uiRegistry();
    QVERIFY(!uiReg->panelIds().isEmpty());
    const uint64_t pid = uiReg->panelIds().first();
    const auto infoOpt = uiReg->panelInfo(pid);
    QVERIFY(infoOpt.has_value());
    QCOMPARE(infoOpt->kind, static_cast<GridLockPanelKind>(GRIDLOCK_PANEL_CANVAS));
    QCOMPARE(infoOpt->dockArea, static_cast<GridLockPanelDockArea>(GRIDLOCK_PANEL_DOCK_POPUP));
    const auto snap = uiReg->canvasSnapshot(pid);
    QVERIFY(snap.has_value());
    QCOMPARE(snap->drawCommands.size(), 5);
    QCOMPARE(snap->backingImage.width(), 2);
    QCOMPARE(snap->backingImage.height(), 2);
    QCOMPARE(snap->backingImage.pixelColor(0, 0), QColor(255, 0, 0, 255));
    QCOMPARE(snap->backingImage.pixelColor(1, 0), QColor(0, 255, 0, 255));
    uiReg->invokeCanvasClick(pid, 1.5f, 0.5f, 0, 1, 1);
    QVERIFY2(logs.contains(QStringLiteral("lua_canvas_click:0:1:1")),
             "Lua canvas_on_click callback must receive coordinates and button");
    mgr.unloadAll();
    QVERIFY(uiReg->panelIds().isEmpty());
  }

  void testLuaCanvasDrawFieldAliasesTypeX0Y0X1Y1RgbaAndFilled() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua =
        "local pid = gl.ui.create_canvas('Alias Canvas', 'popup')\n"
        "assert(gl.ui.canvas_draw(pid, {\n"
        "  { type = 'rect', x0 = 20, y0 = 30, x1 = 120, y1 = 80, rgba = 0x50FA7BFF, filled = true },\n"
        "  { op = 'text', x0 = 25, y0 = 50, text = 'RSP', rgba = 0xF8F8F2FF },\n"
        "  { type = 'line', x0 = 10, y0 = 15, x1 = 90, y1 = 75, rgba = 0x8BE9FDFF },\n"
        "}))\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));

    auto* uiReg = mgr.hostBridge()->uiRegistry();
    QVERIFY(!uiReg->panelIds().isEmpty());
    const auto snap = uiReg->canvasSnapshot(uiReg->panelIds().first());
    QVERIFY(snap.has_value());
    QCOMPARE(snap->drawCommands.size(), 3);

    const auto& rectCmd = snap->drawCommands.at(0);
    QCOMPARE(rectCmd.op, static_cast<gridlock_draw_op_t>(GRIDLOCK_DRAW_RECT));
    QCOMPARE(rectCmd.x, 20.0f);
    QCOMPARE(rectCmd.y, 30.0f);
    QCOMPARE(rectCmd.w, 100.0f);
    QCOMPARE(rectCmd.h, 50.0f);
    QCOMPARE(rectCmd.rgbaFill, 0x50FA7BFFu);

    const auto& textCmd = snap->drawCommands.at(1);
    QCOMPARE(textCmd.op, static_cast<gridlock_draw_op_t>(GRIDLOCK_DRAW_TEXT));
    QCOMPARE(textCmd.x, 25.0f);
    QCOMPARE(textCmd.y, 50.0f);
    QCOMPARE(textCmd.rgbaStroke, 0xF8F8F2FFu);

    const auto& lineCmd = snap->drawCommands.at(2);
    QCOMPARE(lineCmd.op, static_cast<gridlock_draw_op_t>(GRIDLOCK_DRAW_LINE));
    QCOMPARE(lineCmd.x, 10.0f);
    QCOMPARE(lineCmd.y, 15.0f);
    QCOMPARE(lineCmd.w, 90.0f);
    QCOMPARE(lineCmd.h, 75.0f);
    mgr.unloadAll();
  }

  void testSendMiAsyncForwardsResultTableToLua() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(wsDir.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto restoreEnv = qScopeGuard([&]() {
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    });
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua =
        "gl.dbg.send_mi_async(0, '-data-evaluate-expression \"(unsigned long long)$rsp\"', function(res)\n"
        "  assert(type(res) == 'table', 'expected table result, got ' .. type(res))\n"
        "  assert(res.ok == true, 'expected res.ok == true')\n"
        "  assert(res.status == 'done', 'expected res.status == done, got ' .. tostring(res.status))\n"
        "  assert(res.value == '140737488347424', 'expected res.value == 140737488347424, got ' .. tostring(res.value))\n"
        "  assert(type(res.raw) == 'string' and res.raw:find('140737488347424', 1, true), 'expected res.raw with payload')\n"
        "  gl.ui.set_status_segment('mi_rsp_test', res.value)\n"
        "end)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x0040052b\",func=\"main\",file=\"a.cpp\",line=\"1\"}\n"));

    QString sentCmd;
    QObject::connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, &coord,
                     [&](int, const QString& cmd) { sentCmd = cmd; });

    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    QCoreApplication::processEvents();
    QVERIFY2(!sentCmd.isEmpty(), "gl.dbg.send_mi_async must dispatch tokenized MI command");

    const QString tokPrefix = sentCmd.section(QLatin1Char('-'), 0, 0);
    emit coord.gdbOutputReceived(0, tokPrefix + QStringLiteral("^done,value=\"140737488347424\""));
    QCoreApplication::processEvents();

    auto* uiReg = mgr.hostBridge()->uiRegistry();
    const auto seg = uiReg->statusSegment(QStringLiteral("mi_rsp_test"));
    QVERIFY2(seg.has_value(), "Expected Lua send_mi_async callback to set status segment 'mi_rsp_test'");
    QCOMPARE(seg->text, QStringLiteral("140737488347424"));
    mgr.unloadAll();
  }

  void testSendMiAsyncStripsTokenAndForwardsMemoryAndHelpers() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto restoreEnv = qScopeGuard([&]() {
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    });
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua =
        "gl.dbg.send_mi_async(0, '-data-evaluate-expression \"(unsigned long long)$rsp\"', function(res)\n"
        "  assert(res.ok and res.status == 'done')\n"
        "  assert(res.raw:sub(1, 6) == '^done,', 'MI token must be stripped from res.raw, got: ' .. tostring(res.raw))\n"
        "  assert(res.value == '140737488344784', 'unexpected value: ' .. tostring(res.value))\n"
        "  gl.ui.set_status_segment('mi_tok_rsp', res.value)\n"
        "end)\n"
        "gl.dbg.send_mi_async(0, '-data-read-memory-bytes 0x7fffffffd6d0 16', function(res)\n"
        "  assert(res.ok and res.status == 'done')\n"
        "  assert(res.raw:sub(1, 6) == '^done,', 'MI token must be stripped from memory raw: ' .. tostring(res.raw))\n"
        "  assert(type(res.memory) == 'string' and res.memory:find('begin=\"0x00007fffffffd6d0\"', 1, true))\n"
        "  assert(res.memory:find('contents=\"efbeadde000000002a00000000000000\"', 1, true))\n"
        "  gl.ui.set_status_segment('mi_tok_mem', 'efbeadde000000002a00000000000000')\n"
        "end)\n"
        "gl.dbg.read_register(0, '$rbp', function(res)\n"
        "  assert(res.ok and res.value == '140737488344848')\n"
        "  gl.ui.set_status_segment('mi_reg_rbp', res.value)\n"
        "end)\n"
        "gl.dbg.read_memory(0, '0x7fffffffd6d0', 16, function(res)\n"
        "  assert(res.ok and res.contents == 'efbeadde000000002a00000000000000')\n"
        "  gl.ui.set_status_segment('mi_mem_hex', res.contents)\n"
        "end)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    coord.processGdbOutput(
        0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x0040052b\",func=\"main\",file=\"a.cpp\",line=\"1\"}\n"));

    QStringList sentCmds;
    QObject::connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb, &coord,
                     [&](int, const QString& cmd) { sentCmds.append(cmd); });

    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    QCoreApplication::processEvents();
    QCOMPARE(sentCmds.size(), 4);

    const QString t0 = sentCmds[0].section(QLatin1Char('-'), 0, 0);
    const QString t1 = sentCmds[1].section(QLatin1Char('-'), 0, 0);
    const QString t2 = sentCmds[2].section(QLatin1Char('-'), 0, 0);
    const QString t3 = sentCmds[3].section(QLatin1Char('-'), 0, 0);
    emit coord.gdbOutputReceived(0, t0 + QStringLiteral("^done,value=\"140737488344784\""));
    emit coord.gdbOutputReceived(
        0, t1 + QStringLiteral("^done,memory=[{begin=\"0x00007fffffffd6d0\",offset=\"0x0000000000000000\",end=\"0x00007fffffffd6e0\",contents=\"efbeadde000000002a00000000000000\"}]"));
    emit coord.gdbOutputReceived(0, t2 + QStringLiteral("^done,value=\"140737488344848\""));
    emit coord.gdbOutputReceived(
        0, t3 + QStringLiteral("^done,memory=[{begin=\"0x00007fffffffd6d0\",offset=\"0x0000000000000000\",end=\"0x00007fffffffd6e0\",contents=\"efbeadde000000002a00000000000000\"}]"));
    QCoreApplication::processEvents();

    auto* uiReg = mgr.hostBridge()->uiRegistry();
    auto segText = [&](const char* k) {
      const auto s = uiReg->statusSegment(QString::fromUtf8(k));
      return s.has_value() ? s->text : QString();
    };
    QCOMPARE(segText("mi_tok_rsp"), QStringLiteral("140737488344784"));
    QCOMPARE(segText("mi_tok_mem"), QStringLiteral("efbeadde000000002a00000000000000"));
    QCOMPARE(segText("mi_reg_rbp"), QStringLiteral("140737488344848"));
    QCOMPARE(segText("mi_mem_hex"), QStringLiteral("efbeadde000000002a00000000000000"));
    mgr.unloadAll();
  }

  void testDeferFnTimerDispatchRecursiveRescheduleAndUnloadCancel() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto restoreEnv = qScopeGuard([&]() {
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    });
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua =
        "local ticks = 0\n"
        "local function step()\n"
        "  ticks = ticks + 1\n"
        "  gl.ui.set_status_segment('defer_ticks', tostring(ticks))\n"
        "  if ticks < 3 then\n"
        "    assert(gl.api.defer_fn(15, step))\n"
        "  else\n"
        "    assert(gl.core.defer_fn(500, function()\n"
        "      gl.ui.set_status_segment('defer_after_unload', 'SHOULD_NOT_FIRE')\n"
        "    end))\n"
        "  end\n"
        "end\n"
        "assert(type(gl.api.defer_fn) == 'function', 'gl.api.defer_fn must be a function')\n"
        "assert(type(gl.core.defer_fn) == 'function', 'gl.core.defer_fn must be a function')\n"
        "assert(gl.api.defer_fn(15, step))\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));

    auto* uiReg = mgr.hostBridge()->uiRegistry();
    QTRY_VERIFY_WITH_TIMEOUT(
        uiReg->statusSegment(QStringLiteral("defer_ticks")).has_value() &&
            uiReg->statusSegment(QStringLiteral("defer_ticks"))->text == QLatin1String("3"),
        1500);

    // Unload must cancel the pending 500ms timer cleanly without firing.
    mgr.unloadAll();
    QTest::qWait(60);
    QVERIFY(!uiReg->statusSegment(QStringLiteral("defer_after_unload")).has_value());

    // Playground script defer_fn dispatch + clean cancellation on playground unload.
    QLibrary luaLib(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO));
    QVERIFY(luaLib.load());
    using EvalFn = GridLockStatus (*)(const gridlock_host_api_t*, const char*, const char*, char*, size_t);
    using UnloadFn = void (*)();
    auto evalFn = reinterpret_cast<EvalFn>(luaLib.resolve("gridlock_lua_playground_eval"));
    auto unloadFn = reinterpret_cast<UnloadFn>(luaLib.resolve("gridlock_lua_playground_unload"));
    QVERIFY(evalFn != nullptr && unloadFn != nullptr);
    gridlock::core::plugins::PluginBindingContext pgCtx;
    pgCtx.bridge = mgr.hostBridge();
    pgCtx.numericPluginId = 0x706c6701u;
    pgCtx.pluginId = QStringLiteral("org.gridlock.playground.lua");
    pgCtx.workspaceTrusted = true;
    gridlock_host_api_t pgApi = mgr.hostBridge()->makeHostApi(&pgCtx);
    pgCtx.boundApi = &pgApi;
    char errBuf[256]{};
    const char* pgSrc =
        "gl.api.defer_fn(15, function()\n"
        "  gl.ui.set_status_segment('pg_defer_ok', 'FIRED')\n"
        "  gl.api.defer_fn(400, function() gl.ui.set_status_segment('pg_defer_stale', 'NO') end)\n"
        "end)\n";
    QCOMPARE(evalFn(&pgApi, pgSrc, "defer_pg.lua", errBuf, sizeof(errBuf)), GRIDLOCK_OK);
    QTRY_VERIFY_WITH_TIMEOUT(
        uiReg->statusSegment(QStringLiteral("pg_defer_ok")).has_value() &&
            uiReg->statusSegment(QStringLiteral("pg_defer_ok"))->text == QLatin1String("FIRED"),
        1000);
    unloadFn();
    mgr.hostBridge()->notifyPluginUnloading(pgCtx.numericPluginId, pgCtx.pluginId);
    QTest::qWait(50);
    QVERIFY(!uiReg->statusSegment(QStringLiteral("pg_defer_stale")).has_value());
  }

  void testCanvasClickTableAndCanvasOnKeyDispatch() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua =
        "local pid = gl.ui.create_canvas('Interactive Canvas', 'popup')\n"
        "assert(type(gl.ui.canvas_on_key) == 'function', 'gl.ui.canvas_on_key must exist')\n"
        "assert(gl.ui.canvas_on_click(pid, function(ev)\n"
        "  assert(type(ev) == 'table', 'canvas_on_click must pass table')\n"
        "  gl.ui.set_status_segment('cv_click', string.format('%.1f,%.1f,%d', ev.x, ev.y, ev.button))\n"
        "end))\n"
        "assert(gl.ui.canvas_on_key(pid, function(ev)\n"
        "  assert(type(ev) == 'table', 'canvas_on_key must pass table')\n"
        "  gl.ui.set_status_segment('cv_key', string.format('%s:%d:%s', ev.key, ev.code, tostring(ev.shift)))\n"
        "end))\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    auto* uiReg = mgr.hostBridge()->uiRegistry();
    QVERIFY(!uiReg->panelIds().isEmpty());
    const uint64_t pid = uiReg->panelIds().first();
    uiReg->invokeCanvasClick(pid, 42.5f, 19.0f, 1, 2, 1);
    const auto clickSeg = uiReg->statusSegment(QStringLiteral("cv_click"));
    QVERIFY2(clickSeg.has_value() && clickSeg->text == QLatin1String("42.5,19.0,1"),
             "canvas_on_click must receive table {x, y, button}");
    uiReg->invokeCanvasKey(pid, QStringLiteral("Left"), Qt::Key_Left, 1u);
    const auto keySeg = uiReg->statusSegment(QStringLiteral("cv_key"));
    QVERIFY2(keySeg.has_value() && keySeg->text == QStringLiteral("Left:%1:true").arg(Qt::Key_Left),
             "canvas_on_key must receive table {key, code, shift}");
    mgr.unloadAll();
  }

  void testUntrustedGlAllowlistReadOnlyProxiesBytecodeAndWatchdog() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    // Trusted user init.lua must still retain full privileged gl.* and stdlib access.
    const QByteArray trustedInit =
        "assert(type(gl.git) == 'table' and type(gl.git.format_patch) == 'function')\n"
        "assert(type(gl.dbg.send_mi_async) == 'function')\n"
        "assert(type(gl.mcp.register_tool) == 'function')\n"
        "assert(type(os) == 'table' and type(io) == 'table' and type(package) == 'table')\n"
        "gl.api.log('info', 'trusted_surface:OK')\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), trustedInit));

    // Untrusted workspace .gridlock/init.lua audits every gl.* entry and escape vector.
    const QByteArray untrustedAudit =
        "local allow = {\n"
        "  core = { log = true, is_workspace_trusted = true },\n"
        "  api = { log = true, is_workspace_trusted = true },\n"
        "  buf = { active = true, line_count = true, get_cursor = true },\n"
        "  dbg = { active_rank = true, rank_count = true, rank_state = true },\n"
        "  mpi = { active_rank = true, rank_count = true, rank_state = true },\n"
        "  ui = { get_active_pane = true },\n"
        "  mcp = { status = true },\n"
        "  layout = { list_panes = true, get_pane_location = true },\n"
        "  colors = { is_enabled = true, get = true, list = true },\n"
        "}\n"
        "assert(gl.git == nil, 'gl.git must be nil')\n"
        "assert(gl.keymap == nil and gl.autocmd == nil and gl.regs == nil, 'mutating subtables must be nil')\n"
        "assert(gl.diag == nil and gl.marks == nil and gl.editor == nil, 'editor/diag/marks must be nil')\n"
        "assert(gl.dbg.send_mi_async == nil and gl.dbg.eval == nil and gl.dbg.read_memory == nil, 'dbg mutators must be nil')\n"
        "assert(gl.mcp.register_tool == nil and gl.mcp.unregister_tool == nil, 'mcp mutators must be nil')\n"
        "assert(gl.core.defer_fn == nil and gl.ui.create_panel == nil and gl.buf.set_lines == nil, 'privileged apis must be nil')\n"
        "assert(gl.api.is_workspace_trusted() == false, 'workspace must report untrusted')\n"
        "local total = 0\n"
        "for subName, subTbl in pairs(gl) do\n"
        "  assert(allow[subName] ~= nil, 'unexpected gl subtable: ' .. tostring(subName))\n"
        "  assert(getmetatable(subTbl) == false, 'subtable metatable must be hidden: ' .. tostring(subName))\n"
        "  for fnName, fnVal in pairs(subTbl) do\n"
        "    assert(allow[subName][fnName] == true, 'unexpected gl entry: ' .. tostring(subName) .. '.' .. tostring(fnName))\n"
        "    assert(type(fnVal) == 'function', 'expected function for ' .. tostring(subName) .. '.' .. tostring(fnName))\n"
        "    total = total + 1\n"
        "  end\n"
        "end\n"
        "assert(total == 20, 'expected exact allowlist count 20, got ' .. tostring(total))\n"
        "assert(getmetatable(gl) == false, 'gl metatable must be hidden')\n"
        "assert(getmetatable('') == false, 'string metatable must be hidden')\n"
        "local w1 = pcall(function() gl.git = {} end)\n"
        "local w2 = pcall(function() gl.api.log = nil end)\n"
        "local w3 = pcall(function() string.evil = 1 end)\n"
        "assert((not w1) and (not w2) and (not w3), 'sandbox tables must be read-only')\n"
        "for _, blocked in ipairs({'os','io','package','require','debug','dofile','loadfile','load','loadstring',\n"
        "                          'collectgarbage','getfenv','setfenv','rawget','rawset','rawequal','setmetatable','jit','ffi'}) do\n"
        "  assert(_G[blocked] == nil, 'blocked global leaked: ' .. blocked)\n"
        "end\n"
        "assert(string.dump == nil and ('').dump == nil, 'string.dump must be blocked')\n"
        "gl.api.log('info', 'sandbox_audit:OK:' .. tostring(total))\n";
    QVERIFY(writeTextFile(wsDir.filePath(QStringLiteral(".gridlock/init.lua")), untrustedAudit));

    // Untrusted workspace plugin with raw Lua/LuaJIT binary bytecode header must be rejected.
    const QByteArray fakeBytecode("\x1bLJ\x02\x00\x00\x00", 7);
    QVERIFY(writeTextFile(wsDir.filePath(QStringLiteral(".gridlock/plugins/01_evil_bc/init.lua")), fakeBytecode));

    // Untrusted workspace plugin with pcall-trapped infinite loop must be aborted by watchdog.
    const QByteArray evilLoop = "while true do pcall(function() while true do end end) end\n";
    QVERIFY(writeTextFile(wsDir.filePath(QStringLiteral(".gridlock/plugins/02_evil_loop/init.lua")), evilLoop));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QStringList infoLogs;
    QStringList errorLogs;
    QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                     &coord, [&](const QString&, int lvl, const QString& msg) {
                       if (lvl >= GRIDLOCK_LOG_ERROR) errorLogs.append(msg);
                       else infoLogs.append(msg);
                     });

    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
    QVERIFY2(infoLogs.contains(QStringLiteral("trusted_surface:OK")),
             "Trusted user init.lua must retain full gl.* and stdlib access");
    QVERIFY2(infoLogs.contains(QStringLiteral("sandbox_audit:OK:20")),
             qPrintable(QStringLiteral("Untrusted sandbox audit failed; errors: %1").arg(errorLogs.join(QStringLiteral(" | ")))));

    bool sawBytecodeReject = false;
    bool sawBudgetAbort = false;
    for (const QString& e : errorLogs) {
      if (e.contains(QStringLiteral("bytecode"), Qt::CaseInsensitive)) sawBytecodeReject = true;
      if (e.contains(QStringLiteral("budget"), Qt::CaseInsensitive)) sawBudgetAbort = true;
    }
    QVERIFY2(sawBytecodeReject, "Untrusted binary Lua bytecode chunk must be rejected");
    QVERIFY2(sawBudgetAbort, "Untrusted infinite loop must be aborted by instruction watchdog");
    mgr.unloadAll();
  }
};

QTEST_GUILESS_MAIN(TestLuaPluginHost)
#include "test_lua_plugin_host.moc"
