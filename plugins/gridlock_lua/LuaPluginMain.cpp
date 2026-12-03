/**
 * @file LuaPluginMain.cpp
 * @brief C99 ABI v2.0 entrypoint (`gridlock_plugin_init`) for the optional Tier-2
 *        Lua / LuaJIT plugin host (`libgridlock_lua.so`).
 */

#include "LuaVmRuntime.hpp"

#include <memory>

namespace {

void GRIDLOCK_CALL luaPluginShutdown(void* pluginCtx, const gridlock_host_api_t* /*host*/) {
  auto* runtime = static_cast<gridlock::lua_host::LuaVmRuntime*>(pluginCtx);
  delete runtime;
}

}  // namespace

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
