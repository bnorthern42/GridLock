/**
 * @file LuaBindingsDbgUi.cpp
 * @brief Binds `gl.dbg` (`gl.mpi` alias) onto GridLock's pure-C99 v2.0 `gridlock_dbg_api_t` vtable
 *        and delegates `gl.ui` registration to `LuaBindingsUi.cpp`.
 */

#include "LuaBindingHelpers.hpp"
#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <cstdio>
#include <string>

namespace gridlock::lua_host {

namespace {

GridLockBadgeSeverity parseBadgeSeverity(const char* s) {
  const std::string lo = toLowerCopy(s);
  if (lo == "success" || lo == "ok") return GRIDLOCK_BADGE_SUCCESS;
  if (lo == "warning" || lo == "warn") return GRIDLOCK_BADGE_WARNING;
  if (lo == "error" || lo == "err") return GRIDLOCK_BADGE_ERROR;
  return GRIDLOCK_BADGE_INFO;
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

}  // namespace

void registerLuaDbgUiBindings(lua_State* L, LuaVmRuntime* rt, int glTableIdx) {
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

  registerLuaUiBindings(L, rt, glTableIdx);
}

}  // namespace gridlock::lua_host
