/**
 * @file LuaVmRuntime.hpp
 * @brief RAII Lua / LuaJIT VM runtime for GridLock's optional Tier-2 Lua plugin host.
 *
 * Pure C++23 + Lua C API + `include/gridlock/plugin_api.h` (zero Qt headers).
 */

#pragma once

#include "gridlock/plugin_api.h"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
#if defined(__has_include)
#if __has_include(<luajit.h>)
#include <luajit.h>
#endif
#endif
}

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gridlock::lua_host {

inline constexpr int kLuaInstructionBudget = 1000000;

inline const char* luaAbiVersionString() noexcept {
#if LUA_VERSION_NUM == 501
  return "5.1";
#elif LUA_VERSION_NUM == 502
  return "5.2";
#elif LUA_VERSION_NUM == 503
  return "5.3";
#else
  return "5.4";
#endif
}

inline size_t glLuaRawLen(lua_State* L, int idx) {
#if LUA_VERSION_NUM == 501
  return lua_objlen(L, idx);
#else
  return lua_rawlen(L, idx);
#endif
}

inline void glLuaSetFuncs(lua_State* L, const luaL_Reg* funcs, int nup) {
#if LUA_VERSION_NUM == 501
  for (; funcs->name != nullptr; ++funcs) {
    for (int i = 0; i < nup; ++i) lua_pushvalue(L, -nup);
    lua_pushcclosure(L, funcs->func, nup);
    lua_setfield(L, -(nup + 2), funcs->name);
  }
  lua_pop(L, nup);
#else
  luaL_setfuncs(L, funcs, nup);
#endif
}

inline void glLuaSetChunkEnv(lua_State* L, int chunkIdx, int envIdx) {
  lua_pushvalue(L, envIdx);
#if LUA_VERSION_NUM == 501
  lua_setfenv(L, chunkIdx);
#else
  lua_setupvalue(L, chunkIdx, 1);
#endif
}

class LuaVmRuntime;

struct LuaCallbackSlot {
  LuaVmRuntime* runtime = nullptr;
  uint64_t generation = 0u;
  uintptr_t handle = 0u;
  int luaFuncRef = LUA_NOREF;
  std::string extraId;
};

struct ResolvedLuaCallback {
  LuaVmRuntime* runtime = nullptr;
  lua_State* state = nullptr;
  uint64_t generation = 0u;
  uintptr_t handle = 0u;
  int luaFuncRef = LUA_NOREF;
};

struct LuaBpHitContext {
  void* callbackHandle = nullptr;
  std::string fileFilter;
  std::string logExpr;
  int32_t rankFilter = -1;
  int32_t lineFilter = 0;
  bool autoContinue = false;
};

struct ResolvedBpHitContext {
  LuaVmRuntime* runtime = nullptr;
  uint64_t generation = 0u;
  LuaBpHitContext context;
};

struct TrackedKeymap {
  int32_t mode = GRIDLOCK_KEYMAP_MODE_GLOBAL;
  std::string lhs;
  uint64_t bufferId = 0u;
};

/**
 * @class LuaVmRuntime
 * @brief Owns the embedded `lua_State*`, offline LuaRocks paths, timeout watchdog,
 *        untrusted workspace sandbox, and callback lifetime tracking.
 */
class LuaVmRuntime {
 public:
  explicit LuaVmRuntime(const gridlock_host_api_t* host);
  ~LuaVmRuntime();

  LuaVmRuntime(const LuaVmRuntime&) = delete;
  LuaVmRuntime& operator=(const LuaVmRuntime&) = delete;

  bool initialize();
  bool reloadInitScripts();
  bool evalPlaygroundScript(const std::string& source,
                            const std::string& chunkName,
                            std::string* outError = nullptr);
  void shutdown();

  lua_State* state() noexcept { return m_L; }
  const gridlock_host_api_t* host() const noexcept { return m_host; }

  void log(GridLockLogLevel level, const std::string& msg) const;
  std::string queryHostDir(GridLockStatus (GRIDLOCK_CALL *fn)(void*, char*, size_t, size_t*)) const;
  bool isWorkspaceTrusted() const;

  bool runProtectedCall(int nargs, int nresults, const char* contextTag, std::string* outError = nullptr);
  bool loadAndRunFile(const std::string& filePath, bool sandboxed);

  void* retainCallback(int luaFnStackIdx, std::string extraId = {});
  void releaseCallbackSlot(void* opaqueHandle) noexcept;
  static std::optional<ResolvedLuaCallback> resolveCallback(void* opaqueHandle) noexcept;
  static void releaseCallbackHandle(void* opaqueHandle) noexcept;

  void* registerBpHitContext(LuaBpHitContext ctx);
  void releaseBpHitContext(void* opaqueHandle) noexcept;
  static std::optional<ResolvedBpHitContext> resolveBpHitContext(void* opaqueHandle) noexcept;

  uint64_t vmGeneration() const noexcept { return m_vmGeneration; }
  bool isStateActive(lua_State* state, uint64_t generation) const noexcept {
    return state != nullptr && m_L == state && m_vmGeneration == generation;
  }

  // Resource tracking for clean `lua.reload_init` hot-reload without leaks.
  void trackCommand(const std::string& cmdId);
  void trackKeymap(int32_t mode, const std::string& lhs, uint64_t bufferId = 0u);
  void trackAutocmd(uint64_t hookId);
  void trackBuffer(uint64_t bufId);
  void trackPanel(uint64_t panelId);
  void trackPopup(uint64_t popupId);
  void trackStatusSegment(const std::string& segId);
  void trackVisualizer(const std::string& visId);
  void trackRankBadge(int32_t rank);
  void trackMcpTool(const std::string& name, void* cbHandle);
  void untrackMcpTool(const std::string& name);
  void trackMcpResource(const std::string& uriSuffix, void* cbHandle);
  void untrackMcpResource(const std::string& uriSuffix);

  std::string nextSyntheticCommandId();
  static LuaVmRuntime* fromLua(lua_State* L) noexcept;

  bool timedOutFlag() const noexcept { return m_timedOut; }
  void setTimedOutFlag(bool v) noexcept { m_timedOut = v; }

 private:
  void createVmState();
  void destroyVmState();
  void cleanupTrackedUserResources();
  void seedOfflineLuaRocksPaths();
  void pushSandboxedEnvTable();
  void registerGlobalGlTable();
  void registerReloadCommand();

  static void instructionTimeoutHook(lua_State* L, lua_Debug* ar);
  static GridLockStatus GRIDLOCK_CALL cbReloadInitCommand(void* pluginCtx,
                                                          const char* commandIdUtf8,
                                                          const char* argsUtf8) noexcept;

  const gridlock_host_api_t* m_host = nullptr;
  lua_State* m_L = nullptr;
  uint64_t m_vmGeneration = 1u;
  uint64_t m_synthCmdSeq = 1u;
  int m_pcallDepth = 0;
  bool m_timedOut = false;

  std::unordered_map<lua_State*, int> m_statePcallDepth;
  std::vector<lua_State*> m_deferredCloseStates;
  std::unordered_map<uintptr_t, LuaCallbackSlot> m_callbackSlots;
  std::unordered_map<uintptr_t, LuaBpHitContext> m_bpHitContexts;
  std::vector<std::string> m_trackedCommands;
  std::vector<TrackedKeymap> m_trackedKeymaps;
  std::vector<uint64_t> m_trackedAutocmds;
  std::vector<uint64_t> m_trackedBuffers;
  std::vector<uint64_t> m_trackedPanels;
  std::vector<uint64_t> m_trackedPopups;
  std::vector<std::string> m_trackedStatusSegments;
  std::vector<std::string> m_trackedVisualizers;
  std::vector<int32_t> m_trackedRankBadges;
  std::unordered_map<std::string, void*> m_trackedMcpTools;
  std::unordered_map<std::string, void*> m_trackedMcpResources;
};

void registerLuaCoreBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx);
void registerLuaBufferBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx);
void registerLuaMarksBindings(lua_State* L, int glTableIdx);
bool applyLuaVirtLinesOpt(lua_State* L,
                          LuaVmRuntime* rt,
                          gridlock_buf_id_t bid,
                          uint32_t nsId,
                          uint32_t extmarkId,
                          int optsIdx);
void registerLuaEditorBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx);
void registerLuaDbgUiBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx);
void registerLuaUiBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx);
void registerLuaDbgHelpers(lua_State* L, int dbgTableIdx);
void registerLuaCanvasBindings(lua_State* L, int uiTableIdx);
void registerLuaMcpBindings(lua_State* L, int glTableIdx);
void registerLuaGitPatchEmailBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx);
void cancelLuaGitPatchEmailOps(LuaVmRuntime* rt) noexcept;
void registerLuaColorsBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx);
void cleanupLuaColorsBindings(LuaVmRuntime* rt) noexcept;
void registerLuaLayoutBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx);

bool isBinaryLuaChunk(std::string_view source) noexcept;
void hardenGlobalStringMetatable(lua_State* L);

}  // namespace gridlock::lua_host
