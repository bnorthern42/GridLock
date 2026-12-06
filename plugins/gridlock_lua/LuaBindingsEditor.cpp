/**
 * @file LuaBindingsEditor.cpp
 * @brief Binds `gl.editor` (`gl.editor.vim_mode([enabled])`) onto GridLock's pure-C99 v2.0 ABI.
 */

#include "LuaVmRuntime.hpp"

#include <cstddef>

namespace gridlock::lua_host {

namespace {

int luaEditorVimMode(lua_State* L) {
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  if (!rt || !rt->host() || !rt->host()->keymap) {
    lua_pushboolean(L, 0);
    return 1;
  }
  const gridlock_keymap_api_t* km = rt->host()->keymap;
  void* hostCtx = rt->host()->host_ctx;

  if (!lua_isnoneornil(L, 1)) {
    const bool enabled = lua_toboolean(L, 1) != 0;
    if (km->struct_size >= offsetof(gridlock_keymap_api_t, set_vim_mode) + sizeof(km->set_vim_mode) &&
        km->set_vim_mode != nullptr) {
      (void)km->set_vim_mode(hostCtx, enabled);
    }
  }

  bool current = false;
  if (km->struct_size >= offsetof(gridlock_keymap_api_t, get_vim_mode) + sizeof(km->get_vim_mode) &&
      km->get_vim_mode != nullptr) {
    (void)km->get_vim_mode(hostCtx, &current);
  }
  lua_pushboolean(L, current ? 1 : 0);
  return 1;
}

}  // namespace

void registerLuaEditorBindings(lua_State* L, LuaVmRuntime* /*rt*/, int glTableIdx) {
  static const luaL_Reg kEditorFuncs[] = {
      {"vim_mode", &luaEditorVimMode},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kEditorFuncs, 0);
  lua_setfield(L, glTableIdx, "editor");
}

}  // namespace gridlock::lua_host
