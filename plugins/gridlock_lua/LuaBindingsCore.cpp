/**
 * @file LuaBindingsCore.cpp
 * @brief Binds `gl.api`, `gl.buf`, `gl.keymap`, `gl.autocmd`, `gl.marks`, `gl.regs`, and `gl.diag`
 *        onto GridLock's pure-C99 v2.0 `gridlock_host_api_t` vtable.
 */

#include "LuaBindingHelpers.hpp"
#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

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

int32_t parseDiagSeverity(lua_State* L, int tableIdx) {
  lua_getfield(L, tableIdx, "severity");
  int32_t sev = GRIDLOCK_DIAG_WARNING;
  if (lua_isnumber(L, -1)) {
    sev = static_cast<int32_t>(lua_tointeger(L, -1));
  } else if (lua_isstring(L, -1)) {
    const std::string lo = toLowerCopy(lua_tostring(L, -1));
    if (lo == "hint") sev = GRIDLOCK_DIAG_HINT;
    else if (lo == "info") sev = GRIDLOCK_DIAG_INFO;
    else if (lo == "error" || lo == "err") sev = GRIDLOCK_DIAG_ERROR;
    else sev = GRIDLOCK_DIAG_WARNING;
  }
  lua_pop(L, 1);
  return sev;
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

// --- gl.buf ---

int l_buf_open_buffer(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->open_virtual) return 0;
  const char* uri = luaL_checkstring(L, 1);
  const char* title = luaL_optstring(L, 2, uri);
  uint32_t flags = GRIDLOCK_BUF_FLAG_FOCUS_TAB;
  if (lua_istable(L, 3)) {
    flags = GRIDLOCK_BUF_FLAG_NONE;
    if (optFieldBool(L, 3, "readonly", false)) flags |= GRIDLOCK_BUF_FLAG_READONLY;
    if (optFieldBool(L, 3, "scratch", false)) flags |= GRIDLOCK_BUF_FLAG_SCRATCH;
    if (optFieldBool(L, 3, "focus", true)) flags |= GRIDLOCK_BUF_FLAG_FOCUS_TAB;
  } else if (lua_isnumber(L, 3)) {
    flags = static_cast<uint32_t>(lua_tointeger(L, 3));
  }
  gridlock_buf_id_t bid = GRIDLOCK_INVALID_BUF_ID;
  if (rt->host()->buf->open_virtual(rt->host()->host_ctx, uri, title, flags, &bid) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  rt->trackBuffer(bid);
  lua_pushinteger(L, static_cast<lua_Integer>(bid));
  return 1;
}

int l_buf_close_buffer(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->close_buffer) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->buf->close_buffer(rt->host()->host_ctx, bid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_active(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->get_active_buffer) return 0;
  gridlock_buf_id_t bid = GRIDLOCK_INVALID_BUF_ID;
  (void)rt->host()->buf->get_active_buffer(rt->host()->host_ctx, &bid);
  lua_pushinteger(L, static_cast<lua_Integer>(bid));
  return 1;
}

int l_buf_line_count(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->get_line_count) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  uint32_t count = 0u;
  if (rt->host()->buf->get_line_count(rt->host()->host_ctx, bid, &count) != GRIDLOCK_OK) {
    lua_pushinteger(L, 0);
    return 1;
  }
  lua_pushinteger(L, static_cast<lua_Integer>(count));
  return 1;
}

int l_buf_get_lines(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->get_lines) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto startLine = static_cast<int32_t>(luaL_optinteger(L, 2, 0));
  const auto endLine = static_cast<int32_t>(luaL_optinteger(L, 3, -1));
  size_t need = 0u;
  std::string text(4096u, '\0');
  GridLockStatus st = rt->host()->buf->get_lines(rt->host()->host_ctx, bid, startLine, endLine,
                                                 text.data(), text.size(), &need);
  if (st == GRIDLOCK_ERR_BUFFER_TOO_SMALL && need > 0u) {
    text.resize(need + 1u);
    st = rt->host()->buf->get_lines(rt->host()->host_ctx, bid, startLine, endLine,
                                    text.data(), text.size(), &need);
  }
  if (st != GRIDLOCK_OK) {
    lua_newtable(L);
    return 1;
  }
  text.resize(need);
  lua_newtable(L);
  int idx = 1;
  size_t pos = 0u;
  while (pos <= text.size()) {
    const size_t nl = text.find('\n', pos);
    const std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    lua_pushlstring(L, line.data(), line.size());
    lua_rawseti(L, -2, idx++);
    if (nl == std::string::npos) break;
    pos = nl + 1u;
  }
  return 1;
}

int l_buf_set_lines(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->set_lines) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto startLine = static_cast<int32_t>(luaL_checkinteger(L, 2));
  const auto endLine = static_cast<int32_t>(luaL_checkinteger(L, 3));
  luaL_checktype(L, 4, LUA_TTABLE);
  const size_t n = glLuaRawLen(L, 4);
  std::vector<std::string> owned;
  std::vector<const char*> ptrs;
  owned.reserve(n);
  ptrs.reserve(n);
  for (size_t i = 1u; i <= n; ++i) {
    lua_rawgeti(L, 4, static_cast<int>(i));
    size_t len = 0u;
    const char* s = lua_tolstring(L, -1, &len);
    owned.emplace_back(s ? s : "", s ? len : 0u);
    lua_pop(L, 1);
  }
  for (const auto& s : owned) ptrs.push_back(s.c_str());
  const GridLockStatus st = rt->host()->buf->set_lines(rt->host()->host_ctx, bid, startLine, endLine,
                                                       ptrs.empty() ? nullptr : ptrs.data(), ptrs.size());
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_get_cursor(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->get_cursor) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  uint32_t line = 1u, col = 0u;
  (void)rt->host()->buf->get_cursor(rt->host()->host_ctx, bid, &line, &col);
  lua_pushinteger(L, static_cast<lua_Integer>(line));
  lua_pushinteger(L, static_cast<lua_Integer>(col));
  return 2;
}

int l_buf_set_cursor(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->set_cursor) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto line = static_cast<uint32_t>(std::max<lua_Integer>(1, luaL_checkinteger(L, 2)));
  const auto col = static_cast<uint32_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 3, 0)));
  lua_pushboolean(L, rt->host()->buf->set_cursor(rt->host()->host_ctx, bid, line, col) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_create_namespace(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->create_namespace) return 0;
  const char* name = luaL_checkstring(L, 1);
  uint32_t nsId = 0u;
  if (rt->host()->buf->create_namespace(rt->host()->host_ctx, name, &nsId) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  lua_pushinteger(L, static_cast<lua_Integer>(nsId));
  return 1;
}

int l_buf_set_extmark(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->set_extmark) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto nsId = static_cast<uint32_t>(luaL_checkinteger(L, 2));
  luaL_checktype(L, 3, LUA_TTABLE);
  std::string signText, signHl, virtText, virtHl, lineHl, posStr;
  gridlock_extmark_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.id = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 3, "id", 0)));
  desc.line = static_cast<uint32_t>(std::max<lua_Integer>(1, optFieldInt(L, 3, "line", 1)));
  desc.col = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 3, "col", 0)));
  desc.sign_text_utf8 = optFieldString(L, 3, "sign_text", signText);
  desc.sign_hl_token_utf8 = optFieldString(L, 3, "sign_hl", signHl);
  desc.virt_text_utf8 = optFieldString(L, 3, "virt_text", virtText);
  desc.virt_text_hl_token_utf8 = optFieldString(L, 3, "virt_text_hl", virtHl);
  desc.line_hl_token_utf8 = optFieldString(L, 3, "line_hl", lineHl);
  const char* posRaw = optFieldString(L, 3, "virt_text_pos", posStr);
  desc.virt_text_pos = (posRaw && toLowerCopy(posRaw) == "overlay") ? GRIDLOCK_VIRT_TEXT_OVERLAY
                                                                     : GRIDLOCK_VIRT_TEXT_EOL;
  uint32_t outId = 0u;
  if (rt->host()->buf->set_extmark(rt->host()->host_ctx, bid, nsId, &desc, &outId) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  (void)applyLuaVirtLinesOpt(L, rt, bid, nsId, outId, 3);
  lua_pushinteger(L, static_cast<lua_Integer>(outId));
  return 1;
}

int l_buf_clear_namespace(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->clear_namespace) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto nsId = static_cast<uint32_t>(luaL_checkinteger(L, 2));
  lua_pushboolean(L, rt->host()->buf->clear_namespace(rt->host()->host_ctx, bid, nsId) == GRIDLOCK_OK ? 1 : 0);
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

// --- gl.regs, gl.diag ---

int l_regs_get(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->marks_regs || !rt->host()->marks_regs->get_register) return 0;
  const char* r = luaL_checkstring(L, 1);
  std::string buf(512u, '\0');
  size_t len = 0u;
  GridLockStatus st = rt->host()->marks_regs->get_register(rt->host()->host_ctx, r[0], buf.data(), buf.size(), &len);
  if (st == GRIDLOCK_ERR_BUFFER_TOO_SMALL && len > 0u) {
    buf.resize(len + 1u);
    st = rt->host()->marks_regs->get_register(rt->host()->host_ctx, r[0], buf.data(), buf.size(), &len);
  }
  if (st != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  lua_pushlstring(L, buf.data(), len);
  return 1;
}

int l_regs_set(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->marks_regs || !rt->host()->marks_regs->set_register) return 0;
  const char* r = luaL_checkstring(L, 1);
  const char* val = luaL_checkstring(L, 2);
  lua_pushboolean(L, rt->host()->marks_regs->set_register(rt->host()->host_ctx, r[0], val) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_diag_set(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->diag || !rt->host()->diag->set_diagnostics) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_checkinteger(L, 1));
  const auto nsId = static_cast<uint32_t>(luaL_checkinteger(L, 2));
  luaL_checktype(L, 3, LUA_TTABLE);
  const size_t n = glLuaRawLen(L, 3);
  std::vector<std::string> codes(n), msgs(n);
  std::vector<gridlock_diagnostic_item_t> items(n);
  for (size_t i = 0u; i < n; ++i) {
    lua_rawgeti(L, 3, static_cast<int>(i + 1u));
    if (lua_istable(L, -1)) {
      const int idx = lua_gettop(L);
      items[i].struct_size = static_cast<uint32_t>(sizeof(gridlock_diagnostic_item_t));
      items[i].line = static_cast<uint32_t>(std::max<lua_Integer>(1, optFieldInt(L, idx, "line", 1)));
      items[i].col = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, idx, "col", 0)));
      items[i].end_col = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, idx, "end_col", 0)));
      items[i].severity = parseDiagSeverity(L, idx);
      items[i].code_utf8 = optFieldString(L, idx, "code", codes[i]);
      items[i].message_utf8 = optFieldString(L, idx, "message", msgs[i]);
    }
    lua_pop(L, 1);
  }
  const GridLockStatus st = rt->host()->diag->set_diagnostics(
      rt->host()->host_ctx, bid, nsId, items.empty() ? nullptr : items.data(), items.size());
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_diag_clear(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->diag || !rt->host()->diag->clear_diagnostics) return 0;
  const auto bid = static_cast<gridlock_buf_id_t>(luaL_optinteger(L, 1, 0));
  const auto nsId = static_cast<uint32_t>(luaL_optinteger(L, 2, 0));
  lua_pushboolean(L, rt->host()->diag->clear_diagnostics(rt->host()->host_ctx, bid, nsId) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_set_fold(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->set_fold_state) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto startLine = static_cast<uint64_t>(luaL_checkinteger(L, 2));
  const auto endLine = static_cast<uint64_t>(luaL_checkinteger(L, 3));
  const bool folded = lua_isnoneornil(L, 4) ? true : (lua_toboolean(L, 4) != 0);
  lua_pushboolean(L, rt->host()->buf->set_fold_state(rt->host()->host_ctx, bid, startLine, endLine, folded) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_toggle_fold(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->toggle_fold_at) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto line = static_cast<uint64_t>(luaL_checkinteger(L, 2));
  lua_pushboolean(L, rt->host()->buf->toggle_fold_at(rt->host()->host_ctx, bid, line) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_add_inlay_hint(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->add_inlay_hint) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  luaL_checktype(L, 2, LUA_TTABLE);
  std::string label, tooltip, kindStr;
  const char* labelPtr = optFieldString(L, 2, "label", label);
  if (!labelPtr || labelPtr[0] == '\0') return luaL_error(L, "gl.buf.add_inlay_hint requires 'label'");
  gridlock_inlay_hint_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.line_one_based = static_cast<uint64_t>(std::max<lua_Integer>(1, optFieldInt(L, 2, "line", 1)));
  desc.column_zero_based = static_cast<uint64_t>(std::max<lua_Integer>(0, optFieldInt(L, 2, "col", optFieldInt(L, 2, "column", 0))));
  desc.label_utf8 = labelPtr;
  desc.tooltip_utf8 = optFieldString(L, 2, "tooltip", tooltip);
  desc.padding_left = optFieldBool(L, 2, "padding_left", false) ? 1u : 0u;
  desc.padding_right = optFieldBool(L, 2, "padding_right", false) ? 1u : 0u;
  lua_getfield(L, 2, "kind");
  if (lua_isnumber(L, -1)) {
    desc.kind = static_cast<uint32_t>(lua_tointeger(L, -1));
  } else if (lua_isstring(L, -1)) {
    const std::string lo = toLowerCopy(lua_tostring(L, -1));
    desc.kind = (lo == "parameter" || lo == "param") ? GRIDLOCK_INLAY_HINT_PARAMETER : GRIDLOCK_INLAY_HINT_TYPE;
  } else {
    desc.kind = GRIDLOCK_INLAY_HINT_TYPE;
  }
  lua_pop(L, 1);
  const uint64_t hid = rt->host()->buf->add_inlay_hint(rt->host()->host_ctx, bid, &desc);
  if (hid == 0u) lua_pushnil(L);
  else lua_pushinteger(L, static_cast<lua_Integer>(hid));
  return 1;
}

int l_buf_clear_inlay_hints(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->clear_inlay_hints) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto hid = static_cast<uint64_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 2, 0)));
  lua_pushboolean(L, rt->host()->buf->clear_inlay_hints(rt->host()->host_ctx, bid, hid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_insert_snippet(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->insert_snippet) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto line = static_cast<uint64_t>(luaL_checkinteger(L, 2));
  const auto col = static_cast<uint64_t>(luaL_checkinteger(L, 3));
  const char* snippet = luaL_checkstring(L, 4);
  lua_pushboolean(L, rt->host()->buf->insert_snippet(rt->host()->host_ctx, bid, line, col, snippet) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_buf_format(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->buf || !rt->host()->buf->format_buffer) return 0;
  const auto bid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  const auto startLine = static_cast<uint64_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 2, 0)));
  const auto endLine = static_cast<uint64_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 3, 0)));
  lua_pushboolean(L, rt->host()->buf->format_buffer(rt->host()->host_ctx, bid, startLine, endLine) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

}  // namespace

void registerLuaCoreBindings(lua_State* L, LuaVmRuntime* /*rt*/, int glTableIdx) {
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

  static constexpr luaL_Reg kBufFuncs[] = {
      {"open_buffer", &l_buf_open_buffer},
      {"open_virtual", &l_buf_open_buffer},
      {"close_buffer", &l_buf_close_buffer},
      {"active", &l_buf_active},
      {"line_count", &l_buf_line_count},
      {"get_lines", &l_buf_get_lines},
      {"set_lines", &l_buf_set_lines},
      {"get_cursor", &l_buf_get_cursor},
      {"set_cursor", &l_buf_set_cursor},
      {"create_namespace", &l_buf_create_namespace},
      {"set_extmark", &l_buf_set_extmark},
      {"clear_namespace", &l_buf_clear_namespace},
      {"set_fold", &l_buf_set_fold},
      {"toggle_fold", &l_buf_toggle_fold},
      {"add_inlay_hint", &l_buf_add_inlay_hint},
      {"clear_inlay_hints", &l_buf_clear_inlay_hints},
      {"insert_snippet", &l_buf_insert_snippet},
      {"format", &l_buf_format},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kBufFuncs, 0);
  lua_setfield(L, glTableIdx, "buf");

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

  registerLuaMarksBindings(L, glTableIdx);

  static constexpr luaL_Reg kRegsFuncs[] = {
      {"get", &l_regs_get},
      {"set", &l_regs_set},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kRegsFuncs, 0);
  lua_setfield(L, glTableIdx, "regs");

  static constexpr luaL_Reg kDiagFuncs[] = {
      {"set", &l_diag_set},
      {"clear", &l_diag_clear},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kDiagFuncs, 0);
  lua_setfield(L, glTableIdx, "diag");
}

}  // namespace gridlock::lua_host
