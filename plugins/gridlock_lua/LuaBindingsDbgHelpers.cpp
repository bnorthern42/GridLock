/**
 * @file LuaBindingsDbgHelpers.cpp
 * @brief Binds `gl.dbg.eval` and `gl.dbg.add_breakpoint` onto GridLock's pure-C99 v2.0
 *        `gridlock_dbg_api_t` and `gridlock_autocmd_api_t` vtables.
 */

#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <string>

namespace gridlock::lua_host {
namespace {

const char* optDbgFieldString(lua_State* L, int tableIdx, const char* key, std::string& storage) {
  lua_getfield(L, tableIdx, key);
  if (lua_isstring(L, -1)) {
    size_t len = 0u;
    const char* s = lua_tolstring(L, -1, &len);
    storage.assign(s, len);
    lua_pop(L, 1);
    return storage.c_str();
  }
  lua_pop(L, 1);
  return nullptr;
}

lua_Integer optDbgFieldInt(lua_State* L, int tableIdx, const char* key, lua_Integer fallback) {
  lua_getfield(L, tableIdx, key);
  lua_Integer val = lua_isnumber(L, -1) ? lua_tointeger(L, -1) : fallback;
  lua_pop(L, 1);
  return val;
}

struct LuaBpHitContext {
  LuaCallbackSlot* slot = nullptr;
  int32_t rankFilter = -1;
  std::string fileFilter;
  int32_t lineFilter = 0;
};

std::string basenameOfPath(const std::string& p) {
  const size_t slash = p.find_last_of("/\\");
  return (slash == std::string::npos) ? p : p.substr(slash + 1);
}

std::deque<LuaBpHitContext>& bpHitContextPool() {
  static std::deque<LuaBpHitContext> pool;
  return pool;
}

GridLockStatus GRIDLOCK_CALL trampolineBpHitAutocmdFn(void* pluginCtx,
                                                      const gridlock_autocmd_event_t* ev) noexcept {
  auto* ctx = static_cast<LuaBpHitContext*>(pluginCtx);
  if (!ctx || !ctx->slot || !ctx->slot->runtime || !ctx->slot->runtime->state() ||
      !ev || ctx->slot->luaFuncRef == LUA_NOREF) {
    return GRIDLOCK_OK;
  }
  if (ctx->rankFilter >= 0 && ev->rank_id != ctx->rankFilter) return GRIDLOCK_OK;
  if (ctx->lineFilter > 0) {
    if (static_cast<int32_t>(ev->line) != ctx->lineFilter) return GRIDLOCK_OK;
    if (ev->file_or_uri_utf8 && ev->file_or_uri_utf8[0] != '\0' && !ctx->fileFilter.empty()) {
      if (basenameOfPath(ev->file_or_uri_utf8) != basenameOfPath(ctx->fileFilter)) return GRIDLOCK_OK;
    }
  }

  LuaVmRuntime* rt = ctx->slot->runtime;
  lua_State* L = rt->state();
  lua_rawgeti(L, LUA_REGISTRYINDEX, ctx->slot->luaFuncRef);
  lua_pushinteger(L, ev->rank_id);
  lua_newtable(L);
  lua_pushstring(L, ev->file_or_uri_utf8 ? ev->file_or_uri_utf8 : "");
  lua_setfield(L, -2, "file");
  lua_pushinteger(L, static_cast<lua_Integer>(ev->line));
  lua_setfield(L, -2, "line");
  lua_pushstring(L, ev->reason_utf8 ? ev->reason_utf8 : "");
  lua_setfield(L, -2, "reason");
  (void)rt->runProtectedCall(2, 0, "gl.dbg.add_breakpoint.on_hit");
  return GRIDLOCK_OK;
}

int l_dbg_eval(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->dbg || !rt->host()->dbg->eval_expr) return 0;
  const char* exprRaw = luaL_checkstring(L, 1);
  if (!exprRaw || exprRaw[0] == '\0') {
    return luaL_error(L, "gl.dbg.eval requires a non-empty expression");
  }
  int32_t rank = 0;
  if (lua_gettop(L) >= 2 && !lua_isnil(L, 2)) {
    rank = static_cast<int32_t>(luaL_checkinteger(L, 2));
  } else if (rt->host()->dbg->active_rank) {
    (void)rt->host()->dbg->active_rank(rt->host()->host_ctx, &rank);
  }

  char buf[8192]{};
  size_t outLen = 0u;
  const GridLockStatus st = rt->host()->dbg->eval_expr(
      rt->host()->host_ctx, rank, exprRaw, buf, sizeof(buf), &outLen);

  lua_newtable(L);
  if (st == GRIDLOCK_OK) {
    const std::string valStr(buf, std::min(outLen, sizeof(buf) - 1));
    lua_pushlstring(L, valStr.data(), valStr.size());
    lua_setfield(L, -2, "value");

    char* endPtr = nullptr;
    const double numVal = std::strtod(valStr.c_str(), &endPtr);
    if (endPtr != valStr.c_str() && endPtr != nullptr && *endPtr == '\0') {
      lua_pushnumber(L, numVal);
      lua_setfield(L, -2, "number");
    } else {
      lua_pushnil(L);
      lua_setfield(L, -2, "number");
    }
    lua_pushnil(L);
    lua_setfield(L, -2, "error");
  } else {
    lua_pushstring(L, "");
    lua_setfield(L, -2, "value");
    lua_pushnil(L);
    lua_setfield(L, -2, "number");
    if (outLen > 0u) {
      lua_pushlstring(L, buf, std::min(outLen, sizeof(buf) - 1));
    } else if (st == GRIDLOCK_ERR_NOT_STOPPED) {
      lua_pushstring(L, "target rank is not stopped");
    } else if (st == GRIDLOCK_ERR_TIMEOUT) {
      lua_pushstring(L, "expression evaluation timed out");
    } else {
      lua_pushstring(L, "expression evaluation failed");
    }
    lua_setfield(L, -2, "error");
  }
  return 1;
}

int l_dbg_add_breakpoint(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host()->dbg || !rt->host()->dbg->set_breakpoint) return 0;
  const char* targetRaw = luaL_checkstring(L, 1);
  const std::string targetStr(targetRaw ? targetRaw : "");
  if (targetStr.empty()) {
    return luaL_error(L, "gl.dbg.add_breakpoint requires a non-empty target");
  }

  std::string fileOrSym = targetStr;
  int32_t line = 0;
  const size_t colonPos = targetStr.rfind(':');
  if (colonPos != std::string::npos && colonPos > 0 && colonPos + 1 < targetStr.size() &&
      targetStr[colonPos - 1] != ':') {
    bool allDigits = true;
    for (size_t i = colonPos + 1; i < targetStr.size(); ++i) {
      if (!std::isdigit(static_cast<unsigned char>(targetStr[i]))) {
        allDigits = false;
        break;
      }
    }
    if (allDigits) {
      fileOrSym = targetStr.substr(0, colonPos);
      line = static_cast<int32_t>(std::atoi(targetStr.substr(colonPos + 1).c_str()));
    }
  }

  std::string condition;
  int32_t rankFilter = -1;
  LuaCallbackSlot* onHitSlot = nullptr;
  if (lua_gettop(L) >= 2 && !lua_isnil(L, 2)) {
    luaL_checktype(L, 2, LUA_TTABLE);
    (void)optDbgFieldString(L, 2, "condition", condition);
    rankFilter = static_cast<int32_t>(optDbgFieldInt(L, 2, "rank", -1));
    lua_getfield(L, 2, "on_hit");
    if (lua_isfunction(L, -1)) {
      onHitSlot = rt->retainCallback(-1);
    }
    lua_pop(L, 1);
  }

  int32_t bpId = 0;
  const GridLockStatus st = rt->host()->dbg->set_breakpoint(
      rt->host()->host_ctx,
      fileOrSym.c_str(),
      line,
      condition.empty() ? nullptr : condition.c_str(),
      &bpId);
  if (st != GRIDLOCK_OK) {
    if (onHitSlot) rt->releaseCallbackSlot(onHitSlot);
    lua_pushnil(L);
    return 1;
  }

  if (onHitSlot && rt->host()->autocmd && rt->host()->autocmd->subscribe) {
    auto& pool = bpHitContextPool();
    pool.push_back(LuaBpHitContext{onHitSlot, rankFilter, fileOrSym, line});
    gridlock_autocmd_desc_t hdesc{};
    hdesc.struct_size = static_cast<uint32_t>(sizeof(hdesc));
    hdesc.event_kind = GRIDLOCK_AUTOCMD_BREAKPOINT_HIT;
    hdesc.callback = &trampolineBpHitAutocmdFn;
    hdesc.plugin_ctx = &pool.back();
    (void)rt->host()->autocmd->subscribe(rt->host()->host_ctx, &hdesc, nullptr);
  }

  lua_pushinteger(L, bpId);
  return 1;
}

}  // namespace

void registerLuaDbgHelpers(lua_State* L, int dbgTableIdx) {
  static constexpr luaL_Reg kFuncs[] = {
      {"eval", &l_dbg_eval},
      {"add_breakpoint", &l_dbg_add_breakpoint},
      {nullptr, nullptr},
  };
  lua_pushvalue(L, dbgTableIdx);
  glLuaSetFuncs(L, kFuncs, 0);
  lua_pop(L, 1);
}

}  // namespace gridlock::lua_host
