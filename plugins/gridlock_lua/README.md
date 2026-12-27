# GridLock Lua / LuaJIT Plugin Host (`plugins/gridlock_lua/`)

## 1. Purpose & C99 ABI Boundary
Optional Tier-2 plugin (`libgridlock_lua.so`, controlled via `-Dlua=auto|enabled|disabled` in `meson_options.txt`, CMake `FindLuaJIT`, or Bazel `--//bazel:with_lua=true`) that embeds LuaJIT (ABI `5.1`) or PUC Lua (`5.4`) and bridges idiomatic `gl.*` Lua APIs strictly over GridLock's pure-C99 ABI v2.x (`include/gridlock/plugin_api.h`). Core GridLock binaries never link `liblua`, preserving zero mandatory scripting dependencies on minimal HPC clusters.

## 2. Contents
- `meson.build`: Meson shared-module build definition for `libgridlock_lua.so`.
- `LuaPluginMain.cpp`: Exports `gridlock_plugin_init`, constructs `LuaVmRuntime`, exposes `gridlock_lua_playground_eval`, and tears down cleanly on `shutdown`.
- `LuaVmRuntime.hpp`, `LuaVmRuntime.cpp`: Owns `lua_State*` via RAII, seeds offline LuaRocks `package.path`/`package.cpath`, enforces the `1,000,000`-instruction `lua_sethook` watchdog around every `lua_pcall`, tracks callback handles, and exposes `lua.reload_init`.
- `LuaSandbox.cpp`: Deny-by-default untrusted-workspace sandbox environment and read-only proxy tables restricting untrusted `.gridlock/init.lua` scripts to safe read-only `gl.*` subsets (blocking `gl.git.*`, `gl.dbg.send_mi_async`, `gl.mcp.register_tool`, and dangerous Lua stdlib primitives).
- `LuaBindingHelpers.hpp`: Shared Lua table-field extraction and string-normalization helpers across binding modules.
- `LuaBindingsCore.cpp`: Registers `gl.api` / `gl.core`, `gl.keymap`, and `gl.autocmd`.
- `LuaBindingsBuffers.cpp`, `LuaBindingsMarks.cpp`: Registers `gl.buf`, `gl.marks` (including multi-line `virt_lines`), `gl.regs`, and `gl.diag`.
- `LuaBindingsDbgUi.cpp`, `LuaBindingsDbgHelpers.cpp`: Registers `gl.dbg` / `gl.mpi` rank inspection, async MI, `eval`, `add_breakpoint`, register/memory reads, type visualizers, and rank badges.
- `LuaBindingsUi.cpp`, `LuaBindingsCanvas.cpp`: Registers `gl.ui` panels, popups, status segments, prompts, split panes, menu items, and retained-mode 2D canvases (`create_canvas`, `canvas_draw`, `canvas_heatmap`, `canvas_blit`, `canvas_on_click`).
- `LuaBindingsEditor.cpp`: Registers `gl.editor` mode controls (e.g. `gl.editor.vim_mode`).
- `LuaBindingsLayout.cpp`: Registers `gl.layout.*` (and `gl.ui.panes.*` alias) pane querying, moving, popout, and layout helpers.
- `LuaBindingsColors.cpp`: Registers `gl.colors.*` exposing `FileColorHighlightService` rules and change relays.
- `LuaBindingsGitPatchEmail.cpp`: Registers `gl.git.*` bindings for `GitPatchEmailService` (`format_patch`, `apply_patch`, etc., trusted workspaces only).
- `LuaBindingsMcp.cpp`: Registers `gl.mcp.*` bindings mirroring `host->mcp`.

## 3. Architecture

Arrows below show initialization, sandbox gating, and binding dispatch into GridLock's C99 ABI.

```mermaid
flowchart TD
  Main["LuaPluginMain (gridlock_plugin_init)"] --> Runtime["LuaVmRuntime (lua_State + Watchdog)"]
  Runtime --> Sandbox["LuaSandbox (Deny-by-Default Proxy)"]
  Runtime --> CoreB["LuaBindingsCore & Buffers & Marks & Editor"]
  Runtime --> DbgB["LuaBindingsDbgUi & DbgHelpers"]
  Runtime --> UiB["LuaBindingsUi & Canvas & Layout & Colors"]
  Runtime --> ExtB["LuaBindingsMcp & GitPatchEmail"]
  CoreB --> ABI["gridlock_host_api_t (C99 ABI)"]
  DbgB --> ABI
  UiB --> ABI
  ExtB --> ABI
```

## 4. Thread-Affinity & Safety Guarantees
All Lua script execution and callback invocations occur on the host GUI thread under a `lua_sethook(..., LUA_MASKCOUNT, 1000000)` watchdog that latches on timeout so runaway loops abort without freezing GridLock. Untrusted workspace `.gridlock/init.lua` scripts execute inside `LuaSandbox.cpp`'s deny-by-default allowlist with read-only proxy tables and stripped `os`/`io`/`package.loadlib`/`dofile`/`loadfile` primitives.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:init_lua_loader_tests //:batch_lua_runner_tests //:test_lua_git_patch_email //:test_lua_file_color_highlight //:lua_plugin_tests //:lua_vm_lifetimes_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(init_lua_loader_tests|batch_lua_runner_tests|lua_plugin_tests|lua_vm_lifetimes_tests|test_lua_git_patch_email|test_lua_file_color_highlight)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir init_lua_loader_tests batch_lua_runner_tests lua_plugin_tests lua_vm_lifetimes_tests test_lua_git_patch_email test_lua_file_color_highlight --print-errorlogs`
