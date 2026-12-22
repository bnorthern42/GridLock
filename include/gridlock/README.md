# GridLock Native C99 Plugin ABI v2.0 (`include/gridlock/`)

## 1. Purpose & C99 Sub-Table Mapping
Defines the pure-C99, zero-dependency `v2.0` extensibility contract (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`, exported symbol `gridlock_plugin_init`) between GridLock and native `.so`/`.dylib`/`.dll` or embedded language runtimes:
- `plugin_api.h`: Root `gridlock_host_api_t` vtable and `gridlock_plugin_descriptor_t`.
- `plugin_core_api.h`: `gridlock_core_api_t` (tracked heap allocation, structured logging, config/data/workspace paths, trust checks, and GUI-thread `defer_fn` timers).
- `plugin_buf_api.h`: `gridlock_buf_api_t` (`gridlock://...` virtual/scratch buffers, line slices, cursor/selection control, and namespaced extmarks).
- `plugin_keymap_api.h`: `gridlock_keymap_api_t` (palette commands and modal/chorded Emacs `C-c m r` / Vim `<leader>mr` keymaps).
- `plugin_autocmd_api.h`: `gridlock_autocmd_api_t` (ordered and vetoable lifecycle hooks such as `BufWritePre` and `ThemeChanged`).
- `plugin_dbg_api.h`, `plugin_ui_api.h`, `plugin_editor_extras_api.h`: Milestone 2 sub-tables (`dbg`, `ui`, `marks_regs`, `diag` pointers are `NULL` in Milestone 1).

## 2. Key Classes, Virtual Overrides & Containers
Pure-C99 ABI vtable and descriptor structs (`gridlock_host_api_t`, `gridlock_plugin_descriptor_t`, `gridlock_core_api_t`, `gridlock_buf_api_t`, `gridlock_keymap_api_t`, `gridlock_autocmd_api_t`, `gridlock_dbg_api_t`, `gridlock_ui_api_t`, `gridlock_marks_regs_api_t`, `gridlock_diag_api_t`), each carrying an explicit `struct_size` (and `api_version` on root handshake structs) so the host loader rejects `v1.0` (`0x00010000u`) or undersized descriptors cleanly before dereferencing trailing fields.

## 3. Thread-Affinity & Lifecycle Guarantees
All borrowed `const char*` inputs and event payload strings are valid strictly for the synchronous duration of the call; caller-owned output buffers follow `(out_utf8, cap, out_len)` sizing with `GRIDLOCK_ERR_BUFFER_TOO_SMALL` retry support.

## 4. Integration Boundary
Headers under `include/gridlock/` compile cleanly under `gcc -std=c99 -Wall -Wextra -Werror -pedantic` with zero C++ or Qt includes and are routed at runtime by `src/core/plugins/PluginHostBridge`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `bazel build //...` (compile check; `plugin_abi_tests`, `plugin_abi_v2_tests`, and `struct_layouts_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(plugin_abi_tests|plugin_abi_v2_tests|struct_layouts_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir plugin_abi_tests plugin_abi_v2_tests struct_layouts_tests --print-errorlogs`
