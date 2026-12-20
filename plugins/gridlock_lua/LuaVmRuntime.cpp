/**
 * @file LuaVmRuntime.cpp
 * @brief Embedded Lua / LuaJIT lifecycle, offline LuaRocks path seeding,
 *        `lua_sethook` timeout watchdog, and untrusted workspace sandboxing.
 */

#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace gridlock::lua_host {

namespace {

constexpr const char* kRuntimeRegistryKey = "gridlock.lua_vm_runtime";

struct HandleRegistryEntry {
  LuaVmRuntime* runtime = nullptr;
  uint64_t generation = 0u;
  bool isBpHitContext = false;
};

struct GlobalHandleRegistry {
  std::mutex mutex;
  uintptr_t nextHandle = 1u;
  std::unordered_map<uintptr_t, HandleRegistryEntry> entries;
};

GlobalHandleRegistry& handleRegistry() {
  static GlobalHandleRegistry reg;
  return reg;
}

void* encodeHandle(uintptr_t handle) noexcept {
  return reinterpret_cast<void*>(handle);
}

uintptr_t decodeHandle(void* opaque) noexcept {
  return reinterpret_cast<uintptr_t>(opaque);
}

uintptr_t allocateHandleLocked(GlobalHandleRegistry& reg) noexcept {
  uintptr_t h = reg.nextHandle++;
  if (h == 0u) h = reg.nextHandle++;
  while (reg.entries.find(h) != reg.entries.end()) {
    h = reg.nextHandle++;
    if (h == 0u) h = reg.nextHandle++;
  }
  return h;
}

void copyGlobalIfPresent(lua_State* L, int envIdx, const char* name) {
  lua_getglobal(L, name);
  if (!lua_isnil(L, -1)) {
    lua_setfield(L, envIdx, name);
  } else {
    lua_pop(L, 1);
  }
}

void copySafeSubtable(lua_State* L,
                      int envIdx,
                      const char* tableName,
                      std::initializer_list<const char*> allowedKeys) {
  lua_getglobal(L, tableName);
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    return;
  }
  const int srcIdx = lua_gettop(L);
  lua_newtable(L);
  const int dstIdx = lua_gettop(L);
  for (const char* key : allowedKeys) {
    lua_getfield(L, srcIdx, key);
    if (!lua_isnil(L, -1)) {
      lua_setfield(L, dstIdx, key);
    } else {
      lua_pop(L, 1);
    }
  }
  lua_setfield(L, envIdx, tableName);
  lua_pop(L, 1);
}

int luaPrintBridge(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt) return 0;
  const int n = lua_gettop(L);
  std::string out;
  lua_getglobal(L, "tostring");
  for (int i = 1; i <= n; ++i) {
    if (i > 1) out += '\t';
    lua_pushvalue(L, -1);
    lua_pushvalue(L, i);
    if (lua_pcall(L, 1, 1, 0) == 0) {
      size_t len = 0u;
      const char* s = lua_tolstring(L, -1, &len);
      if (s) out.append(s, len);
    } else {
      out.append("<tostring error>");
    }
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
  rt->log(GRIDLOCK_LOG_INFO, out);
  return 0;
}

}  // namespace

LuaVmRuntime::LuaVmRuntime(const gridlock_host_api_t* host) : m_host(host) {}

LuaVmRuntime::~LuaVmRuntime() {
  shutdown();
  for (lua_State* oldL : m_deferredCloseStates) {
    if (oldL) lua_close(oldL);
  }
  m_deferredCloseStates.clear();
}

void LuaVmRuntime::log(GridLockLogLevel level, const std::string& msg) const {
  if (m_host && m_host->core && m_host->core->log_message) {
    (void)m_host->core->log_message(m_host->host_ctx, level, msg.c_str());
  }
}

std::string LuaVmRuntime::queryHostDir(
    GridLockStatus (GRIDLOCK_CALL *fn)(void*, char*, size_t, size_t*)) const {
  if (!m_host || !m_host->core || !fn) return {};
  char buf[1024]{};
  size_t len = 0u;
  const GridLockStatus st = fn(m_host->host_ctx, buf, sizeof(buf), &len);
  if (st == GRIDLOCK_OK) return std::string(buf, len);
  if (st == GRIDLOCK_ERR_BUFFER_TOO_SMALL && len > 0u) {
    std::string dyn(len + 1u, '\0');
    size_t len2 = 0u;
    if (fn(m_host->host_ctx, dyn.data(), dyn.size(), &len2) == GRIDLOCK_OK) {
      dyn.resize(len2);
      return dyn;
    }
  }
  return {};
}

bool LuaVmRuntime::isWorkspaceTrusted() const {
  if (!m_host || !m_host->core || !m_host->core->is_workspace_trusted) return false;
  bool trusted = false;
  if (m_host->core->is_workspace_trusted(m_host->host_ctx, &trusted) != GRIDLOCK_OK) return false;
  return trusted;
}

LuaVmRuntime* LuaVmRuntime::fromLua(lua_State* L) noexcept {
  if (!L) return nullptr;
  lua_getfield(L, LUA_REGISTRYINDEX, kRuntimeRegistryKey);
  auto* rt = static_cast<LuaVmRuntime*>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  return rt;
}

void LuaVmRuntime::instructionTimeoutHook(lua_State* L, lua_Debug* /*ar*/) {
  LuaVmRuntime* rt = fromLua(L);
  if (rt) {
    rt->setTimedOutFlag(true);
  }
  // Re-arm at instruction count 1 so nested pcall() cannot trap and continue spinning.
  lua_sethook(L, &LuaVmRuntime::instructionTimeoutHook, LUA_MASKCOUNT, 1);
  luaL_error(L, "GridLock Lua execution budget exceeded (%d instructions); aborting runaway script",
             kLuaInstructionBudget);
}

bool LuaVmRuntime::runProtectedCall(int nargs, int nresults, const char* contextTag, std::string* outError) {
  lua_State* const callState = m_L;
  if (!callState) return false;

  struct PcallDepthGuard {
    LuaVmRuntime* rt = nullptr;
    lua_State* state = nullptr;
    bool installedHook = false;

    PcallDepthGuard(LuaVmRuntime* r, lua_State* s) : rt(r), state(s) {
      ++rt->m_pcallDepth;
      int& depth = rt->m_statePcallDepth[state];
      if (depth == 0) {
        rt->m_timedOut = false;
        lua_sethook(state, &LuaVmRuntime::instructionTimeoutHook, LUA_MASKCOUNT, kLuaInstructionBudget);
        installedHook = true;
      }
      ++depth;
    }

    ~PcallDepthGuard() {
      const auto it = rt->m_statePcallDepth.find(state);
      if (it != rt->m_statePcallDepth.end()) {
        if (--it->second <= 0) {
          rt->m_statePcallDepth.erase(it);
          if (installedHook) {
            lua_sethook(state, nullptr, 0, 0);
          }
        }
      }
      --rt->m_pcallDepth;
      if (rt->m_pcallDepth == 0 && !rt->m_deferredCloseStates.empty()) {
        auto states = std::move(rt->m_deferredCloseStates);
        rt->m_deferredCloseStates.clear();
        for (lua_State* oldL : states) {
          if (oldL) lua_close(oldL);
        }
      }
    }
  };

  PcallDepthGuard depthGuard(this, callState);
  const int status = lua_pcall(callState, nargs, nresults, 0);
  if (status != 0) {
    const char* err = lua_tostring(callState, -1);
    const std::string rawErr = err ? std::string(err) : std::string("unknown Lua error");
    if (outError) *outError = rawErr;
    std::string msg = std::string("[gridlock_lua] ") + (contextTag ? contextTag : "pcall") + ": " + rawErr;
    lua_pop(callState, 1);
    log(GRIDLOCK_LOG_ERROR, msg);
    return false;
  }
  return true;
}

void LuaVmRuntime::seedOfflineLuaRocksPaths() {
  if (!m_L) return;
  const std::string abi = luaAbiVersionString();
  const std::string cfgDir = queryHostDir(m_host->core->get_config_dir);
  const std::string dataDir = queryHostDir(m_host->core->get_data_dir);
  const char* homeEnv = std::getenv("HOME");
  const std::string homeDir = homeEnv ? std::string(homeEnv) : std::string();

  std::string luaPrefix;
  std::string cPrefix;
  auto addLuaRoots = [&](const std::string& cfgRoot, const std::string& dataRoot) {
    if (!cfgRoot.empty()) {
      luaPrefix += cfgRoot + "/lua/?.lua;";
      luaPrefix += cfgRoot + "/lua/?/init.lua;";
    }
    if (!dataRoot.empty()) {
      luaPrefix += dataRoot + "/luarocks/share/lua/" + abi + "/?.lua;";
      luaPrefix += dataRoot + "/luarocks/share/lua/" + abi + "/?/init.lua;";
      cPrefix += dataRoot + "/luarocks/lib/lua/" + abi + "/?.so;";
    }
  };

  addLuaRoots(cfgDir, dataDir);
  if (cfgDir.empty() && !homeDir.empty()) {
    addLuaRoots(homeDir + "/.config/gridlock", homeDir + "/.local/share/gridlock");
  }

  lua_getglobal(m_L, "package");
  if (lua_istable(m_L, -1)) {
    lua_getfield(m_L, -1, "path");
    const char* oldPath = lua_tostring(m_L, -1);
    const std::string mergedPath = luaPrefix + (oldPath ? oldPath : "");
    lua_pop(m_L, 1);
    lua_pushlstring(m_L, mergedPath.data(), mergedPath.size());
    lua_setfield(m_L, -2, "path");

    lua_getfield(m_L, -1, "cpath");
    const char* oldCpath = lua_tostring(m_L, -1);
    const std::string mergedCpath = cPrefix + (oldCpath ? oldCpath : "");
    lua_pop(m_L, 1);
    lua_pushlstring(m_L, mergedCpath.data(), mergedCpath.size());
    lua_setfield(m_L, -2, "cpath");
  }
  lua_pop(m_L, 1);

  // Offline-only attempt to activate an already-installed local luarocks.loader (zero network calls).
  lua_getglobal(m_L, "require");
  if (lua_isfunction(m_L, -1)) {
    lua_pushliteral(m_L, "luarocks.loader");
    lua_sethook(m_L, &LuaVmRuntime::instructionTimeoutHook, LUA_MASKCOUNT, kLuaInstructionBudget);
    const int st = lua_pcall(m_L, 1, 0, 0);
    lua_sethook(m_L, nullptr, 0, 0);
    if (st != 0) lua_pop(m_L, 1);
  } else {
    lua_pop(m_L, 1);
  }
}

void LuaVmRuntime::pushSandboxedEnvTable() {
  lua_newtable(m_L);
  const int envIdx = lua_gettop(m_L);

  for (const char* g : {"assert", "error", "ipairs", "next", "pairs", "pcall", "xpcall",
                        "select", "tonumber", "tostring", "type", "unpack",
                        "table", "string", "math", "utf8", "bit", "print", "gl"}) {
    copyGlobalIfPresent(m_L, envIdx, g);
  }
  // Safe os subset: strip execute, remove, rename, exit, setlocale, tmpname.
  copySafeSubtable(m_L, envIdx, "os", {"clock", "date", "difftime", "time"});
  // Safe io stub: strip popen, open, lines, input, output, tmpfile completely.
  lua_newtable(m_L);
  lua_setfield(m_L, envIdx, "io");
  // Safe package subset: strip loadlib and cpath to block native code loading from untrusted workspace.
  copySafeSubtable(m_L, envIdx, "package", {"config", "loaded", "path"});

  lua_pushvalue(m_L, envIdx);
  lua_setfield(m_L, envIdx, "_G");
}

bool LuaVmRuntime::loadAndRunFile(const std::string& filePath, bool sandboxed) {
  if (!m_L || filePath.empty()) return false;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(filePath, ec)) return true;

  std::ifstream in(filePath, std::ios::binary);
  if (!in.is_open()) {
    log(GRIDLOCK_LOG_WARN, "[gridlock_lua] Unable to open script: " + filePath);
    return false;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  const std::string source = ss.str();
  const std::string chunkName = "@" + filePath;

  if (luaL_loadbuffer(m_L, source.data(), source.size(), chunkName.c_str()) != 0) {
    const char* err = lua_tostring(m_L, -1);
    log(GRIDLOCK_LOG_ERROR, std::string("[gridlock_lua] Syntax error in ") + filePath + ": " +
                                (err ? err : "unknown error"));
    lua_pop(m_L, 1);
    return false;
  }

  if (sandboxed) {
    const int chunkIdx = lua_gettop(m_L);
    pushSandboxedEnvTable();
    const int envIdx = lua_gettop(m_L);
    glLuaSetChunkEnv(m_L, chunkIdx, envIdx);
    lua_pop(m_L, 1);
  }
  return runProtectedCall(0, 0, filePath.c_str());
}

void LuaVmRuntime::registerGlobalGlTable() {
  lua_newtable(m_L);
  const int glIdx = lua_gettop(m_L);
  registerLuaCoreBindings(m_L, this, glIdx);
  registerLuaEditorBindings(m_L, this, glIdx);
  registerLuaDbgUiBindings(m_L, this, glIdx);
  registerLuaMcpBindings(m_L, glIdx);
  registerLuaGitPatchEmailBindings(m_L, this, glIdx);
  registerLuaColorsBindings(m_L, this, glIdx);
  registerLuaLayoutBindings(m_L, this, glIdx);
  lua_setglobal(m_L, "gl");
}

void LuaVmRuntime::createVmState() {
  m_L = luaL_newstate();
  if (!m_L) return;
  luaL_openlibs(m_L);
#ifdef LUAJIT_VERSION
  // LuaJIT native traces bypass LUA_MASKCOUNT hooks; keep the fast assembly interpreter
  // active so the instruction-count watchdog deterministically aborts runaway loops.
  luaJIT_setmode(m_L, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
#endif

  lua_pushlightuserdata(m_L, this);
  lua_setfield(m_L, LUA_REGISTRYINDEX, kRuntimeRegistryKey);

  lua_pushcfunction(m_L, &luaPrintBridge);
  lua_setglobal(m_L, "print");

  seedOfflineLuaRocksPaths();
  registerGlobalGlTable();
}

void LuaVmRuntime::destroyVmState() {
  cancelLuaGitPatchEmailOps(this);
  cleanupLuaColorsBindings(this);
  ++m_vmGeneration;
  {
    auto& reg = handleRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    for (const auto& [h, _] : m_callbackSlots) {
      reg.entries.erase(h);
    }
    for (const auto& [h, _] : m_bpHitContexts) {
      reg.entries.erase(h);
    }
  }
  m_bpHitContexts.clear();
  if (m_L) {
    for (auto& [_, slot] : m_callbackSlots) {
      if (slot.luaFuncRef != LUA_NOREF) {
        luaL_unref(m_L, LUA_REGISTRYINDEX, slot.luaFuncRef);
        slot.luaFuncRef = LUA_NOREF;
      }
    }
    if (m_statePcallDepth.find(m_L) != m_statePcallDepth.end()) {
      m_deferredCloseStates.push_back(m_L);
    } else {
      lua_close(m_L);
    }
    m_L = nullptr;
  }
  m_callbackSlots.clear();
}

void LuaVmRuntime::cleanupTrackedUserResources() {
  if (!m_host) return;
  if (m_host->autocmd && m_host->autocmd->unsubscribe) {
    for (const uint64_t hid : m_trackedAutocmds) {
      (void)m_host->autocmd->unsubscribe(m_host->host_ctx, hid);
    }
  }
  m_trackedAutocmds.clear();

  if (m_host->keymap) {
    if (m_host->keymap->del_keymap) {
      for (const auto& km : m_trackedKeymaps) {
        (void)m_host->keymap->del_keymap(m_host->host_ctx, km.mode, km.lhs.c_str(), km.bufferId);
      }
    }
    if (m_host->keymap->unregister_command) {
      for (const auto& cid : m_trackedCommands) {
        (void)m_host->keymap->unregister_command(m_host->host_ctx, cid.c_str());
      }
    }
  }
  m_trackedKeymaps.clear();
  m_trackedCommands.clear();

  if (m_host->dbg) {
    if (m_host->dbg->unregister_type_visualizer) {
      for (const auto& vid : m_trackedVisualizers) {
        (void)m_host->dbg->unregister_type_visualizer(m_host->host_ctx, vid.c_str());
      }
    }
    if (m_host->dbg->clear_rank_badge) {
      for (const int32_t r : m_trackedRankBadges) {
        (void)m_host->dbg->clear_rank_badge(m_host->host_ctx, r);
      }
    }
  }
  m_trackedVisualizers.clear();
  m_trackedRankBadges.clear();

  if (m_host->ui) {
    if (m_host->ui->close_panel) {
      for (const uint64_t pid : m_trackedPanels) (void)m_host->ui->close_panel(m_host->host_ctx, pid);
    }
    if (m_host->ui->close_popup) {
      for (const uint64_t popId : m_trackedPopups) (void)m_host->ui->close_popup(m_host->host_ctx, popId);
    }
    if (m_host->ui->remove_status_segment) {
      for (const auto& sid : m_trackedStatusSegments) {
        (void)m_host->ui->remove_status_segment(m_host->host_ctx, sid.c_str());
      }
    }
  }
  m_trackedPanels.clear();
  m_trackedPopups.clear();
  m_trackedStatusSegments.clear();

  if (m_host->mcp) {
    if (m_host->mcp->unregister_tool) {
      for (const auto& [name, handle] : m_trackedMcpTools) {
        (void)m_host->mcp->unregister_tool(name.c_str());
        releaseCallbackSlot(handle);
      }
    }
    if (m_host->mcp->unregister_resource) {
      for (const auto& [suffix, handle] : m_trackedMcpResources) {
        (void)m_host->mcp->unregister_resource(suffix.c_str());
        releaseCallbackSlot(handle);
      }
    }
  }
  m_trackedMcpTools.clear();
  m_trackedMcpResources.clear();

  if (m_host->diag && m_host->diag->clear_diagnostics) {
    (void)m_host->diag->clear_diagnostics(m_host->host_ctx, GRIDLOCK_INVALID_BUF_ID, 0u);
  }
  if (m_host->buf && m_host->buf->close_buffer) {
    for (const uint64_t bid : m_trackedBuffers) (void)m_host->buf->close_buffer(m_host->host_ctx, bid);
  }
  m_trackedBuffers.clear();
}

void LuaVmRuntime::registerReloadCommand() {
  if (!m_host || !m_host->keymap || !m_host->keymap->register_command) return;
  gridlock_command_desc_t cmd = {};
  cmd.struct_size = static_cast<uint32_t>(sizeof(cmd));
  cmd.command_id_utf8 = "lua.reload_init";
  cmd.title_utf8 = "Reload Lua Configuration";
  cmd.description_utf8 = "Reload ~/.config/gridlock/init.lua and workspace .gridlock/init.lua";
  cmd.callback = &LuaVmRuntime::cbReloadInitCommand;
  cmd.plugin_ctx = this;
  (void)m_host->keymap->register_command(m_host->host_ctx, &cmd);
}

GridLockStatus GRIDLOCK_CALL LuaVmRuntime::cbReloadInitCommand(void* pluginCtx,
                                                               const char* /*commandIdUtf8*/,
                                                               const char* /*argsUtf8*/) noexcept {
  try {
    auto* self = static_cast<LuaVmRuntime*>(pluginCtx);
    if (!self) return GRIDLOCK_ERR_INVALID_ARG;
    return self->reloadInitScripts() ? GRIDLOCK_OK : GRIDLOCK_ERR_EVAL_FAILED;
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

bool LuaVmRuntime::initialize() {
  registerReloadCommand();
  return reloadInitScripts();
}

bool LuaVmRuntime::evalPlaygroundScript(const std::string& source,
                                        const std::string& chunkName,
                                        std::string* outError) {
  cleanupTrackedUserResources();
  destroyVmState();
  createVmState();
  if (!m_L) {
    if (outError) *outError = "Failed to initialize isolated Lua VM state";
    return false;
  }
  const std::string tag = chunkName.empty() ? "@playground.lua" : ("@" + chunkName);
  if (luaL_loadbuffer(m_L, source.data(), source.size(), tag.c_str()) != 0) {
    const char* err = lua_tostring(m_L, -1);
    const std::string rawErr = err ? std::string(err) : std::string("Lua syntax error");
    if (outError) *outError = rawErr;
    log(GRIDLOCK_LOG_ERROR, "[gridlock_lua] " + rawErr);
    lua_pop(m_L, 1);
    return false;
  }
  return runProtectedCall(0, 0, chunkName.empty() ? "playground.lua" : chunkName.c_str(), outError);
}

bool LuaVmRuntime::reloadInitScripts() {
  cleanupTrackedUserResources();
  destroyVmState();
  createVmState();
  if (!m_L) return false;

  auto prependPluginLuaPath = [this](const std::string& pluginDir) {
    if (!m_L || pluginDir.empty()) return;
    const std::string prefix =
        pluginDir + "/lua/?.lua;" + pluginDir + "/lua/?/init.lua;" + pluginDir + "/?.lua;";
    lua_getglobal(m_L, "package");
    if (lua_istable(m_L, -1)) {
      lua_getfield(m_L, -1, "path");
      const char* oldPath = lua_tostring(m_L, -1);
      const std::string merged = prefix + (oldPath ? oldPath : "");
      lua_pop(m_L, 1);
      lua_pushlstring(m_L, merged.data(), merged.size());
      lua_setfield(m_L, -2, "path");
    }
    lua_pop(m_L, 1);
  };

  auto loadInstalledLuaPluginsInDir = [&](const std::string& pluginsDir, bool sandboxed) -> bool {
    bool ok = true;
    std::error_code ec;
    if (!std::filesystem::is_directory(pluginsDir, ec)) return true;
    std::vector<std::filesystem::path> pluginDirs;
    for (const auto& entry : std::filesystem::directory_iterator(pluginsDir, ec)) {
      if (ec) break;
      if (entry.is_symlink(ec) || !entry.is_directory(ec)) continue;
      const auto initFile = entry.path() / "init.lua";
      if (std::filesystem::is_regular_file(initFile, ec)) {
        pluginDirs.push_back(entry.path());
      }
    }
    std::sort(pluginDirs.begin(), pluginDirs.end());
    for (const auto& dir : pluginDirs) {
      prependPluginLuaPath(dir.string());
      if (!loadAndRunFile((dir / "init.lua").string(), sandboxed)) ok = false;
    }
    return ok;
  };

  bool allOk = true;
  const std::string cfgDir = queryHostDir(m_host->core->get_config_dir);
  if (!cfgDir.empty()) {
    const std::string userInit = cfgDir + "/init.lua";
    if (!loadAndRunFile(userInit, false)) allOk = false;
    if (!loadInstalledLuaPluginsInDir(cfgDir + "/plugins", false)) allOk = false;
  }

  const std::string wsRoot = queryHostDir(m_host->core->get_workspace_root);
  if (!wsRoot.empty()) {
    const bool trusted = isWorkspaceTrusted();
    const std::string wsInit = wsRoot + "/.gridlock/init.lua";
    std::error_code ec;
    if (std::filesystem::is_regular_file(wsInit, ec)) {
      if (!loadAndRunFile(wsInit, !trusted)) allOk = false;
    }
    if (!loadInstalledLuaPluginsInDir(wsRoot + "/.gridlock/plugins", !trusted)) allOk = false;
  }
  return allOk;
}

void LuaVmRuntime::shutdown() {
  cleanupTrackedUserResources();
  if (m_host && m_host->keymap && m_host->keymap->unregister_command) {
    (void)m_host->keymap->unregister_command(m_host->host_ctx, "lua.reload_init");
  }
  destroyVmState();
}

void* LuaVmRuntime::retainCallback(int luaFnStackIdx, std::string extraId) {
  if (!m_L) return nullptr;
  lua_pushvalue(m_L, luaFnStackIdx);
  const int ref = luaL_ref(m_L, LUA_REGISTRYINDEX);
  uintptr_t handle = 0u;
  {
    auto& reg = handleRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    handle = allocateHandleLocked(reg);
    reg.entries.emplace(handle, HandleRegistryEntry{this, m_vmGeneration, false});
  }
  LuaCallbackSlot slot;
  slot.runtime = this;
  slot.generation = m_vmGeneration;
  slot.handle = handle;
  slot.luaFuncRef = ref;
  slot.extraId = std::move(extraId);
  m_callbackSlots.emplace(handle, std::move(slot));
  return encodeHandle(handle);
}

void LuaVmRuntime::releaseCallbackSlot(void* opaqueHandle) noexcept {
  releaseCallbackHandle(opaqueHandle);
}

std::optional<ResolvedLuaCallback> LuaVmRuntime::resolveCallback(void* opaqueHandle) noexcept {
  try {
    const uintptr_t handle = decodeHandle(opaqueHandle);
    if (handle == 0u) return std::nullopt;
    auto& reg = handleRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    const auto regIt = reg.entries.find(handle);
    if (regIt == reg.entries.end() || regIt->second.isBpHitContext) return std::nullopt;
    LuaVmRuntime* rt = regIt->second.runtime;
    const uint64_t gen = regIt->second.generation;
    if (!rt || !rt->m_L || rt->m_vmGeneration != gen) return std::nullopt;
    const auto slotIt = rt->m_callbackSlots.find(handle);
    if (slotIt == rt->m_callbackSlots.end() || slotIt->second.generation != gen ||
        slotIt->second.luaFuncRef == LUA_NOREF) {
      return std::nullopt;
    }
    return ResolvedLuaCallback{rt, rt->m_L, gen, handle, slotIt->second.luaFuncRef};
  } catch (...) {
    return std::nullopt;
  }
}

void LuaVmRuntime::releaseCallbackHandle(void* opaqueHandle) noexcept {
  try {
    const uintptr_t handle = decodeHandle(opaqueHandle);
    if (handle == 0u) return;
    LuaVmRuntime* rt = nullptr;
    uint64_t gen = 0u;
    {
      auto& reg = handleRegistry();
      std::lock_guard<std::mutex> lock(reg.mutex);
      const auto regIt = reg.entries.find(handle);
      if (regIt == reg.entries.end() || regIt->second.isBpHitContext) return;
      rt = regIt->second.runtime;
      gen = regIt->second.generation;
      reg.entries.erase(regIt);
    }
    if (!rt || rt->m_vmGeneration != gen) return;
    const auto slotIt = rt->m_callbackSlots.find(handle);
    if (slotIt == rt->m_callbackSlots.end()) return;
    if (rt->m_L && slotIt->second.luaFuncRef != LUA_NOREF) {
      luaL_unref(rt->m_L, LUA_REGISTRYINDEX, slotIt->second.luaFuncRef);
      slotIt->second.luaFuncRef = LUA_NOREF;
    }
    rt->m_callbackSlots.erase(slotIt);
  } catch (...) {
  }
}

void* LuaVmRuntime::registerBpHitContext(LuaBpHitContext ctx) {
  if (!m_L) return nullptr;
  uintptr_t handle = 0u;
  {
    auto& reg = handleRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    handle = allocateHandleLocked(reg);
    reg.entries.emplace(handle, HandleRegistryEntry{this, m_vmGeneration, true});
  }
  m_bpHitContexts.emplace(handle, std::move(ctx));
  return encodeHandle(handle);
}

void LuaVmRuntime::releaseBpHitContext(void* opaqueHandle) noexcept {
  try {
    const uintptr_t handle = decodeHandle(opaqueHandle);
    if (handle == 0u) return;
    LuaVmRuntime* rt = nullptr;
    uint64_t gen = 0u;
    {
      auto& reg = handleRegistry();
      std::lock_guard<std::mutex> lock(reg.mutex);
      const auto regIt = reg.entries.find(handle);
      if (regIt == reg.entries.end() || !regIt->second.isBpHitContext) return;
      rt = regIt->second.runtime;
      gen = regIt->second.generation;
      reg.entries.erase(regIt);
    }
    if (!rt || rt->m_vmGeneration != gen) return;
    rt->m_bpHitContexts.erase(handle);
  } catch (...) {
  }
}

std::optional<ResolvedBpHitContext> LuaVmRuntime::resolveBpHitContext(void* opaqueHandle) noexcept {
  try {
    const uintptr_t handle = decodeHandle(opaqueHandle);
    if (handle == 0u) return std::nullopt;
    auto& reg = handleRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    const auto regIt = reg.entries.find(handle);
    if (regIt == reg.entries.end() || !regIt->second.isBpHitContext) return std::nullopt;
    LuaVmRuntime* rt = regIt->second.runtime;
    const uint64_t gen = regIt->second.generation;
    if (!rt || !rt->m_L || rt->m_vmGeneration != gen) return std::nullopt;
    const auto ctxIt = rt->m_bpHitContexts.find(handle);
    if (ctxIt == rt->m_bpHitContexts.end()) return std::nullopt;
    return ResolvedBpHitContext{rt, gen, ctxIt->second};
  } catch (...) {
    return std::nullopt;
  }
}

void LuaVmRuntime::trackCommand(const std::string& cmdId) { m_trackedCommands.push_back(cmdId); }
void LuaVmRuntime::trackKeymap(int32_t mode, const std::string& lhs, uint64_t bufferId) {
  m_trackedKeymaps.push_back({mode, lhs, bufferId});
}
void LuaVmRuntime::trackAutocmd(uint64_t hookId) { m_trackedAutocmds.push_back(hookId); }
void LuaVmRuntime::trackBuffer(uint64_t bufId) { m_trackedBuffers.push_back(bufId); }
void LuaVmRuntime::trackPanel(uint64_t panelId) { m_trackedPanels.push_back(panelId); }
void LuaVmRuntime::trackPopup(uint64_t popupId) { m_trackedPopups.push_back(popupId); }
void LuaVmRuntime::trackStatusSegment(const std::string& segId) { m_trackedStatusSegments.push_back(segId); }
void LuaVmRuntime::trackVisualizer(const std::string& visId) { m_trackedVisualizers.push_back(visId); }
void LuaVmRuntime::trackRankBadge(int32_t rank) { m_trackedRankBadges.push_back(rank); }

void LuaVmRuntime::trackMcpTool(const std::string& name, void* cbHandle) {
  if (auto it = m_trackedMcpTools.find(name); it != m_trackedMcpTools.end() && it->second != cbHandle) {
    releaseCallbackSlot(it->second);
  }
  m_trackedMcpTools[name] = cbHandle;
}

void LuaVmRuntime::untrackMcpTool(const std::string& name) {
  if (auto it = m_trackedMcpTools.find(name); it != m_trackedMcpTools.end()) {
    releaseCallbackSlot(it->second);
    m_trackedMcpTools.erase(it);
  }
}

void LuaVmRuntime::trackMcpResource(const std::string& uriSuffix, void* cbHandle) {
  if (auto it = m_trackedMcpResources.find(uriSuffix);
      it != m_trackedMcpResources.end() && it->second != cbHandle) {
    releaseCallbackSlot(it->second);
  }
  m_trackedMcpResources[uriSuffix] = cbHandle;
}

void LuaVmRuntime::untrackMcpResource(const std::string& uriSuffix) {
  if (auto it = m_trackedMcpResources.find(uriSuffix); it != m_trackedMcpResources.end()) {
    releaseCallbackSlot(it->second);
    m_trackedMcpResources.erase(it);
  }
}

std::string LuaVmRuntime::nextSyntheticCommandId() {
  return "lua.keymap_fn_" + std::to_string(m_synthCmdSeq++);
}

}  // namespace gridlock::lua_host
