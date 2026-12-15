# C99 Plugin ABI Reference (Migrated to ABI v2.0)

> [!NOTE]
> **This legacy v1.0 specification has been superseded by GridLock's modular C99 Plugin ABI v2.0 (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`).**
> All canonical API documentation now lives in the [Plugin API v2.0 Hub](Plugin-API-Hub).

## Canonical v2.0 Plugin References

* **[Plugin API v2.0 Documentation Hub](Plugin-API-Hub)** - Architecture overview, language selection matrix (Lua/LuaJIT vs. C99 vs. C++23), lifecycle diagram, `--config-dir` sandboxing, and `--verify-plugin` CI checks.
* **[C99 ABI v2.0 Reference](Plugin-C99-ABI)** - Complete `gridlock_host_api_t` modular sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`), `plugin.map` symbol-hiding linker script, version/size handshake checks, and thread-safety guarantees.
* **[C++23 Plugin & Host Extension Guide](Plugin-CPP23-API)** - `extern "C"` boundaries, `noexcept` exception firewalls, `std::expected` / RAII wrappers, `domain_mesh_probe` walkthrough, and Meson/CMake build recipes.
* **[Lua 5.1 / LuaJIT `gl.*` API Reference](Plugin-Lua-API)** - Optional Tier-2 Lua scripting host, `init.lua` & offline LuaRocks, tracepoints, GDB/MI async inspection, and retained-mode 2D canvases.

## Migrating from ABI v1.0 to v2.0

| Legacy ABI v1.0 Concept | Modular ABI v2.0 Replacement |
| :--- | :--- |
| Flat host vtable | Modular `gridlock_host_api_t` with sub-tables (`host->core`, `host->buf`, `host->keymap`, `host->autocmd`, `host->dbg`, `host->ui`, `host->marks_regs`, `host->diag`) |
| Legacy v1 entry symbol | `gridlock_plugin_init` (`GRIDLOCK_PLUGIN_INIT_SYMBOL`) with `api_version = 0x00020000u` |
| Monolithic header-only wrapper | Direct pure-C99 headers under `include/gridlock/plugin_*.h` + lightweight C++23 RAII / `std::expected` helpers (see [C++23 Guide](Plugin-CPP23-API)) |
| Report-only UI callbacks | Full declarative UI panels (`table`, `tree`, `text`, `custom_buffer`, `canvas`), floating `"popup"` `Qt::Tool` dialogs, 2D draw lists, scalar heatmaps, and click/key callbacks |

## v0.17 Editor, Split-Pane & QtAwesome Additions (ABI `v2.0`)

All additions preserve `GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`, `0 B` implicit LP64 padding, and `void* _reserved[12]` on every vtable:

- **`gridlock_buf_api_t` (`include/gridlock/plugin_buf_api.h`):** `set_fold_state`, `toggle_fold_at`, `add_inlay_hint` (`gridlock_inlay_hint_desc_t`, 1-based line coordinates, plugin-namespace tagged), `clear_inlay_hints` (`0` clears only the calling plugin's hints), `insert_snippet`, and `format_buffer`.
- **`gridlock_ui_api_t` (`include/gridlock/plugin_ui_api.h`):** `get_active_pane_id`, `split_pane`, `focus_pane`, `close_pane`, plus `fa_icon_code` on `gridlock_panel_desc_t` and `gridlock_status_segment_desc_t`.
- **`gridlock_keymap_api_t` (`include/gridlock/plugin_keymap_api.h`):** `fa_icon_code` on `gridlock_command_desc_t`, `register_chord_group`, and `set_snippet_keymap`.
- **`gridlock_autocmd_api_t` (`include/gridlock/plugin_autocmd_api.h`):** `GRIDLOCK_EVENT_PANE_FOCUS_CHANGED` and `uint64_t pane_id` on `gridlock_autocmd_event_t`.

See [Plugin Architecture, Lifecycle & Security](Plugin-Architecture-and-Lifecycle) for host subsystem internals and [Using Plugins in GridLock](Plugins) for installation and trust management.
