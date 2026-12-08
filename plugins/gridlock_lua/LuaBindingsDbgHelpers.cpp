/**
 * @file LuaBindingsDbgHelpers.cpp
 * @brief Binds `gl.dbg.eval` and `gl.dbg.add_breakpoint` onto GridLock's pure-C99 v2.0
 *        `gridlock_dbg_api_t` and `gridlock_autocmd_api_t` vtables.
 */

#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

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

std::string basenameOfPath(const std::string& p) {
  const size_t slash = p.find_last_of("/\\");
  return (slash == std::string::npos) ? p : p.substr(slash + 1);
}

GridLockStatus GRIDLOCK_CALL trampolineBpHitAutocmdFn(void* pluginCtx,
                                                      const gridlock_autocmd_event_t* ev) noexcept {
  try {
    if (!ev) return GRIDLOCK_OK;
    const auto resolved = LuaVmRuntime::resolveBpHitContext(pluginCtx);
    if (!resolved.has_value()) return GRIDLOCK_OK;
    LuaVmRuntime* rt = resolved->runtime;
    const uint64_t gen = resolved->generation;
    const LuaBpHitContext& ctx = resolved->context;
    if (!rt || !rt->state()) return GRIDLOCK_OK;
    if (ctx.rankFilter >= 0 && ev->rank_id != ctx.rankFilter) return GRIDLOCK_OK;
    if (ctx.lineFilter > 0) {
      if (static_cast<int32_t>(ev->line) != ctx.lineFilter) return GRIDLOCK_OK;
      if (ev->file_or_uri_utf8 && ev->file_or_uri_utf8[0] != '\0' && !ctx.fileFilter.empty()) {
        if (basenameOfPath(ev->file_or_uri_utf8) != basenameOfPath(ctx.fileFilter)) return GRIDLOCK_OK;
      }
    }

    std::string evaluatedLog;
    if (!ctx.logExpr.empty() && rt->host() && rt->host()->dbg && rt->host()->dbg->eval_expr) {
      char evalBuf[4096]{};
      size_t evalLen = 0u;
      if (rt->host()->dbg->eval_expr(rt->host()->host_ctx, ev->rank_id, ctx.logExpr.c_str(),
                                     evalBuf, sizeof(evalBuf), &evalLen) == GRIDLOCK_OK) {
        evaluatedLog.assign(evalBuf, (std::min)(evalLen, sizeof(evalBuf) - 1));
      }
      if (rt->host()->core && rt->host()->core->log_message) {
        const std::string lineMsg = "[LOGPOINT Rank " + std::to_string(ev->rank_id) + "] " +
                                    ctx.logExpr + "=" + evaluatedLog;
        rt->host()->core->log_message(rt->host()->host_ctx, GRIDLOCK_LOG_INFO, lineMsg.c_str());
      }
    }

    if (ctx.callbackHandle != nullptr) {
      if (const auto cb = LuaVmRuntime::resolveCallback(ctx.callbackHandle); cb.has_value()) {
        lua_State* L = cb->state;
        lua_rawgeti(L, LUA_REGISTRYINDEX, cb->luaFuncRef);
        lua_pushinteger(L, ev->rank_id);
        lua_newtable(L);
        lua_pushstring(L, ev->file_or_uri_utf8 ? ev->file_or_uri_utf8 : "");
        lua_setfield(L, -2, "file");
        lua_pushinteger(L, static_cast<lua_Integer>(ev->line));
        lua_setfield(L, -2, "line");
        lua_pushstring(L, ev->reason_utf8 ? ev->reason_utf8 : "");
        lua_setfield(L, -2, "reason");
        if (!evaluatedLog.empty()) {
          lua_pushlstring(L, evaluatedLog.data(), evaluatedLog.size());
          lua_setfield(L, -2, "log_value");
        }
        (void)cb->runtime->runProtectedCall(2, 0, "gl.dbg.add_breakpoint.on_hit");
      }
    }

    if (ctx.autoContinue) {
      if (const auto stillValid = LuaVmRuntime::resolveBpHitContext(pluginCtx);
          stillValid.has_value() && stillValid->generation == gen &&
          stillValid->runtime->host() && stillValid->runtime->host()->dbg &&
          stillValid->runtime->host()->dbg->send_mi_async) {
        (void)stillValid->runtime->host()->dbg->send_mi_async(
            stillValid->runtime->host()->host_ctx, ev->rank_id, "-exec-continue", nullptr, nullptr);
      }
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_EVAL_FAILED;
  }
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
    const std::string valStr(buf, (std::min)(outLen, sizeof(buf) - 1));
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
      lua_pushlstring(L, buf, (std::min)(outLen, sizeof(buf) - 1));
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
  if (!targetRaw || targetRaw[0] == '\0') {
    return luaL_error(L, "gl.dbg.add_breakpoint requires a non-empty target");
  }
  const bool hasOptsTable = (lua_gettop(L) >= 2 && !lua_isnil(L, 2));
  if (hasOptsTable) luaL_checktype(L, 2, LUA_TTABLE);
  const std::string targetStr(targetRaw);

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
  std::string logExpr;
  int32_t rankFilter = -1;
  bool autoContinue = false;
  void* onHitSlot = nullptr;
  if (hasOptsTable) {
    (void)optDbgFieldString(L, 2, "condition", condition);
    (void)optDbgFieldString(L, 2, "log_expr", logExpr);
    rankFilter = static_cast<int32_t>(optDbgFieldInt(L, 2, "rank", -1));
    lua_getfield(L, 2, "auto_continue");
    autoContinue = lua_isboolean(L, -1) ? (lua_toboolean(L, -1) != 0) : !logExpr.empty();
    lua_pop(L, 1);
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

  if (onHitSlot || !logExpr.empty() || autoContinue) {
    if (rt->host()->autocmd && rt->host()->autocmd->subscribe) {
      LuaBpHitContext ctx;
      ctx.callbackHandle = onHitSlot;
      ctx.rankFilter = rankFilter;
      ctx.fileFilter = fileOrSym;
      ctx.lineFilter = line;
      ctx.logExpr = logExpr;
      ctx.autoContinue = autoContinue;
      void* ctxHandle = rt->registerBpHitContext(std::move(ctx));
      gridlock_autocmd_desc_t hdesc = {};
      hdesc.struct_size = static_cast<uint32_t>(sizeof(hdesc));
      hdesc.event_kind = GRIDLOCK_AUTOCMD_BREAKPOINT_HIT;
      hdesc.callback = &trampolineBpHitAutocmdFn;
      hdesc.plugin_ctx = ctxHandle;
      uint64_t hookId = 0u;
      const GridLockStatus subSt = rt->host()->autocmd->subscribe(rt->host()->host_ctx, &hdesc, &hookId);
      if (subSt == GRIDLOCK_OK) {
        rt->trackAutocmd(hookId);
      } else {
        rt->releaseBpHitContext(ctxHandle);
        if (onHitSlot) rt->releaseCallbackSlot(onHitSlot);
      }
    } else if (onHitSlot) {
      rt->releaseCallbackSlot(onHitSlot);
    }
  }

  lua_pushinteger(L, bpId);
  return 1;
}

int l_dbg_collectives(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  lua_newtable(L);
  if (!rt || !rt->host()->dbg ||
      rt->host()->dbg->struct_size < offsetof(gridlock_dbg_api_t, query_mpi_collectives) + sizeof(void*) ||
      !rt->host()->dbg->query_mpi_collectives) {
    return 1;
  }
  size_t count = 0u;
  if (rt->host()->dbg->query_mpi_collectives(rt->host()->host_ctx, nullptr, 0u, &count) != GRIDLOCK_OK ||
      count == 0u) {
    return 1;
  }
  std::vector<gridlock_mpi_collective_info_t> entries(std::min<size_t>(count, 4096u));
  size_t actual = 0u;
  if (rt->host()->dbg->query_mpi_collectives(
          rt->host()->host_ctx, entries.data(), entries.size(), &actual) != GRIDLOCK_OK) {
    return 1;
  }
  const size_t n = (std::min)(actual, entries.size());
  for (size_t i = 0u; i < n; ++i) {
    const auto& e = entries[i];
    lua_createtable(L, 0, 7);
    lua_pushinteger(L, e.rank);
    lua_setfield(L, -2, "rank");
    lua_pushboolean(L, e.in_mpi_wait != 0 ? 1 : 0);
    lua_setfield(L, -2, "in_mpi_wait");
    lua_pushstring(L, e.collective_utf8);
    lua_setfield(L, -2, "collective");
    lua_pushstring(L, e.caller_file_utf8);
    lua_setfield(L, -2, "caller_file");
    lua_pushinteger(L, e.caller_line);
    lua_setfield(L, -2, "caller_line");
    lua_pushstring(L, e.caller_func_utf8);
    lua_setfield(L, -2, "caller_func");
    lua_pushboolean(L, e.mismatch != 0 ? 1 : 0);
    lua_setfield(L, -2, "mismatch");
    lua_rawseti(L, -2, static_cast<int>(i + 1u));
  }
  return 1;
}

int l_dbg_queues(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  const int32_t rankFilter = lua_isnoneornil(L, 1) ? -1 : static_cast<int32_t>(luaL_checkinteger(L, 1));

  lua_createtable(L, 0, 5);
  lua_newtable(L);
  lua_setfield(L, -2, "posted_recvs");
  lua_newtable(L);
  lua_setfield(L, -2, "unexpected");
  lua_newtable(L);
  lua_setfield(L, -2, "active_sends");
  lua_newtable(L);
  lua_setfield(L, -2, "open_requests");
  lua_newtable(L);
  lua_setfield(L, -2, "diagnostics");

  if (!rt || !rt->host()->dbg ||
      rt->host()->dbg->struct_size < offsetof(gridlock_dbg_api_t, query_mpi_queues) + sizeof(void*) ||
      !rt->host()->dbg->query_mpi_queues) {
    return 1;
  }

  size_t count = 0u;
  if (rt->host()->dbg->query_mpi_queues(rt->host()->host_ctx, rankFilter, nullptr, 0u, &count) != GRIDLOCK_OK ||
      count == 0u) {
    return 1;
  }
  std::vector<gridlock_mpi_queue_record_t> recs(std::min<size_t>(count, 8192u));
  size_t actual = 0u;
  if (rt->host()->dbg->query_mpi_queues(
          rt->host()->host_ctx, rankFilter, recs.data(), recs.size(), &actual) != GRIDLOCK_OK) {
    return 1;
  }

  int nPosted = 0;
  int nUnexp = 0;
  int nSends = 0;
  int nReqs = 0;
  int nDiag = 0;
  const size_t n = (std::min)(actual, recs.size());
  for (size_t i = 0u; i < n; ++i) {
    const auto& r = recs[i];
    if (r.kind == GRIDLOCK_MPI_QUEUE_DIAGNOSTIC) {
      lua_getfield(L, -1, "diagnostics");
      lua_createtable(L, 0, 9);
      lua_pushinteger(L, r.rank);
      lua_setfield(L, -2, "rank");
      lua_pushinteger(L, r.peer);
      lua_setfield(L, -2, "peer");
      lua_pushinteger(L, r.tag);
      lua_setfield(L, -2, "tag");
      lua_pushinteger(L, r.expected_tag);
      lua_setfield(L, -2, "expected_tag");
      lua_pushinteger(L, static_cast<lua_Integer>(r.request_ptr));
      lua_setfield(L, -2, "request_ptr");
      lua_pushstring(L, r.status_utf8);
      lua_setfield(L, -2, "status");
      lua_pushstring(L, r.summary_utf8);
      lua_setfield(L, -2, "summary");
      lua_pushstring(L, r.callsite_file_utf8);
      lua_setfield(L, -2, "callsite_file");
      lua_pushinteger(L, r.callsite_line);
      lua_setfield(L, -2, "callsite_line");
      lua_rawseti(L, -2, ++nDiag);
      lua_pop(L, 1);
      continue;
    }

    const char* bucketName = "posted_recvs";
    int* counter = &nPosted;
    if (r.kind == GRIDLOCK_MPI_QUEUE_UNEXPECTED) {
      bucketName = "unexpected";
      counter = &nUnexp;
    } else if (r.kind == GRIDLOCK_MPI_QUEUE_ACTIVE_SEND) {
      bucketName = "active_sends";
      counter = &nSends;
    } else if (r.kind == GRIDLOCK_MPI_QUEUE_OPEN_REQ) {
      bucketName = "open_requests";
      counter = &nReqs;
    }

    lua_getfield(L, -1, bucketName);
    lua_createtable(L, 0, 14);
    lua_pushinteger(L, r.rank);
    lua_setfield(L, -2, "rank");
    lua_pushinteger(L, r.peer);
    lua_setfield(L, -2, "peer");
    lua_pushstring(L, r.direction_utf8);
    lua_setfield(L, -2, "direction");
    lua_pushinteger(L, r.tag);
    lua_setfield(L, -2, "tag");
    lua_pushinteger(L, static_cast<lua_Integer>(r.bytes));
    lua_setfield(L, -2, "bytes");
    lua_pushstring(L, r.comm_utf8);
    lua_setfield(L, -2, "comm");
    lua_pushinteger(L, static_cast<lua_Integer>(r.request_ptr));
    lua_setfield(L, -2, "request_ptr");
    lua_pushstring(L, r.primitive_utf8);
    lua_setfield(L, -2, "primitive");
    lua_pushstring(L, r.callsite_file_utf8);
    lua_setfield(L, -2, "callsite_file");
    lua_pushinteger(L, r.callsite_line);
    lua_setfield(L, -2, "callsite_line");
    lua_pushstring(L, r.status_utf8);
    lua_setfield(L, -2, "status");
    lua_pushboolean(L, r.has_issue != 0 ? 1 : 0);
    lua_setfield(L, -2, "mismatch");
    lua_pushboolean(L, r.overwritten != 0 ? 1 : 0);
    lua_setfield(L, -2, "overwritten");
    lua_pushboolean(L, r.orphaned != 0 ? 1 : 0);
    lua_setfield(L, -2, "orphaned");
    lua_rawseti(L, -2, ++(*counter));
    lua_pop(L, 1);
  }
  return 1;
}

int l_dbg_event_points(lua_State* L) {
  auto* rt = LuaVmRuntime::fromLua(L);
  if (rt == nullptr || rt->host() == nullptr || rt->host()->dbg == nullptr ||
      rt->host()->dbg->struct_size < offsetof(gridlock_dbg_api_t, query_event_points) + sizeof(void*) ||
      rt->host()->dbg->query_event_points == nullptr) {
    lua_newtable(L);
    return 1;
  }
  size_t count = 0;
  if (rt->host()->dbg->query_event_points(rt->host()->host_ctx, nullptr, 0, &count) != GRIDLOCK_OK ||
      count == 0u) {
    lua_newtable(L);
    return 1;
  }
  std::vector<gridlock_event_point_record_t> recs(count);
  if (rt->host()->dbg->query_event_points(rt->host()->host_ctx, recs.data(), recs.size(), &count) !=
      GRIDLOCK_OK) {
    lua_newtable(L);
    return 1;
  }
  lua_createtable(L, static_cast<int>(count), 0);
  for (size_t i = 0; i < count; ++i) {
    const auto& r = recs[i];
    lua_createtable(L, 0, 8);
    lua_pushinteger(L, static_cast<lua_Integer>(r.id));
    lua_setfield(L, -2, "id");
    lua_pushstring(L, r.display_code_utf8);
    lua_setfield(L, -2, "code");
    lua_pushstring(L, r.type_utf8);
    lua_setfield(L, -2, "type");
    lua_pushstring(L, r.target_utf8);
    lua_setfield(L, -2, "target");
    lua_pushstring(L, r.scope_utf8);
    lua_setfield(L, -2, "scope");
    lua_pushstring(L, r.condition_utf8);
    lua_setfield(L, -2, "condition");
    lua_pushboolean(L, r.enabled != 0 ? 1 : 0);
    lua_setfield(L, -2, "enabled");
    lua_pushinteger(L, static_cast<lua_Integer>(r.hit_count));
    lua_setfield(L, -2, "hits");
    lua_rawseti(L, -2, static_cast<int>(i + 1));
  }
  return 1;
}

int l_dbg_add_event_point(lua_State* L) {
  auto* rt = LuaVmRuntime::fromLua(L);
  if (rt == nullptr || rt->host() == nullptr || rt->host()->dbg == nullptr ||
      rt->host()->dbg->struct_size < offsetof(gridlock_dbg_api_t, add_event_point) + sizeof(void*) ||
      rt->host()->dbg->add_event_point == nullptr) {
    return luaL_error(L, "gl.dbg.add_event_point unavailable");
  }
  luaL_checktype(L, 1, LUA_TTABLE);
  uint64_t createdId = 0;
  const char* errMsg = nullptr;
  {
    auto optFieldStr = [&](const char* key) -> std::string {
      lua_getfield(L, 1, key);
      std::string out;
      if (lua_isstring(L, -1)) out = lua_tostring(L, -1);
      lua_pop(L, 1);
      return out;
    };
    auto optFieldBool = [&](const char* key, bool fallback) -> bool {
      lua_getfield(L, 1, key);
      const bool res = lua_isnil(L, -1) ? fallback : (lua_toboolean(L, -1) != 0);
      lua_pop(L, 1);
      return res;
    };
    const std::string typeStr = optFieldStr("type");
    const std::string targetStr = optFieldStr("target");
    if (targetStr.empty()) {
      errMsg = "gl.dbg.add_event_point requires spec.target";
    } else {
      const std::string condStr = optFieldStr("condition");
      const std::string scopeStr = optFieldStr("scope");
      const std::string logStr = optFieldStr("log");
      const bool defaultSuspend = (typeStr != "tracepoint" && logStr.empty());

      gridlock_event_point_create_desc_t desc = {};
      desc.struct_size = static_cast<uint32_t>(sizeof(desc));
      desc.type_utf8 = typeStr.empty() ? nullptr : typeStr.c_str();
      desc.target_utf8 = targetStr.c_str();
      desc.condition_utf8 = condStr.empty() ? nullptr : condStr.c_str();
      desc.scope_utf8 = scopeStr.empty() ? nullptr : scopeStr.c_str();
      desc.log_template_utf8 = logStr.empty() ? nullptr : logStr.c_str();
      desc.suspend = optFieldBool("suspend", defaultSuspend) ? 1 : 0;
      desc.create_checkpoint = optFieldBool("checkpoint", false) ? 1 : 0;
      desc.capture_stack = optFieldBool("capture_stack", false) ? 1 : 0;

      const GridLockStatus st =
          rt->host()->dbg->add_event_point(rt->host()->host_ctx, &desc, &createdId);
      if (st != GRIDLOCK_OK) errMsg = "gl.dbg.add_event_point failed";
    }
  }
  if (errMsg) return luaL_error(L, "%s", errMsg);
  lua_pushinteger(L, static_cast<lua_Integer>(createdId));
  return 1;
}

int l_dbg_timepoints(lua_State* L) {
  auto* rt = LuaVmRuntime::fromLua(L);
  if (rt == nullptr || rt->host() == nullptr || rt->host()->dbg == nullptr ||
      rt->host()->dbg->struct_size <
          offsetof(gridlock_dbg_api_t, query_timepoints) + sizeof(void*) ||
      rt->host()->dbg->query_timepoints == nullptr) {
    lua_newtable(L);
    return 1;
  }
  size_t count = 0;
  if (rt->host()->dbg->query_timepoints(rt->host()->host_ctx, nullptr, 0, &count) != GRIDLOCK_OK ||
      count == 0u) {
    lua_newtable(L);
    return 1;
  }
  std::vector<gridlock_timepoint_record_t> recs(count);
  if (rt->host()->dbg->query_timepoints(rt->host()->host_ctx, recs.data(), recs.size(), &count) !=
      GRIDLOCK_OK) {
    lua_newtable(L);
    return 1;
  }
  lua_createtable(L, static_cast<int>(count), 0);
  for (size_t i = 0; i < count; ++i) {
    const auto& r = recs[i];
    lua_createtable(L, 0, 10);
    lua_pushinteger(L, static_cast<lua_Integer>(r.id));
    lua_setfield(L, -2, "id");
    lua_pushstring(L, r.display_code_utf8);
    lua_setfield(L, -2, "code");
    lua_pushstring(L, r.start_target_utf8);
    lua_setfield(L, -2, "start_target");
    lua_pushstring(L, r.end_target_utf8);
    lua_setfield(L, -2, "end_target");
    lua_pushinteger(L, static_cast<lua_Integer>(r.total_samples));
    lua_setfield(L, -2, "samples");
    lua_pushnumber(L, r.min_ms);
    lua_setfield(L, -2, "min_ms");
    lua_pushnumber(L, r.avg_ms);
    lua_setfield(L, -2, "avg_ms");
    lua_pushnumber(L, r.max_ms);
    lua_setfield(L, -2, "max_ms");
    lua_pushnumber(L, r.skew_pct);
    lua_setfield(L, -2, "skew_pct");

    lua_createtable(L, static_cast<int>(r.rank_stat_count), 0);
    for (uint32_t j = 0; j < r.rank_stat_count; ++j) {
      const auto& rs = r.per_rank[j];
      lua_createtable(L, 0, 6);
      lua_pushinteger(L, rs.rank);
      lua_setfield(L, -2, "rank");
      lua_pushnumber(L, rs.last_ms);
      lua_setfield(L, -2, "last_ms");
      lua_pushnumber(L, rs.min_ms);
      lua_setfield(L, -2, "min_ms");
      lua_pushnumber(L, rs.avg_ms);
      lua_setfield(L, -2, "avg_ms");
      lua_pushnumber(L, rs.max_ms);
      lua_setfield(L, -2, "max_ms");
      lua_pushinteger(L, static_cast<lua_Integer>(rs.sample_count));
      lua_setfield(L, -2, "samples");
      lua_rawseti(L, -2, static_cast<int>(j + 1));
    }
    lua_setfield(L, -2, "per_rank");
    lua_rawseti(L, -2, static_cast<int>(i + 1));
  }
  return 1;
}

}  // namespace

void registerLuaDbgHelpers(lua_State* L, int dbgTableIdx) {
  static constexpr luaL_Reg kFuncs[] = {
      {"eval", &l_dbg_eval},
      {"add_breakpoint", &l_dbg_add_breakpoint},
      {"event_points", &l_dbg_event_points},
      {"add_event_point", &l_dbg_add_event_point},
      {"timepoints", &l_dbg_timepoints},
      {"collectives", &l_dbg_collectives},
      {"queues", &l_dbg_queues},
      {nullptr, nullptr},
  };
  lua_pushvalue(L, dbgTableIdx);
  glLuaSetFuncs(L, kFuncs, 0);
  lua_pop(L, 1);
}

}  // namespace gridlock::lua_host
