/**
 * @file LuaBindingsCore.cpp
 * @brief Binds `gl.api` / `gl.core`, `gl.keymap`, and `gl.autocmd` onto GridLock's pure-C99 v2.0
 *        `gridlock_host_api_t` vtable, delegating buffer/marks/regs/diag bindings to
 *        `LuaBindingsBuffers.cpp`.
 */

#include "LuaBindingHelpers.hpp"
#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <atomic>
#include <string>

namespace gridlock::lua_host {

namespace {

GridLockLogLevel parseLogLevel(const char* s) {
  const std::string lo = toLowerCopy(s);
  if (lo == "debug") return GRIDLOCK_LOG_DEBUG;
  if (lo == "warn" || lo == "warning") return GRIDLOCK_LOG_WARN;
  if (lo == "error" || lo == "err") return GRIDLOCK_LOG_ERROR;
  return GRIDLOCK_LOG_INFO;
}

int32_t parseKeymapMode(lua_State* L, int idx) {
  if (lua_isnumber(L, idx)) return static_cast<int32_t>(lua_tointeger(L, idx));
  const std::string lo = toLowerCopy(luaL_optstring(L, idx, "global"));
  if (lo == "n" || lo == "normal") return GRIDLOCK_KEYMAP_MODE_NORMAL;
  if (lo == "i" || lo == "insert") return GRIDLOCK_KEYMAP_MODE_INSERT;
  if (lo == "v" || lo == "visual") return GRIDLOCK_KEYMAP_MODE_VISUAL;
  if (lo == "d" || lo == "debug") return GRIDLOCK_KEYMAP_MODE_DEBUG;
  return GRIDLOCK_KEYMAP_MODE_GLOBAL;
}

int32_t parseAutocmdEvent(lua_State* L, int idx) {
  if (lua_isnumber(L, idx)) return static_cast<int32_t>(lua_tointeger(L, idx));
  const std::string lo = toLowerCopy(luaL_checkstring(L, idx));
  if (lo == "bufreadpost") return GRIDLOCK_AUTOCMD_BUF_READ_POST;
  if (lo == "bufwritepre") return GRIDLOCK_AUTOCMD_BUF_WRITE_PRE;
  if (lo == "bufwritepost") return GRIDLOCK_AUTOCMD_BUF_WRITE_POST;
  if (lo == "cursormoved") return GRIDLOCK_AUTOCMD_CURSOR_MOVED;
  if (lo == "modechanged") return GRIDLOCK_AUTOCMD_MODE_CHANGED;
  if (lo == "buildfinished") return GRIDLOCK_AUTOCMD_BUILD_FINISHED;
  if (lo == "themechanged") return GRIDLOCK_AUTOCMD_THEME_CHANGED;
  if (lo == "debuglaunchpre") return GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE;
  if (lo == "debugsessionstart") return GRIDLOCK_AUTOCMD_DEBUG_SESSION_START;
  if (lo == "rankstopped") return GRIDLOCK_AUTOCMD_RANK_STOPPED;
  if (lo == "breakpointhit") return GRIDLOCK_AUTOCMD_BREAKPOINT_HIT;
  if (lo == "finalizedetected") return GRIDLOCK_AUTOCMD_FINALIZE_DETECTED;
  if (lo == "panefocuschanged") return GRIDLOCK_EVENT_PANE_FOCUS_CHANGED;
  return -1;
}

// --- C Trampolines ---

void GRIDLOCK_CALL trampolineDeferredFn(void* userData) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(userData);
    if (!cb.has_value()) return;
    lua_rawgeti(cb->state, LUA_REGISTRYINDEX, cb->luaFuncRef);
    (void)cb->runtime->runProtectedCall(0, 0, "gl.api.defer");
    LuaVmRuntime::releaseCallbackHandle(userData);
  } catch (...) {
    LuaVmRuntime::releaseCallbackHandle(userData);
  }
}

GridLockStatus GRIDLOCK_CALL trampolineCommandFn(void* pluginCtx,
                                                 const char* commandIdUtf8,
                                                 const char* argsUtf8) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(pluginCtx);
    if (!cb.has_value()) return GRIDLOCK_ERR_INVALID_ARG;
    lua_rawgeti(cb->state, LUA_REGISTRYINDEX, cb->luaFuncRef);
    lua_pushstring(cb->state, argsUtf8 ? argsUtf8 : "");
    lua_pushstring(cb->state, commandIdUtf8 ? commandIdUtf8 : "");
    const bool ok = cb->runtime->runProtectedCall(2, 0, commandIdUtf8 ? commandIdUtf8 : "lua.command");
    return ok ? GRIDLOCK_OK : (cb->runtime->timedOutFlag() ? GRIDLOCK_ERR_TIMEOUT : GRIDLOCK_ERR_EVAL_FAILED);
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

GridLockStatus GRIDLOCK_CALL trampolineAutocmdFn(void* pluginCtx,
                                                 const gridlock_autocmd_event_t* ev) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(pluginCtx);
    if (!cb.has_value() || !ev) return GRIDLOCK_ERR_INVALID_ARG;
    lua_State* L = cb->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);

    lua_newtable(L);
    lua_pushinteger(L, ev->event_kind);
    lua_setfield(L, -2, "event_kind");
    lua_pushinteger(L, static_cast<lua_Integer>(ev->buffer_id));
    lua_setfield(L, -2, "buffer_id");
    lua_pushstring(L, ev->file_or_uri_utf8 ? ev->file_or_uri_utf8 : "");
    lua_setfield(L, -2, "file");
    lua_pushinteger(L, static_cast<lua_Integer>(ev->line));
    lua_setfield(L, -2, "line");
    lua_pushinteger(L, static_cast<lua_Integer>(ev->col));
    lua_setfield(L, -2, "col");
    lua_pushinteger(L, ev->old_mode);
    lua_setfield(L, -2, "old_mode");
    lua_pushinteger(L, ev->new_mode);
    lua_setfield(L, -2, "new_mode");
    lua_pushinteger(L, ev->exit_code);
    lua_setfield(L, -2, "exit_code");
    lua_pushstring(L, ev->theme_id_utf8 ? ev->theme_id_utf8 : "");
    lua_setfield(L, -2, "theme_id");
    lua_pushboolean(L, ev->is_dark_theme ? 1 : 0);
    lua_setfield(L, -2, "is_dark_theme");
    lua_pushinteger(L, ev->rank_id);
    lua_setfield(L, -2, "rank_id");
    lua_pushinteger(L, ev->rank_count);
    lua_setfield(L, -2, "rank_count");
    lua_pushstring(L, ev->reason_utf8 ? ev->reason_utf8 : "");
    lua_setfield(L, -2, "reason");
    lua_pushboolean(L, (ev->veto && *ev->veto) ? 1 : 0);
    lua_setfield(L, -2, "veto");
    lua_pushinteger(L, static_cast<lua_Integer>(ev->pane_id));
    lua_setfield(L, -2, "pane_id");

    const int evTableRef = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_rawgeti(L, LUA_REGISTRYINDEX, evTableRef);
    const bool ok = cb->runtime->runProtectedCall(1, 1, "gl.autocmd");
    if (cb->runtime->isStateActive(L, cb->generation)) {
      if (ok) {
        if (ev->veto) {
          if (lua_isboolean(L, -1) && lua_toboolean(L, -1) != 0) *ev->veto = true;
          lua_rawgeti(L, LUA_REGISTRYINDEX, evTableRef);
          lua_getfield(L, -1, "veto");
          if (lua_toboolean(L, -1) != 0) *ev->veto = true;
          lua_pop(L, 2);
        }
        lua_pop(L, 1);
      }
      luaL_unref(L, LUA_REGISTRYINDEX, evTableRef);
    }
    return ok ? GRIDLOCK_OK : (cb->runtime->timedOutFlag() ? GRIDLOCK_ERR_TIMEOUT : GRIDLOCK_ERR_EVAL_FAILED);
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

// --- gl.api ---

int l_api_log(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt) return 0;
  if (lua_gettop(L) == 1) {
    rt->log(GRIDLOCK_LOG_INFO, luaL_checkstring(L, 1));
  } else {
    const char* lvl = luaL_checkstring(L, 1);
    const char* msg = luaL_checkstring(L, 2);
    rt->log(parseLogLevel(lvl), msg);
  }
  return 0;
}

int l_api_config_dir(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  const std::string s = rt ? rt->queryHostDir(rt->host()->core->get_config_dir) : std::string();
  lua_pushlstring(L, s.data(), s.size());
  return 1;
}

int l_api_data_dir(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  const std::string s = rt ? rt->queryHostDir(rt->host()->core->get_data_dir) : std::string();
  lua_pushlstring(L, s.data(), s.size());
  return 1;
}

int l_api_workspace_root(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  const std::string s = rt ? rt->queryHostDir(rt->host()->core->get_workspace_root) : std::string();
  lua_pushlstring(L, s.data(), s.size());
  return 1;
}

int l_api_is_workspace_trusted(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  lua_pushboolean(L, (rt && rt->isWorkspaceTrusted()) ? 1 : 0);
  return 1;
}

int l_api_defer(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->core || !rt->host()->core->defer_fn) return 0;
  uint32_t delayMs = 0u;
  int fnIdx = 2;
  if (lua_isfunction(L, 1)) {
    fnIdx = 1;
    delayMs = static_cast<uint32_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 2, 0)));
  } else {
    delayMs = static_cast<uint32_t>(std::max<lua_Integer>(0, luaL_checkinteger(L, 1)));
    luaL_checktype(L, 2, LUA_TFUNCTION);
  }
  void* slot = rt->retainCallback(fnIdx);
  const GridLockStatus st = rt->host()->core->defer_fn(rt->host()->host_ctx, delayMs, &trampolineDeferredFn, slot);
  if (st != GRIDLOCK_OK) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

// --- gl.keymap ---

GridLockStatus GRIDLOCK_CALL trampolineMenuSeparatorFn(void*,
                                                       const char*,
                                                       const char*) noexcept {
  return GRIDLOCK_OK;
}

bool registerLuaMenuSeparator(LuaVmRuntime* rt, const std::string& menuPath) {
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->register_command) return false;
  static std::atomic<uint64_t> s_sepSeq{1u};
  const std::string sepId = "lua.menu_sep_" + std::to_string(s_sepSeq.fetch_add(1u, std::memory_order_relaxed));
  const std::string encodedDesc = "__gl_menu__:" + menuPath;
  gridlock_command_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.command_id_utf8 = sepId.c_str();
  desc.title_utf8 = "__gridlock_menu_separator__";
  desc.description_utf8 = encodedDesc.c_str();
  desc.callback = &trampolineMenuSeparatorFn;
  desc.plugin_ctx = nullptr;
  const GridLockStatus st = rt->host()->keymap->register_command(rt->host()->host_ctx, &desc);
  if (st == GRIDLOCK_OK) {
    rt->trackCommand(sepId);
    return true;
  }
  return false;
}

int l_keymap_add_menu_separator(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt) return 0;
  std::string menuPath;
  if (lua_isstring(L, 1)) {
    menuPath = lua_tostring(L, 1);
  } else if (lua_istable(L, 1)) {
    if (!optFieldString(L, 1, "menu", menuPath)) {
      (void)optFieldString(L, 1, "menu_path", menuPath);
    }
  }
  lua_pushboolean(L, registerLuaMenuSeparator(rt, menuPath) ? 1 : 0);
  return 1;
}

int l_keymap_register_command(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->register_command) return 0;
  if (lua_istable(L, 1)) {
    std::string typeStr;
    const bool isSep = optFieldBool(L, 1, "separator", false) ||
                       (optFieldString(L, 1, "type", typeStr) && toLowerCopy(typeStr.c_str()) == "separator");
    if (isSep) {
      std::string menuPath;
      if (!optFieldString(L, 1, "menu", menuPath)) {
        (void)optFieldString(L, 1, "menu_path", menuPath);
      }
      lua_pushboolean(L, registerLuaMenuSeparator(rt, menuPath) ? 1 : 0);
      return 1;
    }
  }
  const char* cmdId = luaL_checkstring(L, 1);
  const char* title = luaL_checkstring(L, 2);
  luaL_checktype(L, 3, LUA_TFUNCTION);
  const char* descText = luaL_optstring(L, 4, "");
  uint32_t faIcon = 0u;
  std::string menuPath;
  if (lua_isnumber(L, 5)) {
    faIcon = static_cast<uint32_t>(std::max<lua_Integer>(0, lua_tointeger(L, 5)));
  } else if (lua_istable(L, 5)) {
    faIcon = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 5, "fa_icon", 0)));
    if (!optFieldString(L, 5, "menu", menuPath)) {
      (void)optFieldString(L, 5, "menu_path", menuPath);
    }
  }

  std::string encodedDesc = descText ? descText : "";
  if (!menuPath.empty()) {
    encodedDesc = "__gl_menu__:" + menuPath + "\n" + encodedDesc;
  }

  void* slot = rt->retainCallback(3, cmdId);
  gridlock_command_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.fa_icon_code = faIcon;
  desc.command_id_utf8 = cmdId;
  desc.title_utf8 = title;
  desc.description_utf8 = encodedDesc.c_str();
  desc.callback = &trampolineCommandFn;
  desc.plugin_ctx = slot;
  const GridLockStatus st = rt->host()->keymap->register_command(rt->host()->host_ctx, &desc);
  if (st == GRIDLOCK_OK) rt->trackCommand(cmdId);
  else rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_keymap_set(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->set_keymap) return 0;
  const int32_t mode = parseKeymapMode(L, 1);
  const char* lhs = luaL_checkstring(L, 2);
  const bool arg3IsFn = lua_isfunction(L, 3) != 0;
  const char* arg3Cmd = arg3IsFn ? nullptr : luaL_checkstring(L, 3);

  std::string cmdId;
  bool createdSyntheticCmd = false;
  void* syntheticSlot = nullptr;
  if (arg3IsFn) {
    if (!rt->host()->keymap->register_command) {
      lua_pushboolean(L, 0);
      return 1;
    }
    cmdId = rt->nextSyntheticCommandId();
    syntheticSlot = rt->retainCallback(3, cmdId);
    gridlock_command_desc_t cdesc = {};
    cdesc.struct_size = static_cast<uint32_t>(sizeof(cdesc));
    cdesc.command_id_utf8 = cmdId.c_str();
    cdesc.title_utf8 = lhs;
    cdesc.callback = &trampolineCommandFn;
    cdesc.plugin_ctx = syntheticSlot;
    if (rt->host()->keymap->register_command(rt->host()->host_ctx, &cdesc) != GRIDLOCK_OK) {
      rt->releaseCallbackSlot(syntheticSlot);
      lua_pushboolean(L, 0);
      return 1;
    }
    createdSyntheticCmd = true;
  } else {
    cmdId = arg3Cmd ? arg3Cmd : "";
  }

  std::string argsStr, descStr;
  gridlock_keymap_desc_t kdesc = {};
  kdesc.struct_size = static_cast<uint32_t>(sizeof(kdesc));
  kdesc.mode = mode;
  kdesc.lhs_utf8 = lhs;
  kdesc.command_id_utf8 = cmdId.c_str();
  if (lua_istable(L, 4)) {
    kdesc.args_utf8 = optFieldString(L, 4, "args", argsStr);
    kdesc.desc_utf8 = optFieldString(L, 4, "desc", descStr);
    kdesc.buffer_id = static_cast<uint64_t>(std::max<lua_Integer>(0, optFieldInt(L, 4, "buffer", 0)));
    kdesc.silent = optFieldBool(L, 4, "silent", false);
    kdesc.nowait = optFieldBool(L, 4, "nowait", false);
  }
  const GridLockStatus st = rt->host()->keymap->set_keymap(rt->host()->host_ctx, &kdesc);
  if (st == GRIDLOCK_OK) {
    if (createdSyntheticCmd) rt->trackCommand(cmdId);
    rt->trackKeymap(mode, lhs, kdesc.buffer_id);
  } else if (createdSyntheticCmd) {
    if (rt->host()->keymap->unregister_command) {
      (void)rt->host()->keymap->unregister_command(rt->host()->host_ctx, cmdId.c_str());
    }
    rt->releaseCallbackSlot(syntheticSlot);
  }
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_keymap_del(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->del_keymap) return 0;
  const int32_t mode = parseKeymapMode(L, 1);
  const char* lhs = luaL_checkstring(L, 2);
  const auto bufId = static_cast<uint64_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 3, 0)));
  lua_pushboolean(L, rt->host()->keymap->del_keymap(rt->host()->host_ctx, mode, lhs, bufId) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_keymap_register_group(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->register_chord_group) return 0;
  const char* prefix = luaL_checkstring(L, 1);
  const char* label = luaL_checkstring(L, 2);
  int32_t mode = GRIDLOCK_KEYMAP_MODE_NORMAL;
  if (!lua_isnoneornil(L, 3)) {
    mode = parseKeymapMode(L, 3);
  }
  const GridLockStatus st =
      rt->host()->keymap->register_chord_group(rt->host()->host_ctx, mode, prefix, label);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_keymap_bind_snippet(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->set_snippet_keymap) return 0;
  const int32_t mode = parseKeymapMode(L, 1);
  const char* lhs = luaL_checkstring(L, 2);
  const char* snipPfx = luaL_checkstring(L, 3);
  const char* desc = luaL_optstring(L, 4, "");
  const GridLockStatus st =
      rt->host()->keymap->set_snippet_keymap(rt->host()->host_ctx, mode, lhs, snipPfx, desc);
  if (st == GRIDLOCK_OK) rt->trackKeymap(mode, lhs, 0u);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

// --- gl.autocmd ---

int l_autocmd_create(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->autocmd || !rt->host()->autocmd->subscribe) return 0;
  const int32_t evKind = parseAutocmdEvent(L, 1);
  if (evKind < 0) return luaL_error(L, "Unknown GridLock autocmd event name");
  const bool arg2IsFn = lua_isfunction(L, 2) != 0;
  if (!arg2IsFn) {
    luaL_checktype(L, 2, LUA_TTABLE);
    lua_getfield(L, 2, "callback");
    if (!lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      return luaL_error(L, "gl.autocmd.create requires a 'callback' function");
    }
    lua_pop(L, 1);
  }

  std::string patStr = "*";
  std::string grpStr;
  int32_t priority = 0;
  bool once = false;
  void* slot = nullptr;
  if (arg2IsFn) {
    slot = rt->retainCallback(2);
  } else {
    if (const char* p = optFieldString(L, 2, "pattern", patStr); !p) patStr = "*";
    (void)optFieldString(L, 2, "group", grpStr);
    priority = static_cast<int32_t>(optFieldInt(L, 2, "priority", 0));
    once = optFieldBool(L, 2, "once", false);
    lua_getfield(L, 2, "callback");
    slot = rt->retainCallback(-1);
    lua_pop(L, 1);
  }

  gridlock_autocmd_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.event_kind = evKind;
  desc.priority = priority;
  desc.pattern_utf8 = patStr.c_str();
  desc.group_utf8 = grpStr.empty() ? nullptr : grpStr.c_str();
  desc.once = once;
  desc.callback = &trampolineAutocmdFn;
  desc.plugin_ctx = slot;

  uint64_t hookId = 0u;
  const GridLockStatus st = rt->host()->autocmd->subscribe(rt->host()->host_ctx, &desc, &hookId);
  if (st != GRIDLOCK_OK) {
    rt->releaseCallbackSlot(slot);
    lua_pushnil(L);
    return 1;
  }
  rt->trackAutocmd(hookId);
  lua_pushinteger(L, static_cast<lua_Integer>(hookId));
  return 1;
}

int l_autocmd_delete(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->autocmd || !rt->host()->autocmd->unsubscribe) return 0;
  const auto hid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->autocmd->unsubscribe(rt->host()->host_ctx, hid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

}  // namespace

void registerLuaCoreBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx) {
  static constexpr luaL_Reg kApiFuncs[] = {
      {"log", &l_api_log},
      {"config_dir", &l_api_config_dir},
      {"data_dir", &l_api_data_dir},
      {"workspace_root", &l_api_workspace_root},
      {"is_workspace_trusted", &l_api_is_workspace_trusted},
      {"defer", &l_api_defer},
      {"defer_fn", &l_api_defer},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kApiFuncs, 0);
  lua_pushstring(L, luaAbiVersionString());
  lua_setfield(L, -2, "abi_version");
  lua_pushvalue(L, -1);
  lua_setfield(L, glTableIdx, "core");
  lua_setfield(L, glTableIdx, "api");

  static constexpr luaL_Reg kKeymapFuncs[] = {
      {"register_command", &l_keymap_register_command},
      {"add_menu_separator", &l_keymap_add_menu_separator},
      {"set", &l_keymap_set},
      {"del", &l_keymap_del},
      {"register_group", &l_keymap_register_group},
      {"bind_snippet", &l_keymap_bind_snippet},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kKeymapFuncs, 0);
  lua_setfield(L, glTableIdx, "keymap");

  static constexpr luaL_Reg kAutocmdFuncs[] = {
      {"create", &l_autocmd_create},
      {"on", &l_autocmd_create},
      {"delete", &l_autocmd_delete},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kAutocmdFuncs, 0);
  lua_setfield(L, glTableIdx, "autocmd");

  registerLuaBufferBindings(L, rt, glTableIdx);
}

}  // namespace gridlock::lua_host
