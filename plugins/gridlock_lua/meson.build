# Optional Tier-2 Lua / LuaJIT Plugin Host (`libgridlock_lua.so`)
# Communicates with GridLock strictly through the pure-C99 v2.0 ABI (`include/gridlock/plugin_api.h`).

lua_plugin_inc = include_directories('../../include')

gridlock_lua_plugin = shared_module('gridlock_lua',
  [
    'LuaPluginMain.cpp',
    'LuaVmRuntime.cpp',
    'LuaBindingsCore.cpp',
    'LuaBindingsMarks.cpp',
    'LuaBindingsEditor.cpp',
    'LuaBindingsDbgUi.cpp',
    'LuaBindingsDbgHelpers.cpp',
    'LuaBindingsCanvas.cpp',
    'LuaBindingsMcp.cpp',
  ],
  include_directories : lua_plugin_inc,
  dependencies : [lua_dep],
  cpp_args : ['-std=c++23', '-Wall', '-Wextra', '-Wpedantic'],
  override_options : ['b_lundef=false'],
  build_by_default : true,
  install : false,
)
