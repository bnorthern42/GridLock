/**
 * @file LuaPluginMain.cpp
 * @brief C99 ABI v2.0 entrypoint (`gridlock_plugin_init`) for the optional Tier-2
 *        Lua / LuaJIT plugin host (`libgridlock_lua.so`).
 */

#include "LuaVmRuntime.hpp"

#include <cstdio>
#include <memory>
#include <string>

namespace {

std::unique_ptr<gridlock::lua_host::LuaVmRuntime> g_playgroundRuntime;

void GRIDLOCK_CALL luaPluginShutdown(void* pluginCtx, const gridlock_host_api_t* /*host*/) {
  g_playgroundRuntime.reset();
  auto* runtime = static_cast<gridlock::lua_host::LuaVmRuntime*>(pluginCtx);
  delete runtime;
}

}  // namespace

extern "C" GRIDLOCK_PLUGIN_EXPORT void GRIDLOCK_CALL gridlock_lua_playground_unload(void) {
  g_playgroundRuntime.reset();
}

extern "C" GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_lua_playground_eval(
    const gridlock_host_api_t* host,
    const char* sourceUtf8,
    const char* chunkNameUtf8,
    char* outErrorUtf8,
    size_t errCap) {
  if (outErrorUtf8 && errCap > 0u) outErrorUtf8[0] = '\0';
  if (!host || !sourceUtf8) return GRIDLOCK_ERR_INVALID_ARG;
  g_playgroundRuntime.reset();
  g_playgroundRuntime = std::make_unique<gridlock::lua_host::LuaVmRuntime>(host);
  std::string errMsg;
  const bool ok = g_playgroundRuntime->evalPlaygroundScript(
      sourceUtf8, chunkNameUtf8 ? chunkNameUtf8 : "playground.lua", &errMsg);
  if (!ok) {
    if (outErrorUtf8 && errCap > 0u) {
      std::snprintf(outErrorUtf8, errCap, "%s", errMsg.c_str());
    }
    const GridLockStatus failStatus =
        g_playgroundRuntime->timedOutFlag() ? GRIDLOCK_ERR_TIMEOUT : GRIDLOCK_ERR_EVAL_FAILED;
    g_playgroundRuntime.reset();
    return failStatus;
  }
  return GRIDLOCK_OK;
}

extern "C" GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* outDesc) {
  if (!host || !outDesc) return GRIDLOCK_ERR_INVALID_ARG;
  if (host->api_version != GRIDLOCK_PLUGIN_API_VERSION ||
      host->struct_size < static_cast<uint32_t>(sizeof(gridlock_host_api_t)) ||
      !host->core || !host->buf || !host->keymap || !host->autocmd) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }

  auto runtime = std::make_unique<gridlock::lua_host::LuaVmRuntime>(host);
  if (!runtime->initialize()) {
    // Keep the plugin active even if a user init.lua had a runtime error so `lua.reload_init` works.
    if (!runtime->state()) return GRIDLOCK_ERR_EVAL_FAILED;
  }

  outDesc->api_version = GRIDLOCK_PLUGIN_API_VERSION;
  outDesc->struct_size = static_cast<uint32_t>(sizeof(gridlock_plugin_descriptor_t));
  outDesc->reserved_flags = 0u;
  outDesc->plugin_id_utf8 = "org.gridlock.lua";
  outDesc->plugin_name_utf8 = "GridLock Lua / LuaJIT Scripting Host";
  outDesc->plugin_version_utf8 = "2.0.0";
  outDesc->description_utf8 =
      "Optional Tier-2 Lua/LuaJIT plugin host exposing gl.* APIs over ABI v2.0 with offline LuaRocks and sandboxing.";
  outDesc->plugin_ctx = runtime.release();
  outDesc->shutdown = &luaPluginShutdown;
  return GRIDLOCK_OK;
}
