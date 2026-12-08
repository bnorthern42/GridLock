/**
 * @file LuaBindingHelpers.hpp
 * @brief Shared Lua table-field and string-normalization helpers for `gridlock_lua` bindings.
 */

#pragma once

#include "LuaVmRuntime.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>

namespace gridlock::lua_host {

[[nodiscard]] inline std::string toLowerCopy(const char* raw) {
  if (!raw) return {};
  std::string out(raw);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

[[nodiscard]] inline const char* optFieldString(lua_State* L, int tableIdx,
                                                const char* key, std::string& storage) {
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

[[nodiscard]] inline lua_Integer optFieldInt(lua_State* L, int tableIdx,
                                             const char* key, lua_Integer fallback) {
  lua_getfield(L, tableIdx, key);
  const lua_Integer val = lua_isnumber(L, -1) ? lua_tointeger(L, -1) : fallback;
  lua_pop(L, 1);
  return val;
}

[[nodiscard]] inline bool optFieldBool(lua_State* L, int tableIdx,
                                       const char* key, bool fallback) {
  lua_getfield(L, tableIdx, key);
  const bool val = lua_isnil(L, -1) ? fallback : (lua_toboolean(L, -1) != 0);
  lua_pop(L, 1);
  return val;
}

[[nodiscard]] inline float optFieldFloat(lua_State* L, int tableIdx,
                                         const char* key, float fallback) {
  lua_getfield(L, tableIdx, key);
  const float val = lua_isnumber(L, -1) ? static_cast<float>(lua_tonumber(L, -1)) : fallback;
  lua_pop(L, 1);
  return val;
}

[[nodiscard]] inline bool hasField(lua_State* L, int tableIdx, const char* key) {
  lua_getfield(L, tableIdx, key);
  const bool present = !lua_isnil(L, -1);
  lua_pop(L, 1);
  return present;
}

}  // namespace gridlock::lua_host
