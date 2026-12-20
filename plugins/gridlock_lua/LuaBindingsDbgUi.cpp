/**
 * @file LuaBindingsDbgUi.cpp
 * @brief Binds `gl.dbg` (`gl.mpi` alias) and `gl.ui` onto GridLock's pure-C99 v2.0
 *        `gridlock_dbg_api_t` and `gridlock_ui_api_t` vtables.
 */

#include "LuaBindingHelpers.hpp"
#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <string>
#include <vector>

namespace gridlock::lua_host {

namespace {

std::string sanitizePanelKey(const char* rawTitle) {
  std::string out = "lua.panel.";
  if (!rawTitle || rawTitle[0] == '\0') return out + "default";
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(rawTitle); *p; ++p) {
    if (std::isalnum(*p)) out.push_back(static_cast<char>(std::tolower(*p)));
    else if (out.back() != '_') out.push_back('_');
  }
  return out;
}

GridLockBadgeSeverity parseBadgeSeverity(const char* s) {
  const std::string lo = toLowerCopy(s);
  if (lo == "success" || lo == "ok") return GRIDLOCK_BADGE_SUCCESS;
  if (lo == "warning" || lo == "warn") return GRIDLOCK_BADGE_WARNING;
  if (lo == "error" || lo == "err") return GRIDLOCK_BADGE_ERROR;
  return GRIDLOCK_BADGE_INFO;
}

GridLockPanelKind parsePanelKind(const char* s) {
  const std::string lo = toLowerCopy(s);
  if (lo == "tree") return GRIDLOCK_PANEL_TREE;
  if (lo == "text") return GRIDLOCK_PANEL_TEXT;
  if (lo == "custom_buffer") return GRIDLOCK_PANEL_CUSTOM_BUFFER;
  if (lo == "canvas") return GRIDLOCK_PANEL_CANVAS;
  return GRIDLOCK_PANEL_TABLE;
}

GridLockPanelDockArea parseDockArea(const char* s) {
  const std::string lo = toLowerCopy(s);
  if (lo == "right") return GRIDLOCK_PANEL_DOCK_RIGHT;
  if (lo == "popup" || lo == "floating") return GRIDLOCK_PANEL_DOCK_POPUP;
  return GRIDLOCK_PANEL_DOCK_BOTTOM;
}

// --- C Trampolines ---

namespace {

std::string extractMiQuotedField(const std::string& raw, const char* keyWithEqQuote) {
  const std::string needle(keyWithEqQuote);
  const size_t pos = raw.find(needle);
  if (pos == std::string::npos) return {};
  std::string out;
  bool escaped = false;
  for (size_t i = pos + needle.size(); i < raw.size(); ++i) {
    const char c = raw[i];
    if (escaped) {
      if (c == 'n') out.push_back('\n');
      else if (c == 'r') out.push_back('\r');
      else if (c == 't') out.push_back('\t');
      else out.push_back(c);
      escaped = false;
    } else if (c == '\\') {
      escaped = true;
    } else if (c == '"') {
      break;
    } else {
      out.push_back(c);
    }
  }
  return out;
}

std::string extractMiBracketField(const std::string& raw, const char* keyWithEqBracket) {
  const std::string needle(keyWithEqBracket);
  const size_t pos = raw.find(needle);
  if (pos == std::string::npos) return {};
  int depth = 0;
  bool inQuotes = false;
  bool escaped = false;
  const size_t start = pos + needle.size() - 1u;
  for (size_t i = start; i < raw.size(); ++i) {
    const char c = raw[i];
    if (inQuotes) {
      if (escaped) escaped = false;
      else if (c == '\\') escaped = true;
      else if (c == '"') inQuotes = false;
      continue;
    }
    if (c == '"') inQuotes = true;
    else if (c == '[') ++depth;
    else if (c == ']') {
      --depth;
      if (depth == 0) return raw.substr(start, i - start + 1u);
    }
  }
  return {};
}

std::string stripLeadingMiToken(const std::string& raw) {
  size_t i = 0;
  while (i < raw.size() && raw[i] >= '0' && raw[i] <= '9') ++i;
  if (i > 0 && i < raw.size() && raw[i] == '^') return raw.substr(i);
  return raw;
}

const char* miStatusName(GridLockStatus st) noexcept {
  if (st == GRIDLOCK_OK) return "done";
  if (st == GRIDLOCK_ERR_TIMEOUT) return "timeout";
  if (st == GRIDLOCK_ERR_NOT_STOPPED) return "not_stopped";
  return "error";
}

}  // namespace

void GRIDLOCK_CALL trampolineMiReplyFn(void* userData,
                                       int32_t rank,
                                       GridLockStatus status,
                                       const char* miPayloadUtf8) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(userData);
    if (!cb.has_value()) return;
    lua_State* L = cb->state;
    const std::string raw = stripLeadingMiToken(miPayloadUtf8 ? std::string(miPayloadUtf8) : std::string());
    const std::string val = extractMiQuotedField(raw, "value=\"");
    const std::string mem = extractMiBracketField(raw, "memory=[");
    const std::string memBegin = !mem.empty() ? extractMiQuotedField(mem, "begin=\"") : std::string();
    const std::string memContents = !mem.empty() ? extractMiQuotedField(mem, "contents=\"") : std::string();

    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);
    lua_createtable(L, 0, 9);
    lua_pushboolean(L, status == GRIDLOCK_OK ? 1 : 0);
    lua_setfield(L, -2, "ok");
    lua_pushstring(L, miStatusName(status));
    lua_setfield(L, -2, "status");
    lua_pushinteger(L, status);
    lua_setfield(L, -2, "status_code");
    lua_pushinteger(L, rank);
    lua_setfield(L, -2, "rank");
    lua_pushlstring(L, raw.data(), raw.size());
    lua_setfield(L, -2, "raw");
    lua_pushlstring(L, val.data(), val.size());
    lua_setfield(L, -2, "value");
    if (!mem.empty()) {
      lua_pushlstring(L, mem.data(), mem.size());
      lua_setfield(L, -2, "memory");
      if (!memBegin.empty()) {
        lua_pushlstring(L, memBegin.data(), memBegin.size());
        lua_setfield(L, -2, "begin");
      }
      if (!memContents.empty()) {
        lua_pushlstring(L, memContents.data(), memContents.size());
        lua_setfield(L, -2, "contents");
      }
    }
    (void)cb->runtime->runProtectedCall(1, 0, "gl.dbg.send_mi_async");
    LuaVmRuntime::releaseCallbackHandle(userData);
  } catch (...) {
    LuaVmRuntime::releaseCallbackHandle(userData);
  }
}

GridLockStatus GRIDLOCK_CALL trampolineTypeVisualizerFn(void* pluginCtx,
                                                        const gridlock_host_api_t* /*host*/,
                                                        const gridlock_visualizer_input_t* input,
                                                        gridlock_visualizer_output_t* output) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(pluginCtx);
    if (!cb.has_value() || !input || !output) return GRIDLOCK_ERR_INVALID_ARG;
    lua_State* L = cb->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);

    lua_newtable(L);
    lua_pushinteger(L, input->rank);
    lua_setfield(L, -2, "rank");
    lua_pushstring(L, input->name_utf8 ? input->name_utf8 : "");
    lua_setfield(L, -2, "name");
    lua_pushstring(L, input->expression_utf8 ? input->expression_utf8 : "");
    lua_setfield(L, -2, "expression");
    lua_pushstring(L, input->type_utf8 ? input->type_utf8 : "");
    lua_setfield(L, -2, "type");
    lua_pushstring(L, input->raw_value_utf8 ? input->raw_value_utf8 : "");
    lua_setfield(L, -2, "value");
    lua_pushinteger(L, static_cast<lua_Integer>(input->address));
    lua_setfield(L, -2, "address");

    if (!cb->runtime->runProtectedCall(1, 1, "gl.dbg.type_visualizer")) {
      return cb->runtime->timedOutFlag() ? GRIDLOCK_ERR_TIMEOUT : GRIDLOCK_ERR_EVAL_FAILED;
    }
    if (!cb->runtime->isStateActive(L, cb->generation)) {
      return GRIDLOCK_OK;
    }

    if (lua_isstring(L, -1)) {
      if (output->set_summary) (void)output->set_summary(output->writer_ctx, lua_tostring(L, -1));
    } else if (lua_istable(L, -1)) {
      const int resIdx = lua_gettop(L);
      std::string summary;
      if (const char* s = optFieldString(L, resIdx, "summary", summary); s && output->set_summary) {
        (void)output->set_summary(output->writer_ctx, s);
      }
      lua_getfield(L, resIdx, "children");
      if (lua_istable(L, -1) && output->add_child) {
        const int chIdx = lua_gettop(L);
        const size_t n = glLuaRawLen(L, chIdx);
        for (size_t i = 1u; i <= n; ++i) {
          lua_rawgeti(L, chIdx, static_cast<int>(i));
          if (lua_istable(L, -1)) {
            const int cIdx = lua_gettop(L);
            std::string cname, cval, ctype;
            const char* ns = optFieldString(L, cIdx, "name", cname);
            const char* vs = optFieldString(L, cIdx, "value", cval);
            const char* ts = optFieldString(L, cIdx, "type", ctype);
            (void)output->add_child(output->writer_ctx, ns ? ns : "", vs ? vs : "", ts ? ts : "");
          }
          lua_pop(L, 1);
        }
      }
      lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

GridLockStatus GRIDLOCK_CALL trampolineStatusClickFn(void* pluginCtx,
                                                     const gridlock_host_api_t* /*host*/,
                                                     const char* itemIdUtf8) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(pluginCtx);
    if (!cb.has_value()) return GRIDLOCK_ERR_INVALID_ARG;
    lua_State* L = cb->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);
    lua_pushstring(L, itemIdUtf8 ? itemIdUtf8 : "");
    return cb->runtime->runProtectedCall(1, 0, "gl.ui.status_segment_click") ? GRIDLOCK_OK : GRIDLOCK_ERR_EVAL_FAILED;
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
}

void GRIDLOCK_CALL trampolinePromptReplyFn(void* userData,
                                           bool accepted,
                                           const char* valueUtf8) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(userData);
    if (!cb.has_value()) return;
    lua_State* L = cb->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);
    lua_pushboolean(L, accepted ? 1 : 0);
    lua_pushstring(L, valueUtf8 ? valueUtf8 : "");
    (void)cb->runtime->runProtectedCall(2, 0, "gl.ui.prompt_input");
    LuaVmRuntime::releaseCallbackHandle(userData);
  } catch (...) {
    LuaVmRuntime::releaseCallbackHandle(userData);
  }
}

// --- gl.dbg / gl.mpi ---

int l_dbg_active_rank(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  int32_t r = 0;
  if (rt && rt->host()->dbg && rt->host()->dbg->active_rank) {
    (void)rt->host()->dbg->active_rank(rt->host()->host_ctx, &r);
  }
  lua_pushinteger(L, r);
  return 1;
}

int l_dbg_rank_count(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  int32_t c = 0;
  if (rt && rt->host()->dbg && rt->host()->dbg->rank_count) {
    (void)rt->host()->dbg->rank_count(rt->host()->host_ctx, &c);
  }
  lua_pushinteger(L, c);
  return 1;
}

int l_dbg_rank_state(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->dbg || !rt->host()->dbg->rank_state) return 0;
  const auto rank = static_cast<int32_t>(luaL_checkinteger(L, 1));
  char buf[128]{};
  size_t len = 0u;
  if (rt->host()->dbg->rank_state(rt->host()->host_ctx, rank, buf, sizeof(buf), &len) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  lua_pushlstring(L, buf, len);
  return 1;
}

int l_dbg_send_mi_async(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->dbg || !rt->host()->dbg->send_mi_async) return 0;
  const auto rank = static_cast<int32_t>(luaL_checkinteger(L, 1));
  const char* cmd = luaL_checkstring(L, 2);
  void* slot = nullptr;
  gridlock_mi_reply_fn_t cb = nullptr;
  if (lua_isfunction(L, 3)) {
    slot = rt->retainCallback(3);
    cb = &trampolineMiReplyFn;
  }
  const GridLockStatus st = rt->host()->dbg->send_mi_async(rt->host()->host_ctx, rank, cmd, cb, slot);
  if (st != GRIDLOCK_OK && slot) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_dbg_read_register(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->dbg || !rt->host()->dbg->send_mi_async) return 0;
  const auto rank = static_cast<int32_t>(luaL_checkinteger(L, 1));
  size_t rawLen = 0u;
  const char* regRaw = luaL_checklstring(L, 2, &rawLen);
  if (!regRaw || rawLen == 0u) return luaL_error(L, "read_register requires a non-empty register name");
  const size_t startIdx = (regRaw[0] == '$') ? 1u : 0u;
  const size_t nameLen = rawLen - startIdx;
  if (nameLen == 0u || nameLen > 32u) return luaL_error(L, "read_register: invalid register name length");
  for (size_t i = startIdx; i < rawLen; ++i) {
    const unsigned char c = static_cast<unsigned char>(regRaw[i]);
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.')) {
      return luaL_error(L, "read_register: invalid character in register name");
    }
  }
  const std::string regName = (regRaw[0] == '$') ? std::string(regRaw, rawLen) : ("$" + std::string(regRaw, rawLen));
  const std::string cmd = "-data-evaluate-expression \"(unsigned long long)" + regName + "\"";
  void* slot = nullptr;
  gridlock_mi_reply_fn_t cb = nullptr;
  if (lua_isfunction(L, 3)) {
    slot = rt->retainCallback(3);
    cb = &trampolineMiReplyFn;
  }
  const GridLockStatus st = rt->host()->dbg->send_mi_async(rt->host()->host_ctx, rank, cmd.c_str(), cb, slot);
  if (st != GRIDLOCK_OK && slot) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_dbg_read_memory(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->dbg || !rt->host()->dbg->send_mi_async) return 0;
  const auto rank = static_cast<int32_t>(luaL_checkinteger(L, 1));
  const lua_Integer byteLenRaw = luaL_checkinteger(L, 3);
  if (byteLenRaw <= 0) return luaL_error(L, "read_memory requires valid address and positive length");
  char hexBuf[32]{};
  const char* addrPtr = nullptr;
  size_t addrLen = 0u;
  if (lua_type(L, 2) == LUA_TNUMBER) {
    const auto addrVal = static_cast<unsigned long long>(lua_tointeger(L, 2));
    const int n = std::snprintf(hexBuf, sizeof(hexBuf), "0x%llx", addrVal);
    addrPtr = hexBuf;
    addrLen = (n > 0) ? static_cast<size_t>(n) : 0u;
  } else {
    addrPtr = luaL_checklstring(L, 2, &addrLen);
    auto isValidAddrStr = [](const char* s, size_t len) -> bool {
      if (!s || len == 0u || len > 64u) return false;
      if (len >= 3u && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        if (len > 18u) return false;
        for (size_t i = 2u; i < len; ++i) {
          const unsigned char c = static_cast<unsigned char>(s[i]);
          if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
        }
        return true;
      }
      if (s[0] == '$' && len >= 2u && len <= 33u) {
        for (size_t i = 1u; i < len; ++i) {
          const unsigned char c = static_cast<unsigned char>(s[i]);
          if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
        }
        return true;
      }
      for (size_t i = 0u; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (!(c >= '0' && c <= '9')) return false;
      }
      return len <= 20u;
    };
    if (!isValidAddrStr(addrPtr, addrLen)) return luaL_error(L, "read_memory: invalid address expression");
  }
  if (!addrPtr || addrLen == 0u) return luaL_error(L, "read_memory requires valid address and positive length");
  const long long clampedLen = std::min<long long>(static_cast<long long>(byteLenRaw), 1048576LL);
  const std::string cmd = "-data-read-memory-bytes " + std::string(addrPtr, addrLen) + " " + std::to_string(clampedLen);
  void* slot = nullptr;
  gridlock_mi_reply_fn_t cb = nullptr;
  if (lua_isfunction(L, 4)) {
    slot = rt->retainCallback(4);
    cb = &trampolineMiReplyFn;
  }
  const GridLockStatus st = rt->host()->dbg->send_mi_async(rt->host()->host_ctx, rank, cmd.c_str(), cb, slot);
  if (st != GRIDLOCK_OK && slot) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_dbg_register_type_visualizer(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->dbg || !rt->host()->dbg->register_type_visualizer) return 0;
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_getfield(L, 1, "format");
  if (!lua_isfunction(L, -1)) {
    lua_pop(L, 1);
    return luaL_error(L, "register_type_visualizer requires a 'format' function");
  }
  lua_pop(L, 1);
  const char* errMsg = nullptr;
  GridLockStatus st = GRIDLOCK_ERR_INVALID_ARG;
  {
    std::string visId, regexStr;
    const char* idRaw = optFieldString(L, 1, "id", visId);
    const char* rxRaw = optFieldString(L, 1, "type_regex", regexStr);
    if (!idRaw || !rxRaw) {
      errMsg = "register_type_visualizer requires 'id' and 'type_regex'";
    } else {
      const auto prio = static_cast<int32_t>(optFieldInt(L, 1, "priority", 0));
      lua_getfield(L, 1, "format");
      void* slot = rt->retainCallback(-1, visId);
      lua_pop(L, 1);

      gridlock_type_visualizer_desc_t desc = {};
      desc.struct_size = static_cast<uint32_t>(sizeof(desc));
      desc.visualizer_id_utf8 = visId.c_str();
      desc.type_regex_utf8 = regexStr.c_str();
      desc.priority = prio;
      desc.format_fn = &trampolineTypeVisualizerFn;
      desc.plugin_ctx = slot;

      st = rt->host()->dbg->register_type_visualizer(rt->host()->host_ctx, &desc);
      if (st == GRIDLOCK_OK) rt->trackVisualizer(visId);
      else rt->releaseCallbackSlot(slot);
    }
  }
  if (errMsg) return luaL_error(L, "%s", errMsg);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_dbg_set_rank_badge(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->dbg || !rt->host()->dbg->set_rank_badge) return 0;
  const auto rank = static_cast<int32_t>(luaL_checkinteger(L, 1));
  const char* text = luaL_checkstring(L, 2);
  const char* sev = luaL_optstring(L, 3, "info");
  const char* tip = luaL_optstring(L, 4, "");
  gridlock_rank_badge_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.rank = rank;
  desc.badge_text_utf8 = text;
  desc.tooltip_utf8 = tip;
  desc.severity = parseBadgeSeverity(sev);
  const GridLockStatus st = rt->host()->dbg->set_rank_badge(rt->host()->host_ctx, &desc);
  if (st == GRIDLOCK_OK) rt->trackRankBadge(rank);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_dbg_clear_rank_badge(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->dbg || !rt->host()->dbg->clear_rank_badge) return 0;
  const auto rank = static_cast<int32_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->dbg->clear_rank_badge(rt->host()->host_ctx, rank) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

// --- gl.ui ---

int l_ui_create_panel(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->create_panel) return 0;
  const bool argIsString = lua_isstring(L, 1) != 0;
  const char* arg2Dock = argIsString ? luaL_optstring(L, 2, "bottom") : nullptr;
  const char* arg3Kind = argIsString ? luaL_optstring(L, 3, "table") : nullptr;
  if (!argIsString) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_getfield(L, 1, "key");
    const bool hasKey = lua_isstring(L, -1) != 0;
    lua_pop(L, 1);
    lua_getfield(L, 1, "title");
    const bool hasTitle = lua_isstring(L, -1) != 0;
    lua_pop(L, 1);
    if (!hasKey && !hasTitle) return luaL_error(L, "gl.ui.create_panel requires 'key' or 'title'");
  }
  std::string key, title, kindStr, dockStr;
  std::vector<std::string> colStorage;
  std::vector<const char*> colPtrs;
  uint64_t customBufId = 0u;
  uint32_t faIconCode = 0u;

  if (argIsString) {
    title = lua_tostring(L, 1);
    key = sanitizePanelKey(title.c_str());
    dockStr = arg2Dock ? arg2Dock : "bottom";
    kindStr = arg3Kind ? arg3Kind : "table";
  } else {
    const char* keyRaw = optFieldString(L, 1, "key", key);
    const char* titleRaw = optFieldString(L, 1, "title", title);
    (void)optFieldString(L, 1, "kind", kindStr);
    if (!optFieldString(L, 1, "dock", dockStr)) (void)optFieldString(L, 1, "location", dockStr);
    if (!keyRaw) key = sanitizePanelKey(titleRaw ? titleRaw : "");
    if (!titleRaw) title = key;
    lua_getfield(L, 1, "columns");
    if (lua_istable(L, -1)) {
      const int cIdx = lua_gettop(L);
      const size_t n = glLuaRawLen(L, cIdx);
      colStorage.reserve(n);
      for (size_t i = 1u; i <= n; ++i) {
        lua_rawgeti(L, cIdx, static_cast<int>(i));
        colStorage.emplace_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
        lua_pop(L, 1);
      }
      for (const auto& s : colStorage) colPtrs.push_back(s.c_str());
    }
    lua_pop(L, 1);
    customBufId = static_cast<uint64_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "custom_buffer_id", 0)));
    faIconCode = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "fa_icon", 0)));
  }

  gridlock_panel_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.fa_icon_code = faIconCode;
  desc.panel_key_utf8 = key.c_str();
  desc.title_utf8 = title.c_str();
  desc.kind = parsePanelKind(kindStr.c_str());
  desc.dock_area = parseDockArea(dockStr.c_str());
  desc.column_headers_utf8 = colPtrs.empty() ? nullptr : colPtrs.data();
  desc.column_count = colPtrs.size();
  desc.custom_buffer_id = customBufId;

  gridlock_panel_id_t pid = GRIDLOCK_INVALID_PANEL_ID;
  if (rt->host()->ui->create_panel(rt->host()->host_ctx, &desc, &pid) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  rt->trackPanel(pid);
  lua_pushinteger(L, static_cast<lua_Integer>(pid));
  return 1;
}

int l_ui_update_panel_rows(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->update_panel_rows) return 0;
  const auto pid = static_cast<gridlock_panel_id_t>(luaL_checkinteger(L, 1));
  luaL_checktype(L, 2, LUA_TTABLE);
  const size_t n = glLuaRawLen(L, 2);

  struct RowStorage {
    std::string id;
    std::string parentId;
    std::string color;
    std::string tooltip;
    std::vector<std::string> cells;
    std::vector<const char*> cellPtrs;
  };
  std::vector<RowStorage> store(n);
  std::vector<gridlock_panel_row_t> rows(n);

  for (size_t i = 0u; i < n; ++i) {
    lua_rawgeti(L, 2, static_cast<int>(i + 1u));
    if (lua_istable(L, -1)) {
      const int rIdx = lua_gettop(L);
      rows[i].struct_size = static_cast<uint32_t>(sizeof(gridlock_panel_row_t));
      rows[i].row_id_utf8 = optFieldString(L, rIdx, "id", store[i].id);
      rows[i].parent_row_id_utf8 = optFieldString(L, rIdx, "parent_id", store[i].parentId);
      rows[i].color_token_utf8 = optFieldString(L, rIdx, "color", store[i].color);
      rows[i].tooltip_utf8 = optFieldString(L, rIdx, "tooltip", store[i].tooltip);
      lua_getfield(L, rIdx, "cells");
      if (lua_istable(L, -1)) {
        const int cIdx = lua_gettop(L);
        const size_t cn = glLuaRawLen(L, cIdx);
        store[i].cells.reserve(cn);
        for (size_t j = 1u; j <= cn; ++j) {
          lua_rawgeti(L, cIdx, static_cast<int>(j));
          store[i].cells.emplace_back(lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
          lua_pop(L, 1);
        }
        for (const auto& cs : store[i].cells) store[i].cellPtrs.push_back(cs.c_str());
        rows[i].cells_utf8 = store[i].cellPtrs.empty() ? nullptr : store[i].cellPtrs.data();
        rows[i].cell_count = store[i].cellPtrs.size();
      }
      lua_pop(L, 1);
    }
    lua_pop(L, 1);
  }

  const GridLockStatus st = rt->host()->ui->update_panel_rows(
      rt->host()->host_ctx, pid, rows.empty() ? nullptr : rows.data(), rows.size());
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_close_panel(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->close_panel) return 0;
  const auto pid = static_cast<gridlock_panel_id_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->ui->close_panel(rt->host()->host_ctx, pid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_open_popup(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->open_popup) return 0;
  luaL_checktype(L, 1, LUA_TTABLE);
  std::string title, body;
  gridlock_popup_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.title_utf8 = optFieldString(L, 1, "title", title);
  desc.body_utf8 = optFieldString(L, 1, "body", body);
  desc.anchor_buffer_id = static_cast<uint64_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "buffer_id", 0)));
  desc.anchor_line = static_cast<uint32_t>(std::max<lua_Integer>(1, optFieldInt(L, 1, "line", 1)));
  desc.anchor_col = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "col", 0)));
  desc.width_px = static_cast<uint32_t>(std::max<lua_Integer>(120, optFieldInt(L, 1, "width", 280)));
  desc.height_px = static_cast<uint32_t>(std::max<lua_Integer>(48, optFieldInt(L, 1, "height", 96)));
  desc.border = optFieldBool(L, 1, "border", true);
  desc.focusable = optFieldBool(L, 1, "focusable", false);
  gridlock_popup_id_t popId = GRIDLOCK_INVALID_POPUP_ID;
  if (rt->host()->ui->open_popup(rt->host()->host_ctx, &desc, &popId) != GRIDLOCK_OK) {
    lua_pushnil(L);
    return 1;
  }
  rt->trackPopup(popId);
  lua_pushinteger(L, static_cast<lua_Integer>(popId));
  return 1;
}

int l_ui_close_popup(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->close_popup) return 0;
  const auto popId = static_cast<gridlock_popup_id_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->ui->close_popup(rt->host()->host_ctx, popId) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_set_status_segment(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->set_status_segment) return 0;
  const char* segId = luaL_checkstring(L, 1);
  const char* text = luaL_checkstring(L, 2);
  std::string tip, color;
  gridlock_status_segment_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.segment_id_utf8 = segId;
  desc.text_utf8 = text;
  void* slot = nullptr;
  if (lua_istable(L, 3)) {
    desc.tooltip_utf8 = optFieldString(L, 3, "tooltip", tip);
    desc.color_token_utf8 = optFieldString(L, 3, "color", color);
    desc.priority = static_cast<int32_t>(optFieldInt(L, 3, "priority", 0));
    desc.fa_icon_code = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 3, "fa_icon", 0)));
    lua_getfield(L, 3, "on_click");
    if (lua_isfunction(L, -1)) {
      slot = rt->retainCallback(-1, segId);
      desc.on_click = &trampolineStatusClickFn;
      desc.plugin_ctx = slot;
    }
    lua_pop(L, 1);
  }
  const GridLockStatus st = rt->host()->ui->set_status_segment(rt->host()->host_ctx, &desc);
  if (st == GRIDLOCK_OK) rt->trackStatusSegment(segId);
  else if (slot) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_remove_status_segment(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->remove_status_segment) return 0;
  const char* segId = luaL_checkstring(L, 1);
  lua_pushboolean(L, rt->host()->ui->remove_status_segment(rt->host()->host_ctx, segId) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_prompt_input(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->prompt_input) return 0;
  luaL_checktype(L, 1, LUA_TTABLE);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  std::string title, label, defVal, ph;
  gridlock_prompt_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.title_utf8 = optFieldString(L, 1, "title", title);
  desc.label_utf8 = optFieldString(L, 1, "label", label);
  desc.default_value_utf8 = optFieldString(L, 1, "default", defVal);
  desc.placeholder_utf8 = optFieldString(L, 1, "placeholder", ph);
  void* slot = rt->retainCallback(2);
  const GridLockStatus st = rt->host()->ui->prompt_input(rt->host()->host_ctx, &desc, &trampolinePromptReplyFn, slot);
  if (st != GRIDLOCK_OK) rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_get_active_pane(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->get_active_pane_id) return 0;
  lua_pushinteger(L, static_cast<lua_Integer>(rt->host()->ui->get_active_pane_id(rt->host()->host_ctx)));
  return 1;
}

int l_ui_split_pane(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->split_pane) return 0;
  int32_t ori = GRIDLOCK_SPLIT_VERTICAL;
  if (lua_isnumber(L, 1)) {
    ori = static_cast<int32_t>(lua_tointeger(L, 1));
  } else if (lua_isstring(L, 1)) {
    const std::string lo = toLowerCopy(lua_tostring(L, 1));
    ori = (lo == "horizontal" || lo == "h" || lo == "sp") ? GRIDLOCK_SPLIT_HORIZONTAL
                                                          : GRIDLOCK_SPLIT_VERTICAL;
  }
  const char* filePath = luaL_optstring(L, 2, nullptr);
  const uint64_t newPane = rt->host()->ui->split_pane(rt->host()->host_ctx, ori, filePath);
  if (newPane == 0u) lua_pushnil(L);
  else lua_pushinteger(L, static_cast<lua_Integer>(newPane));
  return 1;
}

int l_ui_focus_pane(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->focus_pane) return 0;
  const auto pid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->ui->focus_pane(rt->host()->host_ctx, pid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

int l_ui_close_pane(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->ui || !rt->host()->ui->close_pane) return 0;
  const auto pid = static_cast<uint64_t>(luaL_checkinteger(L, 1));
  lua_pushboolean(L, rt->host()->ui->close_pane(rt->host()->host_ctx, pid) == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

GridLockStatus GRIDLOCK_CALL trampolineUiMenuCommandFn(void* pluginCtx,
                                                       const char* commandIdUtf8,
                                                       const char* argsUtf8) noexcept {
  try {
    const auto cb = LuaVmRuntime::resolveCallback(pluginCtx);
    if (!cb.has_value()) return GRIDLOCK_ERR_INVALID_ARG;
    lua_State* L = cb->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);
    lua_pushstring(L, argsUtf8 ? argsUtf8 : "");
    lua_pushstring(L, commandIdUtf8 ? commandIdUtf8 : "");
    (void)cb->runtime->runProtectedCall(2, 0, "gl.ui.add_menu_item");
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL trampolineUiMenuSepFn(void*, const char*, const char*) noexcept {
  return GRIDLOCK_OK;
}

bool registerUiMenuSeparator(LuaVmRuntime* rt, const std::string& menuPath) {
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->register_command) return false;
  static std::atomic<uint64_t> s_uiSepSeq{100000u};
  const std::string sepId = "lua.menu_sep_" + std::to_string(s_uiSepSeq.fetch_add(1u, std::memory_order_relaxed));
  const std::string encodedDesc = "__gl_menu__:" + menuPath;
  gridlock_command_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.command_id_utf8 = sepId.c_str();
  desc.title_utf8 = "__gridlock_menu_separator__";
  desc.description_utf8 = encodedDesc.c_str();
  desc.callback = &trampolineUiMenuSepFn;
  desc.plugin_ctx = nullptr;
  const GridLockStatus st = rt->host()->keymap->register_command(rt->host()->host_ctx, &desc);
  if (st == GRIDLOCK_OK) {
    rt->trackCommand(sepId);
    return true;
  }
  return false;
}

int l_ui_add_menu_separator(lua_State* L) {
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
  lua_pushboolean(L, registerUiMenuSeparator(rt, menuPath) ? 1 : 0);
  return 1;
}

int l_ui_add_menu_item(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->keymap || !rt->host()->keymap->register_command) return 0;

  std::string menuPath;
  std::string title;
  std::string cmdId;
  std::string descText;
  uint32_t faIcon = 0u;
  int fnStackIdx = 0;

  if (lua_istable(L, 1)) {
    if (!optFieldString(L, 1, "menu", menuPath)) {
      (void)optFieldString(L, 1, "menu_path", menuPath);
    }
    std::string typeStr;
    if (optFieldBool(L, 1, "separator", false) ||
        (optFieldString(L, 1, "type", typeStr) && toLowerCopy(typeStr.c_str()) == "separator")) {
      lua_pushboolean(L, registerUiMenuSeparator(rt, menuPath) ? 1 : 0);
      return 1;
    }
    if (!optFieldString(L, 1, "title", title)) {
      (void)optFieldString(L, 1, "label", title);
    }
    (void)optFieldString(L, 1, "id", cmdId);
    (void)optFieldString(L, 1, "desc", descText);
    faIcon = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 1, "fa_icon", 0)));
    lua_getfield(L, 1, "callback");
    if (!lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      lua_getfield(L, 1, "on_click");
    }
    if (!lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      return luaL_error(L, "gl.ui.add_menu_item: descriptor requires 'callback' function or separator=true");
    }
    fnStackIdx = lua_gettop(L);
  } else {
    menuPath = luaL_checkstring(L, 1);
    if (lua_istable(L, 2)) {
      std::string typeStr;
      if (optFieldBool(L, 2, "separator", false) ||
          (optFieldString(L, 2, "type", typeStr) && toLowerCopy(typeStr.c_str()) == "separator")) {
        lua_pushboolean(L, registerUiMenuSeparator(rt, menuPath) ? 1 : 0);
        return 1;
      }
      return luaL_error(L, "gl.ui.add_menu_item: expected title string or {separator=true}");
    }
    title = luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    fnStackIdx = 3;
    if (lua_istable(L, 4)) {
      (void)optFieldString(L, 4, "id", cmdId);
      (void)optFieldString(L, 4, "desc", descText);
      faIcon = static_cast<uint32_t>(std::max<lua_Integer>(0, optFieldInt(L, 4, "fa_icon", 0)));
    }
  }

  if (title.empty()) {
    return luaL_error(L, "gl.ui.add_menu_item: non-empty title required");
  }
  if (cmdId.empty()) {
    static std::atomic<uint64_t> s_uiMenuItemSeq{1u};
    cmdId = "lua.menu_item_" + std::to_string(s_uiMenuItemSeq.fetch_add(1u, std::memory_order_relaxed));
  }
  const std::string encodedDesc = "__gl_menu__:" + menuPath + "\n" + descText;
  void* slot = rt->retainCallback(fnStackIdx, cmdId);
  gridlock_command_desc_t desc = {};
  desc.struct_size = static_cast<uint32_t>(sizeof(desc));
  desc.fa_icon_code = faIcon;
  desc.command_id_utf8 = cmdId.c_str();
  desc.title_utf8 = title.c_str();
  desc.description_utf8 = encodedDesc.c_str();
  desc.callback = &trampolineUiMenuCommandFn;
  desc.plugin_ctx = slot;
  const GridLockStatus st = rt->host()->keymap->register_command(rt->host()->host_ctx, &desc);
  if (st == GRIDLOCK_OK) rt->trackCommand(cmdId);
  else rt->releaseCallbackSlot(slot);
  lua_pushboolean(L, st == GRIDLOCK_OK ? 1 : 0);
  return 1;
}

}  // namespace

void registerLuaDbgUiBindings(lua_State* L, LuaVmRuntime* /*rt*/, int glTableIdx) {
  static constexpr luaL_Reg kDbgFuncs[] = {
      {"active_rank", &l_dbg_active_rank},
      {"rank_count", &l_dbg_rank_count},
      {"rank_state", &l_dbg_rank_state},
      {"send_mi_async", &l_dbg_send_mi_async},
      {"read_register", &l_dbg_read_register},
      {"read_memory", &l_dbg_read_memory},
      {"register_type_visualizer", &l_dbg_register_type_visualizer},
      {"set_rank_badge", &l_dbg_set_rank_badge},
      {"clear_rank_badge", &l_dbg_clear_rank_badge},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kDbgFuncs, 0);
  registerLuaDbgHelpers(L, lua_gettop(L));
  lua_pushvalue(L, -1);
  lua_setfield(L, glTableIdx, "mpi");
  lua_setfield(L, glTableIdx, "dbg");

  static constexpr luaL_Reg kUiFuncs[] = {
      {"create_panel", &l_ui_create_panel},
      {"update_panel_rows", &l_ui_update_panel_rows},
      {"close_panel", &l_ui_close_panel},
      {"open_popup", &l_ui_open_popup},
      {"close_popup", &l_ui_close_popup},
      {"set_status_segment", &l_ui_set_status_segment},
      {"remove_status_segment", &l_ui_remove_status_segment},
      {"prompt_input", &l_ui_prompt_input},
      {"get_active_pane", &l_ui_get_active_pane},
      {"split_pane", &l_ui_split_pane},
      {"focus_pane", &l_ui_focus_pane},
      {"close_pane", &l_ui_close_pane},
      {"add_menu_item", &l_ui_add_menu_item},
      {"add_menu_separator", &l_ui_add_menu_separator},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kUiFuncs, 0);
  registerLuaCanvasBindings(L, lua_gettop(L));
  lua_setfield(L, glTableIdx, "ui");
}

}  // namespace gridlock::lua_host
