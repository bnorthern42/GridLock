/**
 * @file LuaSandbox.cpp
 * @brief Deny-by-default untrusted-workspace sandbox environment and read-only proxy tables
 *        for GridLock's optional Tier-2 Lua / LuaJIT plugin host (`libgridlock_lua.so`).
 */

#include "LuaVmRuntime.hpp"

#include <initializer_list>
#include <string_view>

namespace gridlock::lua_host {

namespace {

void copyGlobalIfPresent(lua_State* L, int envIdx, const char* name) {
  lua_getglobal(L, name);
  if (!lua_isnil(L, -1)) {
    lua_setfield(L, envIdx, name);
  } else {
    lua_pop(L, 1);
  }
}

int readOnlyProxyIndex(lua_State* L) {
  lua_pushvalue(L, 2);
  lua_rawget(L, lua_upvalueindex(1));
  return 1;
}

int readOnlyProxyNewIndex(lua_State* L) {
  const char* key = (lua_type(L, 2) == LUA_TSTRING) ? lua_tostring(L, 2) : "<key>";
  return luaL_error(L, "attempt to modify read-only sandbox table field '%s'", key ? key : "<key>");
}

int readOnlyProxyNext(lua_State* L) {
  lua_settop(L, 2);
  lua_pushvalue(L, 2);
  if (lua_next(L, lua_upvalueindex(1)) != 0) {
    return 2;
  }
  lua_pushnil(L);
  return 1;
}

int readOnlyProxyPairs(lua_State* L) {
  lua_pushvalue(L, lua_upvalueindex(1));
  lua_pushcclosure(L, &readOnlyProxyNext, 1);
  lua_pushnil(L);
  lua_pushnil(L);
  return 3;
}

/**
 * @brief Wraps the table at `backingIdx` in an empty read-only proxy table.
 *
 * The backing table is captured strictly inside C closure upvalues so neither `rawget`,
 * `getmetatable`, nor `pairs` can leak a mutable reference to untrusted Lua code.
 */
void pushReadOnlyProxy(lua_State* L, int backingIdx) {
  if (backingIdx < 0) backingIdx = lua_gettop(L) + backingIdx + 1;
  lua_newtable(L);  // proxy
  lua_newtable(L);  // metatable

  lua_pushvalue(L, backingIdx);
  lua_pushcclosure(L, &readOnlyProxyIndex, 1);
  lua_setfield(L, -2, "__index");

  lua_pushcfunction(L, &readOnlyProxyNewIndex);
  lua_setfield(L, -2, "__newindex");

  lua_pushvalue(L, backingIdx);
  lua_pushcclosure(L, &readOnlyProxyPairs, 1);
  lua_setfield(L, -2, "__pairs");

  lua_pushboolean(L, 0);
  lua_setfield(L, -2, "__metatable");

  lua_setmetatable(L, -2);
}

int sandboxedPairs(lua_State* L) {
  luaL_checkany(L, 1);
  if (luaL_getmetafield(L, 1, "__pairs")) {
    lua_pushvalue(L, 1);
    lua_call(L, 1, 3);
    return 3;
  }
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_getglobal(L, "next");
  lua_pushvalue(L, 1);
  lua_pushnil(L);
  return 3;
}

int sandboxedGetMetatable(lua_State* L) {
  luaL_checkany(L, 1);
  if (!lua_getmetatable(L, 1)) {
    lua_pushnil(L);
    return 1;
  }
  if (luaL_getmetafield(L, 1, "__metatable")) {
    return 1;
  }
  if (lua_type(L, 1) != LUA_TTABLE) {
    lua_pop(L, 1);
    lua_pushnil(L);
    return 1;
  }
  return 1;
}

void copySafeSubtableReadOnly(lua_State* L,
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
  const int backingIdx = lua_gettop(L);
  for (const char* key : allowedKeys) {
    lua_getfield(L, srcIdx, key);
    if (!lua_isnil(L, -1)) {
      lua_setfield(L, backingIdx, key);
    } else {
      lua_pop(L, 1);
    }
  }
  pushReadOnlyProxy(L, backingIdx);
  lua_setfield(L, envIdx, tableName);
  lua_pop(L, 2);  // pop backing and src
}

void copyAllowlistedGlSubtable(lua_State* L,
                               int globalGlIdx,
                               int sandboxGlBackingIdx,
                               const char* subtableName,
                               std::initializer_list<const char*> allowedKeys) {
  lua_getfield(L, globalGlIdx, subtableName);
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    return;
  }
  const int srcSubIdx = lua_gettop(L);
  lua_newtable(L);
  const int dstBackingIdx = lua_gettop(L);
  for (const char* key : allowedKeys) {
    lua_getfield(L, srcSubIdx, key);
    if (!lua_isnil(L, -1)) {
      lua_setfield(L, dstBackingIdx, key);
    } else {
      lua_pop(L, 1);
    }
  }
  pushReadOnlyProxy(L, dstBackingIdx);
  lua_setfield(L, sandboxGlBackingIdx, subtableName);
  lua_pop(L, 2);  // pop dstBacking and srcSub
}

void pushSandboxedGlTable(lua_State* L) {
  lua_getglobal(L, "gl");
  const int globalGlIdx = lua_gettop(L);
  lua_newtable(L);
  const int glBackingIdx = lua_gettop(L);

  if (lua_istable(L, globalGlIdx)) {
    // Strict deny-by-default allowlist of pure, read-only, non-privileged gl.* functions.
    // Explicitly omitted subtables: gl.git, gl.keymap, gl.autocmd, gl.regs, gl.diag, gl.marks, gl.editor.
    // Explicitly blocked privileged entries include gl.dbg.send_mi_async, gl.dbg.eval, gl.dbg.read_memory,
    // gl.dbg.add_breakpoint, gl.mcp.register_tool, gl.core.defer_fn, and all mutating UI/buffer APIs.
    copyAllowlistedGlSubtable(L, globalGlIdx, glBackingIdx, "core", {"log", "is_workspace_trusted"});
    copyAllowlistedGlSubtable(L, globalGlIdx, glBackingIdx, "api", {"log", "is_workspace_trusted"});
    copyAllowlistedGlSubtable(L, globalGlIdx, glBackingIdx, "buf", {"active", "line_count", "get_cursor"});
    copyAllowlistedGlSubtable(L, globalGlIdx, glBackingIdx, "dbg", {"active_rank", "rank_count", "rank_state"});
    copyAllowlistedGlSubtable(L, globalGlIdx, glBackingIdx, "mpi", {"active_rank", "rank_count", "rank_state"});
    copyAllowlistedGlSubtable(L, globalGlIdx, glBackingIdx, "ui", {"get_active_pane"});
    copyAllowlistedGlSubtable(L, globalGlIdx, glBackingIdx, "mcp", {"status"});
    copyAllowlistedGlSubtable(L, globalGlIdx, glBackingIdx, "layout", {"list_panes", "get_pane_location"});
    copyAllowlistedGlSubtable(L, globalGlIdx, glBackingIdx, "colors", {"is_enabled", "get", "list"});
  }

  pushReadOnlyProxy(L, glBackingIdx);
  lua_replace(L, globalGlIdx);  // replace globalGlIdx with proxy
  lua_pop(L, 1);                // pop glBackingIdx, leaving proxy on top
}

}  // namespace

bool isBinaryLuaChunk(std::string_view source) noexcept {
  return !source.empty() && static_cast<unsigned char>(source[0]) == 0x1Bu;
}

void hardenGlobalStringMetatable(lua_State* L) {
  if (!L) return;
  lua_getglobal(L, "string");
  if (lua_istable(L, -1)) {
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
  }
  lua_pop(L, 1);

  lua_pushliteral(L, "");
  if (lua_getmetatable(L, -1)) {
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
}

void LuaVmRuntime::pushSandboxedEnvTable() {
  lua_newtable(m_L);
  const int envIdx = lua_gettop(m_L);

  // Safe base functions only (omits dofile, loadfile, load, loadstring, collectgarbage,
  // getfenv, setfenv, rawget, rawset, rawequal, setmetatable, require, module, os, io,
  // package, debug, jit, and ffi).
  for (const char* g : {"assert", "error", "ipairs", "next", "pcall", "xpcall",
                        "select", "tonumber", "tostring", "type", "unpack", "print"}) {
    copyGlobalIfPresent(m_L, envIdx, g);
  }
  lua_pushcfunction(m_L, &sandboxedPairs);
  lua_setfield(m_L, envIdx, "pairs");
  lua_pushcfunction(m_L, &sandboxedGetMetatable);
  lua_setfield(m_L, envIdx, "getmetatable");

  // Safe read-only stdlib subsets (string.dump explicitly excluded).
  copySafeSubtableReadOnly(m_L, envIdx, "string",
                           {"byte", "char", "find", "format", "gmatch", "gsub", "len", "lower",
                            "match", "rep", "reverse", "sub", "upper", "pack", "packsize", "unpack"});
  copySafeSubtableReadOnly(m_L, envIdx, "table",
                           {"concat", "insert", "maxn", "remove", "sort", "unpack", "pack", "move"});
  copySafeSubtableReadOnly(m_L, envIdx, "math",
                           {"abs", "acos", "asin", "atan", "atan2", "ceil", "cos", "cosh", "deg",
                            "exp", "floor", "fmod", "frexp", "huge", "ldexp", "log", "log10",
                            "max", "min", "modf", "pi", "pow", "rad", "random", "randomseed",
                            "sin", "sinh", "sqrt", "tan", "tanh", "maxinteger", "mininteger",
                            "tointeger", "type", "ult"});
  copySafeSubtableReadOnly(m_L, envIdx, "utf8",
                           {"char", "charpattern", "codepoint", "codes", "len", "offset"});
  copySafeSubtableReadOnly(m_L, envIdx, "bit",
                           {"tobit", "tohex", "bnot", "band", "bor", "bxor",
                            "lshift", "rshift", "arshift", "rol", "ror", "bswap"});
  copySafeSubtableReadOnly(m_L, envIdx, "bit32",
                           {"arshift", "band", "bnot", "bor", "btest", "bxor",
                            "extract", "lrotate", "lshift", "replace", "rrotate", "rshift"});

  // Strict deny-by-default read-only gl table.
  pushSandboxedGlTable(m_L);
  lua_setfield(m_L, envIdx, "gl");

  lua_pushvalue(m_L, envIdx);
  lua_setfield(m_L, envIdx, "_G");
}

}  // namespace gridlock::lua_host
