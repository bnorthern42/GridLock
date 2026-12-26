# Optional Tier-2 Lua / LuaJIT Plugin Host (`libgridlock_lua.so`)
# Communicates with GridLock strictly through the pure-C99 v2.0 ABI (`include/gridlock/plugin_api.h`).

lua_plugin_inc = include_directories('../../include', '../../src')

lua_git_patch_moc = qt6.compile_moc(
  headers : ['../../src/core/git/GitPatchEmailService.hpp'],
  sources : ['LuaBindingsColors.cpp'],
  dependencies : [qt6_core_dep],
)

gridlock_lua_plugin = shared_module('gridlock_lua',
  [
    'LuaPluginMain.cpp',
    'LuaSandbox.cpp',
    'LuaVmRuntime.cpp',
    'LuaBindingsCore.cpp',
    'LuaBindingsBuffers.cpp',
    'LuaBindingsMarks.cpp',
    'LuaBindingsEditor.cpp',
    'LuaBindingsDbgUi.cpp',
    'LuaBindingsUi.cpp',
    'LuaBindingsDbgHelpers.cpp',
    'LuaBindingsCanvas.cpp',
    'LuaBindingsMcp.cpp',
    'LuaBindingsGitPatchEmail.cpp',
    'LuaBindingsColors.cpp',
    'LuaBindingsLayout.cpp',
    '../../src/core/git/GitCommandSafety.cpp',
    '../../src/core/git/GitPatchEmailService.cpp',
  ],
  lua_git_patch_moc,
  include_directories : lua_plugin_inc,
  dependencies : [lua_dep, qt6_core_dep],
  cpp_args : ['-std=c++23', '-Wall', '-Wextra', '-Wpedantic'],
  override_options : ['b_lundef=false'],
  build_by_default : true,
  install : false,
)
