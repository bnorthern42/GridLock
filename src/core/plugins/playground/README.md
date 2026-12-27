# Opt-In Plugin Playground Runner (`src/core/plugins/playground/`)

## 1. Purpose
Compiled only when `-Dplugin_playground=true` (`GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND`). Provides zero-install live testing for Lua (`gl.*`) and C99 (`v2.0` ABI) plugin buffers without writing files to `~/.config/gridlock/` or `--config-dir`.

## 2. Contents & Isolation Strategy
- `PluginPlaygroundRunner.hpp`, `PluginPlaygroundRunner.cpp`:
  - `PluginPlaygroundRunner`: Executes Lua buffers via `QLibrary::resolve("gridlock_lua_playground_eval")` on an isolated `LuaVmRuntime` bound to reserved `numericPluginId = 0x7FFF0001u`, and compiles C99 buffers inside a `QTemporaryDir` (`cc -std=c99 -shared -fPIC -Wall -Wextra -I<include>`) loaded under reserved `numericPluginId = 0x7FFF0002u`.

## 3. Error Parsing & Cleanup Guarantees
Parses Lua syntax/runtime/timeout errors and GCC/Clang C99 compiler diagnostics into `CompilerDiagnostic` lists forwarded to `BuildDiagnosticsDockWidget`. Every reload or unload calls `PluginHostBridge::notifyPluginUnloading()` for the reserved playground ID to sweep all virtual buffers, extmarks, commands, keymaps, visualizers, panels, popups, status segments, and diagnostics.

## 4. Integration Boundary
Zero `liblua` linkage in core GridLock; integrates with `PluginPlaygroundSidebarWidget`, `EditorTabManager`, and `MainWindowPluginSurfaces` under `#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_playground_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^plugin_playground_tests$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_playground_tests --print-errorlogs`
