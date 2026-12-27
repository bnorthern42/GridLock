# GridLock Native C99 Plugin ABI v2.2 (`include/gridlock/`)

## 1. Purpose & Header Inventory
Defines the pure-C99, zero-dependency ABI v2.2 extensibility contract (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020002u`, exported symbol `gridlock_plugin_init`) between GridLock and native `.so`/`.dylib`/`.dll` plugins or embedded scripting hosts, plus an optional header-only C++23 convenience wrapper:

- `plugin_api.h`: Root `gridlock_host_api_t` vtable (`184` bytes on LP64) and `gridlock_plugin_descriptor_t` (`192` bytes).
- `plugin_core_api.h`: `gridlock_core_api_t` (status codes, ABI version macros, tracked heap allocation, structured logging, config/data/workspace paths, trust checks, and GUI-thread `defer_fn` timers).
- `plugin_buf_api.h`: `gridlock_buf_api_t` (`gridlock://...` virtual/scratch buffers, line slices, cursor/selection control, inlay hints, virtual lines, and namespaced extmarks).
- `plugin_keymap_api.h`: `gridlock_keymap_api_t` (Command Palette commands, modal/chorded Emacs/Vim keymaps, and editor mode control).
- `plugin_autocmd_api.h`: `gridlock_autocmd_api_t` (priority-ordered and vetoable lifecycle hooks such as `BufWritePre`, `RankStopped`, and `ThemeChanged`).
- `plugin_dbg_api.h`: `gridlock_dbg_api_t` (rank telemetry, async MI dispatch, expression eval, memory I/O, type queries, breakpoints, EventPoints, Timepoints, MPI collectives, custom type visualizers, and rank badges).
- `plugin_ui_api.h`: `gridlock_ui_api_t` (declarative table/tree/text/canvas panels, retained 2D draw/heatmap/RGBA blits, floating popups, status segments, prompts, toasts, theme queries, and structured events).
- `plugin_editor_extras_api.h`: `gridlock_marks_regs_api_t` and `gridlock_diag_api_t` (cross-file marks, named registers, and namespaced buffer diagnostics).
- `plugin_mcp_api.h`: `gridlock_mcp_api_t` (Model Context Protocol tool and resource registration with bounded 256 KiB payloads).
- `plugin_lang_api.h`: `gridlock_lang_api_t` (ABI v2.2 semantic highlight spans, embedded language injections, fold ranges, and hierarchical AST outline entries).
- `plugin_ide_api.h`: `gridlock_ide_api_t` (ABI v2.2 pure-C99 IDE provider hooks: build systems, refactor providers, declarative stdio LSP server profiles, code formatters, file-tree icons, language metadata, and compiler/tool diagnostic parsers).
- `plugin_cpp_helpers.hpp`: Optional header-only C++23 wrapper (`gridlock::plugin::HostView`, `std::expected`, `catchToStatus` exception firewall, and typed registration helpers) layered strictly over `plugin_api.h` with zero Qt or internal GridLock dependencies.

## 2. Architecture

Arrows below represent the root `gridlock_host_api_t` vtable pointers exposed to native plugins at `gridlock_plugin_init`.

```mermaid
flowchart LR
  Plugin["Native C99 / C++23 Plugin"] --> Init["gridlock_plugin_init"]
  Init --> Host["gridlock_host_api_t (plugin_api.h)"]
  Host --> Core["core (plugin_core_api.h)"]
  Host --> Buf["buf (plugin_buf_api.h)"]
  Host --> Keymap["keymap (plugin_keymap_api.h)"]
  Host --> Autocmd["autocmd (plugin_autocmd_api.h)"]
  Host --> Dbg["dbg (plugin_dbg_api.h)"]
  Host --> Ui["ui (plugin_ui_api.h)"]
  Host --> Extras["marks_regs & diag (plugin_editor_extras_api.h)"]
  Host --> Mcp["mcp (plugin_mcp_api.h)"]
  Host --> Lang["lang (plugin_lang_api.h)"]
  Host --> Ide["ide (plugin_ide_api.h)"]
```

## 3. Versioning, Thread-Affinity & Lifecycle Guarantees
Every root and sub-table struct carries an explicit `struct_size` (and `api_version` on root handshake structs) so `PluginManager` rejects ABI v1.x (`0x00010000u`) or undersized descriptors cleanly before dereferencing trailing fields while keeping v2.0/v2.1 plugins binary-compatible. All borrowed `const char*` inputs and event payload strings are valid strictly for the synchronous duration of the call; caller-owned output buffers follow `(out_utf8, cap, out_len)` sizing with `GRIDLOCK_ERR_BUFFER_TOO_SMALL` retry support, and ABI v2.2 sink callbacks copy payloads immediately.

## 4. Integration Boundary
All `.h` headers under `include/gridlock/` compile strictly under `cc -std=c99 -Wall -Wextra -Wpedantic -Werror` with zero C++ or Qt includes and are assembled at runtime by `src/core/plugins/PluginHostBridge.cpp`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:plugin_abi_tests //:plugin_abi_v2_tests //:test_plugin_abi_v22_ide_hooks //:struct_layouts_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_tests|plugin_abi_v2_tests|test_plugin_abi_v22_ide_hooks|struct_layouts_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_tests plugin_abi_v2_tests test_plugin_abi_v22_ide_hooks struct_layouts_tests --print-errorlogs`
