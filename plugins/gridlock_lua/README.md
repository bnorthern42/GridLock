# GridLock Lua / LuaJIT Plugin Host (`plugins/gridlock_lua/`)

## 1. Purpose & C99 ABI Boundary
Optional Tier-2 plugin (`libgridlock_lua.so`, controlled via `-Dlua=auto|enabled|disabled` in `meson_options.txt`) that embeds LuaJIT (ABI `5.1`) or PUC Lua (`5.4`) and bridges idiomatic `gl.*` Lua APIs (`gl.api`, `gl.buf`, `gl.keymap`, `gl.autocmd`, `gl.dbg`/`gl.mpi`, `gl.ui`, `gl.marks`, `gl.regs`, `gl.diag`) strictly over GridLock's pure-C99 `v2.0` plugin ABI (`include/gridlock/plugin_api.h`). Core GridLock binaries never link `liblua`, preserving zero mandatory third-party scripting dependencies on minimal HPC clusters.

## 2. Key Classes, Modules & Bindings
- `LuaPluginMain.cpp`: Exports `gridlock_plugin_init` (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`), constructs `LuaVmRuntime`, and tears down cleanly on `shutdown`.
- `LuaVmRuntime.{hpp,cpp}`: Owns `lua_State*` via RAII, seeds offline LuaRocks `package.path` / `package.cpath` (`~/.config/gridlock/lua` and `~/.local/share/gridlock/luarocks/{share,lib}/lua/<abi>` plus `pcall(require, "luarocks.loader")`, zero networking), enforces a `1,000,000`-instruction `lua_sethook` timeout watchdog around every `lua_pcall`, sandboxes untrusted workspace `.gridlock/init.lua` scripts, and exposes `lua.reload_init` (`Reload Lua Configuration`) hot-reload.
- `LuaBindingsCore.cpp`: Registers `gl.api` / `gl.core`, `gl.keymap`, and `gl.autocmd`, delegating buffer, marks, register, and diagnostics registration to `LuaBindingsBuffers.cpp`.
- `LuaBindingsBuffers.cpp`: Registers `gl.buf`, `gl.marks` (delegated to `LuaBindingsMarks.cpp`), `gl.regs`, and `gl.diag`.
- `LuaBindingsDbgUi.cpp`: Registers `gl.dbg` / `gl.mpi` rank inspection, async MI, register/memory reads, type visualizers, and rank badges, delegating `gl.ui` registration to `LuaBindingsUi.cpp`.
- `LuaBindingsUi.cpp`: Registers `gl.ui` panels, popups, status segments, prompts, split panes, and menu items.
- `LuaBindingsCanvas.cpp`: Registers retained-mode 2D canvas helpers (`gl.ui.create_canvas`, `gl.ui.canvas_draw`, `gl.ui.canvas_heatmap`, `gl.ui.canvas_blit`, `gl.ui.canvas_on_click`) supporting docked and `"popup"` / `"floating"` overlays.

## 3. Thread-Affinity & Safety Guarantees
All Lua script execution and callback invocations occur on the host GUI thread under a `lua_sethook(..., LUA_MASKCOUNT, 1000000)` watchdog that latches on timeout so runaway loops (`while true do end`) abort immediately without freezing GridLock. Untrusted workspace `.gridlock/init.lua` files (queried via `core->is_workspace_trusted`) run inside an isolated environment table with `os.execute`, `os.remove`, `os.rename`, `io.popen`, `package.loadlib`, `dofile`, and `loadfile` stripped.

## 4. Integration Boundary
Includes zero Qt headers; communicates exclusively with `PluginHostBridge` through `gridlock_host_api_t` function pointers. `PluginManager` loads native plugins with `QLibrary::ExportExternalSymbolsHint` (`RTLD_GLOBAL`) so locally installed native C `.so` LuaRocks modules resolve Lua C API symbols cleanly.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:init_lua_loader_tests //:batch_lua_runner_tests //:test_lua_git_patch_email //:test_lua_file_color_highlight --test_output=errors` (`lua_plugin_tests` and `lua_vm_lifetimes_tests` are also registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(init_lua_loader_tests|batch_lua_runner_tests|lua_plugin_tests|lua_vm_lifetimes_tests|test_lua_git_patch_email|test_lua_file_color_highlight)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir init_lua_loader_tests batch_lua_runner_tests lua_plugin_tests lua_vm_lifetimes_tests test_lua_git_patch_email test_lua_file_color_highlight --print-errorlogs`
