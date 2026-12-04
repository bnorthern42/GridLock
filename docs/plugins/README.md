# GridLock Plugin API Documentation (ABI v2.0)

GridLock provides a modular, zero-core-linkage **C99 Plugin ABI v2.0** (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`) with first-class authoring support across **C99**, **C++23**, and **Lua / LuaJIT**.

- **[C99 ABI v2.0 Reference](c99-api.md)** - Complete `gridlock_host_api_t` vtable specification, sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`), memory/threading rules, and a buildable C99 example.
- **[C++23 Plugin & Host Extension Guide](cpp23-api.md)** - `extern "C"` linkage, `std::span` / `std::string_view` / RAII wrappers, exception firewalls, Meson/CMake build recipes, and a complete C++23 plugin example.
- **[Lua 5.1 / LuaJIT `gl.*` API Reference](lua-api.md)** - Optional `plugins/gridlock_lua/` scripting host (`-Dlua=auto|enabled|disabled`), `init.lua` & offline LuaRocks loading, watchdog/sandbox model, every `gl.*` namespace, and working GDB stack + 2D canvas examples.

---

## 1. Architecture Overview

Core `gridlock` never links `liblua` and never exposes Qt6 headers across the plugin boundary. Every native plugin links only against the pure-C99 headers in `include/gridlock/`:

| Header | Sub-table / Role |
| --- | --- |
| `include/gridlock/plugin_api.h` | Root `gridlock_host_api_t`, `gridlock_plugin_descriptor_t`, `gridlock_plugin_init` |
| `include/gridlock/plugin_core_api.h` | `host->core` (`alloc_bytes`, `free_bytes`, `log_message`, paths, trust, `defer_fn`) |
| `include/gridlock/plugin_buf_api.h` | `host->buf` (virtual buffers, line slices, cursor/selection, extmarks) |
| `include/gridlock/plugin_keymap_api.h` | `host->keymap` (commands, modal/chorded keymaps, leader key, editor mode) |
| `include/gridlock/plugin_autocmd_api.h` | `host->autocmd` (priority-ordered, glob-filtered, vetoable hooks) |
| `include/gridlock/plugin_dbg_api.h` | `host->dbg` (rank telemetry, `send_mi_async`, type visualizers, badges, DWARF/memory) |
| `include/gridlock/plugin_ui_api.h` | `host->ui` (panels, 2D retained-mode canvases, heatmaps, popups, status segments, prompts) |
| `include/gridlock/plugin_editor_extras_api.h` | `host->marks_regs` & `host->diag` (marks, registers, namespaced diagnostics) |

Every loaded plugin receives a private `gridlock_host_api_t` copy bound to a unique `PluginBindingContext`. When a plugin is disabled, hot-reloaded, or unloaded, every `IPluginSubsystem` automatically reclaims its panels, floating dialogs, timers, keymaps, autocmds, type visualizers, rank badges, diagnostics, marks, and tracked allocations.

---

## 2. Plugin Lifecycle

1. **Discovery & Trust Gate:** `PluginManager` scans user-global plugins (`<config-dir>/plugins/`) and workspace-local plugins (`<workspace>/.gridlock/plugins/`, gated by SHA-256 trust).
2. **Entry Point (`gridlock_plugin_init`):** GridLock resolves `GRIDLOCK_PLUGIN_INIT_SYMBOL` (`"gridlock_plugin_init"`), validates `out_desc->api_version == GRIDLOCK_PLUGIN_API_VERSION` (`0x00020000u`) and `out_desc->struct_size`, and stores `out_desc->plugin_ctx`.
3. **Runtime Hooks:** GridLock dispatches lifecycle hooks (`on_session_start`, `on_rank_stopped`, `on_session_end`, `on_theme_changed`), subscribed autocmds, registered commands/keymaps, and canvas click/key callbacks.
4. **Teardown (`shutdown`):** Before `QLibrary::unload()`, GridLock calls `out_desc->shutdown(plugin_ctx, host)` and sweeps all subsystem resources owned by the plugin.

---

## 3. Isolated Testing (`--config-dir` & `GRIDLOCK_CONFIG_DIR`)

Test plugins and `init.lua` scripts without touching `~/.config/gridlock`:

```bash
mkdir -p /tmp/gl-sandbox/plugins
cp builddir/plugins/gridlock_lua/libgridlock_lua.so /tmp/gl-sandbox/plugins/
cp plugins/examples/mpi_workflow_lua/init.lua /tmp/gl-sandbox/init.lua

# CLI flag (highest precedence) or environment variable:
./builddir/gridlock --config-dir /tmp/gl-sandbox
GRIDLOCK_CONFIG_DIR=/tmp/gl-sandbox ./builddir/gridlock
```

Precedence order: `--config-dir` > `GRIDLOCK_CONFIG_DIR` > `GRIDLOCK_TEST_CONFIG_DIR` > `~/.config/gridlock`.

---

## 4. Live Plugin Playground (`-Dplugin_playground=true`)

Enable the opt-in **Plugin Playground** for instant, zero-install Lua and C99 iteration:

```bash
meson setup builddir -Dlua=auto -Dplugin_playground=true
ninja -C builddir
./builddir/gridlock --config-dir /tmp/gl-sandbox
```

Open the **`PLAYGROUND`** tab in the left sidebar (`FILES | SYMBOLS | STRINGS | PLAYGROUND`), pick a built-in Lua/C99 starter or blank scratchpad, press **`Ctrl+Shift+R`** (`Run / Reload`) to compile/evaluate in isolation, **`Ctrl+S`** to save to disk, or **`Unload`** to tear down all playground panels, timers, and keymaps cleanly.
