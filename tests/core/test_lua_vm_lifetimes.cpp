/**
 * @file test_lua_vm_lifetimes.cpp
 * @brief Headless regression tests for Lua VM reload callback lifetimes,
 *        runtime-owned breakpoint-hit autocmd tracking, buffer-local keymap
 *        cleanup/unwinding, and nested `runProtectedCall()` watchdog depth.
 */

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "gridlock/plugin_api.h"

#ifndef GRIDLOCK_LUA_PLUGIN_SO
#define GRIDLOCK_LUA_PLUGIN_SO ""
#endif

namespace {

bool writeTextFile(const QString& path, const QByteArray& content) {
  const QFileInfo fi(path);
  QDir().mkpath(fi.absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

GridLockStatus copyStrOut(const std::string& src, char* out, size_t cap, size_t* outLen) {
  if (outLen) *outLen = src.size();
  if (!out || cap <= src.size()) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
  std::memcpy(out, src.data(), src.size());
  out[src.size()] = '\0';
  return GRIDLOCK_OK;
}

struct SpyHost {
  std::string configDir;
  std::string dataDir;
  std::string workspaceDir;
  bool workspaceTrusted = true;

  struct DeferredEntry {
    gridlock_deferred_fn_t fn = nullptr;
    void* userData = nullptr;
  };
  struct MiEntry {
    int32_t rank = 0;
    std::string cmd;
    gridlock_mi_reply_fn_t cb = nullptr;
    void* userData = nullptr;
  };
  struct PromptEntry {
    gridlock_prompt_reply_fn_t cb = nullptr;
    void* userData = nullptr;
  };
  struct AutocmdEntry {
    uint64_t id = 0u;
    int32_t kind = 0;
    gridlock_autocmd_fn_t cb = nullptr;
    void* ctx = nullptr;
  };
  struct CommandEntry {
    gridlock_command_fn_t cb = nullptr;
    void* ctx = nullptr;
  };
  struct DeletedKeymap {
    int32_t mode = 0;
    std::string lhs;
    uint64_t bufferId = 0u;
  };

  std::vector<std::string> logs;
  std::function<void(const std::string&)> onLogHook;

  std::vector<DeferredEntry> deferredCalls;
  std::vector<MiEntry> miCalls;
  std::vector<PromptEntry> promptCalls;

  uint64_t nextHookId = 1u;
  bool failNextAutocmdSubscribe = false;
  std::unordered_map<uint64_t, AutocmdEntry> activeAutocmds;
  std::vector<AutocmdEntry> allSubscribedAutocmds;
  std::vector<uint64_t> unsubscribedHookIds;

  std::unordered_map<std::string, CommandEntry> commands;
  std::vector<std::string> unregisteredCommands;
  std::string failKeymapLhs;
  std::vector<DeletedKeymap> deletedKeymaps;

  gridlock_core_api_t coreApi{};
  gridlock_buf_api_t bufApi{};
  gridlock_keymap_api_t keymapApi{};
  gridlock_autocmd_api_t autocmdApi{};
  gridlock_dbg_api_t dbgApi{};
  gridlock_ui_api_t uiApi{};
  gridlock_host_api_t hostApi{};

  SpyHost() {
    coreApi.struct_size = static_cast<uint32_t>(sizeof(coreApi));
    coreApi.log_message = &cbLog;
    coreApi.get_config_dir = &cbGetConfigDir;
    coreApi.get_data_dir = &cbGetDataDir;
    coreApi.get_workspace_root = &cbGetWorkspaceRoot;
    coreApi.is_workspace_trusted = &cbIsTrusted;
    coreApi.defer_fn = &cbDefer;

    bufApi.struct_size = static_cast<uint32_t>(sizeof(bufApi));

    keymapApi.struct_size = static_cast<uint32_t>(sizeof(keymapApi));
    keymapApi.register_command = &cbRegisterCommand;
    keymapApi.unregister_command = &cbUnregisterCommand;
    keymapApi.set_keymap = &cbSetKeymap;
    keymapApi.del_keymap = &cbDelKeymap;

    autocmdApi.struct_size = static_cast<uint32_t>(sizeof(autocmdApi));
    autocmdApi.subscribe = &cbSubscribeAutocmd;
    autocmdApi.unsubscribe = &cbUnsubscribeAutocmd;

    dbgApi.struct_size = static_cast<uint32_t>(sizeof(dbgApi));
    dbgApi.set_breakpoint = &cbSetBreakpoint;
    dbgApi.send_mi_async = &cbSendMiAsync;

    uiApi.struct_size = static_cast<uint32_t>(sizeof(uiApi));
    uiApi.prompt_input = &cbPromptInput;

    hostApi.api_version = GRIDLOCK_PLUGIN_API_VERSION;
    hostApi.struct_size = static_cast<uint32_t>(sizeof(hostApi));
    hostApi.host_ctx = this;
    hostApi.core = &coreApi;
    hostApi.buf = &bufApi;
    hostApi.keymap = &keymapApi;
    hostApi.autocmd = &autocmdApi;
    hostApi.dbg = &dbgApi;
    hostApi.ui = &uiApi;
  }

  GridLockStatus invokeCommand(const std::string& cmdId, const char* args = "") {
    const auto it = commands.find(cmdId);
    if (it == commands.end() || !it->second.cb) return GRIDLOCK_ERR_NOT_FOUND;
    return it->second.cb(it->second.ctx, cmdId.c_str(), args);
  }

  bool hasLog(const std::string& needle) const {
    for (const auto& l : logs) {
      if (l.find(needle) != std::string::npos) return true;
    }
    return false;
  }

  static GridLockStatus GRIDLOCK_CALL cbLog(void* ctx, GridLockLogLevel, const char* msg) {
    auto* self = static_cast<SpyHost*>(ctx);
    const std::string text = msg ? std::string(msg) : std::string();
    self->logs.push_back(text);
    if (self->onLogHook) self->onLogHook(text);
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbGetConfigDir(void* ctx, char* out, size_t cap, size_t* len) {
    return copyStrOut(static_cast<SpyHost*>(ctx)->configDir, out, cap, len);
  }

  static GridLockStatus GRIDLOCK_CALL cbGetDataDir(void* ctx, char* out, size_t cap, size_t* len) {
    return copyStrOut(static_cast<SpyHost*>(ctx)->dataDir, out, cap, len);
  }

  static GridLockStatus GRIDLOCK_CALL cbGetWorkspaceRoot(void* ctx, char* out, size_t cap, size_t* len) {
    return copyStrOut(static_cast<SpyHost*>(ctx)->workspaceDir, out, cap, len);
  }

  static GridLockStatus GRIDLOCK_CALL cbIsTrusted(void* ctx, bool* outTrusted) {
    if (outTrusted) *outTrusted = static_cast<SpyHost*>(ctx)->workspaceTrusted;
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbDefer(void* ctx, uint32_t, gridlock_deferred_fn_t fn, void* userData) {
    auto* self = static_cast<SpyHost*>(ctx);
    self->deferredCalls.push_back({fn, userData});
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbRegisterCommand(void* ctx, const gridlock_command_desc_t* desc) {
    auto* self = static_cast<SpyHost*>(ctx);
    if (!desc || !desc->command_id_utf8) return GRIDLOCK_ERR_INVALID_ARG;
    self->commands[desc->command_id_utf8] = {desc->callback, desc->plugin_ctx};
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbUnregisterCommand(void* ctx, const char* cmdId) {
    auto* self = static_cast<SpyHost*>(ctx);
    if (!cmdId) return GRIDLOCK_ERR_INVALID_ARG;
    self->commands.erase(cmdId);
    self->unregisteredCommands.emplace_back(cmdId);
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbSetKeymap(void* ctx, const gridlock_keymap_desc_t* desc) {
    auto* self = static_cast<SpyHost*>(ctx);
    if (!desc || !desc->lhs_utf8) return GRIDLOCK_ERR_INVALID_ARG;
    if (!self->failKeymapLhs.empty() && self->failKeymapLhs == desc->lhs_utf8) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbDelKeymap(void* ctx, int32_t mode, const char* lhs, uint64_t bufferId) {
    auto* self = static_cast<SpyHost*>(ctx);
    self->deletedKeymaps.push_back({mode, lhs ? std::string(lhs) : std::string(), bufferId});
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbSubscribeAutocmd(void* ctx,
                                                         const gridlock_autocmd_desc_t* desc,
                                                         uint64_t* outHookId) {
    auto* self = static_cast<SpyHost*>(ctx);
    if (self->failNextAutocmdSubscribe) {
      self->failNextAutocmdSubscribe = false;
      return GRIDLOCK_ERR_EVAL_FAILED;
    }
    if (!desc || !desc->callback) return GRIDLOCK_ERR_INVALID_ARG;
    const uint64_t hid = self->nextHookId++;
    if (outHookId) *outHookId = hid;
    const AutocmdEntry entry{hid, desc->event_kind, desc->callback, desc->plugin_ctx};
    self->activeAutocmds.emplace(hid, entry);
    self->allSubscribedAutocmds.push_back(entry);
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbUnsubscribeAutocmd(void* ctx, uint64_t hookId) {
    auto* self = static_cast<SpyHost*>(ctx);
    self->activeAutocmds.erase(hookId);
    self->unsubscribedHookIds.push_back(hookId);
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbSetBreakpoint(void*, const char*, int32_t, const char*, int32_t* outId) {
    if (outId) *outId = 7;
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbSendMiAsync(void* ctx,
                                                    int32_t rank,
                                                    const char* cmd,
                                                    gridlock_mi_reply_fn_t cb,
                                                    void* userData) {
    auto* self = static_cast<SpyHost*>(ctx);
    self->miCalls.push_back({rank, cmd ? std::string(cmd) : std::string(), cb, userData});
    return GRIDLOCK_OK;
  }

  static GridLockStatus GRIDLOCK_CALL cbPromptInput(void* ctx,
                                                    const gridlock_prompt_desc_t*,
                                                    gridlock_prompt_reply_fn_t cb,
                                                    void* userData) {
    auto* self = static_cast<SpyHost*>(ctx);
    self->promptCalls.push_back({cb, userData});
    return GRIDLOCK_OK;
  }
};

struct LoadedLuaPlugin {
  QLibrary lib;
  gridlock_plugin_descriptor_t desc{};
  SpyHost* host = nullptr;

  bool load(SpyHost& spy) {
    host = &spy;
    lib.setFileName(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO));
    if (!lib.load()) return false;
    auto initFn = reinterpret_cast<gridlock_plugin_init_fn_t>(lib.resolve(GRIDLOCK_PLUGIN_INIT_SYMBOL));
    if (!initFn) return false;
    return initFn(&spy.hostApi, &desc) == GRIDLOCK_OK;
  }

  void shutdown() {
    if (desc.shutdown && desc.plugin_ctx && host) {
      desc.shutdown(desc.plugin_ctx, &host->hostApi);
      desc.plugin_ctx = nullptr;
      desc.shutdown = nullptr;
    }
  }

  ~LoadedLuaPlugin() { shutdown(); }
};

}  // namespace

class TestLuaVmLifetimes : public QObject {
  Q_OBJECT

 private slots:
  void testBreakpointOnHitTrackedAndSafeAcrossReload() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    SpyHost spy;
    spy.configDir = cfgDir.path().toStdString();
    spy.dataDir = cfgDir.path().toStdString();
    spy.workspaceDir = wsDir.path().toStdString();

    const QByteArray initV1 =
        "local id = gl.dbg.add_breakpoint('solver.cpp:42', {\n"
        "  on_hit = function(rank, ev)\n"
        "    gl.api.log('info', 'bp_hit_v1:' .. tostring(rank) .. ':' .. tostring(ev.line))\n"
        "  end,\n"
        "})\n"
        "assert(id == 7)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initV1));

    LoadedLuaPlugin plugin;
    QVERIFY(plugin.load(spy));
    QCOMPARE(spy.allSubscribedAutocmds.size(), size_t{1});
    QCOMPARE(spy.activeAutocmds.size(), size_t{1});
    const auto staleHook = spy.allSubscribedAutocmds.front();

    gridlock_autocmd_event_t ev{};
    ev.struct_size = static_cast<uint32_t>(sizeof(ev));
    ev.event_kind = GRIDLOCK_AUTOCMD_BREAKPOINT_HIT;
    ev.rank_id = 2;
    ev.file_or_uri_utf8 = "/tmp/solver.cpp";
    ev.line = 42u;
    ev.reason_utf8 = "breakpoint-hit";
    QCOMPARE(staleHook.cb(staleHook.ctx, &ev), GRIDLOCK_OK);
    QVERIFY(spy.hasLog("bp_hit_v1:2:42"));

    // Reload with empty init.lua: tracked bpHit autocmd hook must be unsubscribed.
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")),
                          "gl.api.log('info', 'bp_reloaded_v2')\n"));
    spy.logs.clear();
    QCOMPARE(spy.invokeCommand("lua.reload_init"), GRIDLOCK_OK);
    QVERIFY(spy.hasLog("bp_reloaded_v2"));
    QVERIFY2(spy.activeAutocmds.empty(), "gl.dbg.add_breakpoint autocmd hook must be unsubscribed on reload");
    QCOMPARE(spy.unsubscribedHookIds.size(), size_t{1});
    QCOMPARE(spy.unsubscribedHookIds.front(), staleHook.id);

    // Firing the stale hook callback after reload must safely no-op without UAF.
    QCOMPARE(staleHook.cb(staleHook.ctx, &ev), GRIDLOCK_OK);
    QVERIFY(!spy.hasLog("bp_hit_v1"));

    // Verify subscribe failure unwinds cleanly without crashing or leaking hooks.
    spy.failNextAutocmdSubscribe = true;
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initV1));
    QCOMPARE(spy.invokeCommand("lua.reload_init"), GRIDLOCK_OK);
    QVERIFY(spy.activeAutocmds.empty());

    plugin.shutdown();
    QCOMPARE(staleHook.cb(staleHook.ctx, &ev), GRIDLOCK_OK);
  }

  void testStaleAsyncCallbacksAfterReloadAndReentrantReload() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    SpyHost spy;
    spy.configDir = cfgDir.path().toStdString();
    spy.dataDir = cfgDir.path().toStdString();
    spy.workspaceDir = wsDir.path().toStdString();

    const QByteArray initV1 =
        "gl.api.defer(25, function() gl.api.log('info', 'stale_defer_ran') end)\n"
        "gl.dbg.send_mi_async(0, '-data-evaluate-expression x', function() gl.api.log('info', 'stale_mi_ran') end)\n"
        "gl.dbg.read_register(0, 'rax', function() gl.api.log('info', 'stale_reg_ran') end)\n"
        "gl.dbg.read_memory(0, '0x1000', 16, function() gl.api.log('info', 'stale_mem_ran') end)\n"
        "gl.ui.prompt_input({ title = 'T' }, function() gl.api.log('info', 'stale_prompt_ran') end)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initV1));

    LoadedLuaPlugin plugin;
    QVERIFY(plugin.load(spy));
    QCOMPARE(spy.deferredCalls.size(), size_t{1});
    QCOMPARE(spy.miCalls.size(), size_t{3});
    QCOMPARE(spy.promptCalls.size(), size_t{1});

    const auto staleDefer = spy.deferredCalls.front();
    const auto staleMi = spy.miCalls;
    const auto stalePrompt = spy.promptCalls.front();

    // Reload VM; all previous async handles must become invalid.
    const QByteArray initV2 =
        "gl.api.defer(10, function() gl.api.log('info', 'trigger_reentrant_reload') end)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initV2));
    spy.logs.clear();
    QCOMPARE(spy.invokeCommand("lua.reload_init"), GRIDLOCK_OK);

    // Fire all 5 stale callbacks from gen 1: must safely no-op without UAF.
    staleDefer.fn(staleDefer.userData);
    for (const auto& m : staleMi) {
      m.cb(m.userData, m.rank, GRIDLOCK_OK, "^done,value=\"42\"");
    }
    stalePrompt.cb(stalePrompt.userData, true, "hello");
    QVERIFY(!spy.hasLog("stale_defer_ran"));
    QVERIFY(!spy.hasLog("stale_mi_ran"));
    QVERIFY(!spy.hasLog("stale_reg_ran"));
    QVERIFY(!spy.hasLog("stale_mem_ran"));
    QVERIFY(!spy.hasLog("stale_prompt_ran"));

    // Re-entrant lua.reload_init inside an active defer callback must not UAF or double-free.
    QCOMPARE(spy.deferredCalls.size(), size_t{2});
    const auto reentrantDefer = spy.deferredCalls.back();
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")),
                          "gl.api.log('info', 'reentrant_v3_ready')\n"));
    bool didReentrantReload = false;
    spy.onLogHook = [&](const std::string& msg) {
      if (!didReentrantReload && msg == "trigger_reentrant_reload") {
        didReentrantReload = true;
        QCOMPARE(spy.invokeCommand("lua.reload_init"), GRIDLOCK_OK);
      }
    };
    reentrantDefer.fn(reentrantDefer.userData);
    spy.onLogHook = nullptr;
    QVERIFY(didReentrantReload);
    QVERIFY(spy.hasLog("reentrant_v3_ready"));

    // Firing stale callbacks after full shutdown must also safely no-op.
    plugin.shutdown();
    staleDefer.fn(staleDefer.userData);
    reentrantDefer.fn(reentrantDefer.userData);
  }

  void testBufferLocalKeymapCleanupAndFailureUnwind() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    SpyHost spy;
    spy.configDir = cfgDir.path().toStdString();
    spy.dataDir = cfgDir.path().toStdString();
    spy.workspaceDir = wsDir.path().toStdString();
    spy.failKeymapLhs = "g f";

    const QByteArray initLua =
        "local ok1 = gl.keymap.set('normal', 'g d', function() gl.api.log('info', 'km_ok') end, { buffer = 42 })\n"
        "local ok2 = gl.keymap.set('normal', 'g f', function() gl.api.log('info', 'km_fail') end, { buffer = 99 })\n"
        "assert(ok1 == true)\n"
        "assert(ok2 == false)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    LoadedLuaPlugin plugin;
    QVERIFY(plugin.load(spy));

    // Failed set_keymap for 'g f' must have unwound its synthetic command immediately.
    QCOMPARE(spy.unregisteredCommands.size(), size_t{1});
    QVERIFY(spy.unregisteredCommands.front().rfind("lua.keymap_fn_", 0) == 0);
    QCOMPARE(spy.commands.size(), size_t{2});  // lua.reload_init + 1 synthetic cmd for 'g d'

    // Reload must delete the buffer-local keymap with buffer_id == 42 (not 0).
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), ""));
    QCOMPARE(spy.invokeCommand("lua.reload_init"), GRIDLOCK_OK);
    QCOMPARE(spy.deletedKeymaps.size(), size_t{1});
    QCOMPARE(spy.deletedKeymaps.front().mode, static_cast<int32_t>(GRIDLOCK_KEYMAP_MODE_NORMAL));
    QCOMPARE(spy.deletedKeymaps.front().lhs, std::string("g d"));
    QCOMPARE(spy.deletedKeymaps.front().bufferId, uint64_t{42});
    QCOMPARE(spy.commands.size(), size_t{1});  // only lua.reload_init remains

    plugin.shutdown();
    QVERIFY(spy.commands.empty());
  }

  void testNestedProtectedCallPreservesOuterWatchdog() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    SpyHost spy;
    spy.configDir = cfgDir.path().toStdString();
    spy.dataDir = cfgDir.path().toStdString();
    spy.workspaceDir = wsDir.path().toStdString();

    const QByteArray initLua =
        "gl.autocmd.create('RankStopped', function(ev)\n"
        "  gl.api.log('info', 'inner_autocmd_done:' .. tostring(ev.rank_id))\n"
        "end)\n"
        "gl.keymap.register_command('lua.outer_spin', 'Outer Spin', function()\n"
        "  gl.api.log('info', 'dispatch_inner_autocmd')\n"
        "  while true do end\n"
        "end)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    LoadedLuaPlugin plugin;
    QVERIFY(plugin.load(spy));
    QCOMPARE(spy.activeAutocmds.size(), size_t{1});
    const auto innerHook = spy.activeAutocmds.begin()->second;

    spy.onLogHook = [&](const std::string& msg) {
      if (msg == "dispatch_inner_autocmd") {
        gridlock_autocmd_event_t ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.event_kind = GRIDLOCK_AUTOCMD_RANK_STOPPED;
        ev.rank_id = 3;
        QCOMPARE(innerHook.cb(innerHook.ctx, &ev), GRIDLOCK_OK);
      }
    };

    QElapsedTimer timer;
    timer.start();
    const GridLockStatus st = spy.invokeCommand("lua.outer_spin");
    spy.onLogHook = nullptr;

    QVERIFY2(spy.hasLog("inner_autocmd_done:3"), "Inner synchronous autocmd must have run");
    QVERIFY2(timer.elapsed() < 5000, "Outer runaway loop must still be aborted promptly by watchdog");
    QCOMPARE(st, GRIDLOCK_ERR_TIMEOUT);

    plugin.shutdown();
  }
};

QTEST_GUILESS_MAIN(TestLuaVmLifetimes)
#include "test_lua_vm_lifetimes.moc"
