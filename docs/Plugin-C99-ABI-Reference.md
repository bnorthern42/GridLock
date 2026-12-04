# C99 Plugin ABI Reference (Migrated to ABI v2.0)

> [!NOTE]
> **This legacy v1.0 specification has been superseded by GridLock's modular C99 Plugin ABI v2.0 (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`).**
> All canonical API documentation now lives in the [Plugin API v2.0 Hub](Plugin-API-Hub.md).

## Canonical v2.0 Plugin References

* **[Plugin API v2.0 Documentation Hub](Plugin-API-Hub.md)** - Architecture overview, language selection matrix (Lua/LuaJIT vs. C99 vs. C++23), lifecycle diagram, `--config-dir` sandboxing, and `--verify-plugin` CI checks.
* **[C99 ABI v2.0 Reference](Plugin-C99-ABI.md)** - Complete `gridlock_host_api_t` modular sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`), `plugin.map` symbol-hiding linker script, version/size handshake checks, and thread-safety guarantees.
* **[C++23 Plugin & Host Extension Guide](Plugin-CPP23-API.md)** - `extern "C"` boundaries, `noexcept` exception firewalls, `std::expected` / RAII wrappers, `domain_mesh_probe` walkthrough, and Meson/CMake build recipes.
* **[Lua 5.1 / LuaJIT `gl.*` API Reference](Plugin-Lua-API.md)** - Optional Tier-2 Lua scripting host, `init.lua` & offline LuaRocks, GDB/MI async inspection, and retained-mode 2D canvases.

## Migrating from ABI v1.0 to v2.0

| Legacy ABI v1.0 Concept | Modular ABI v2.0 Replacement |
| :--- | :--- |
| Flat host vtable | Modular `gridlock_host_api_t` with sub-tables (`host->core`, `host->buf`, `host->keymap`, `host->autocmd`, `host->dbg`, `host->ui`, `host->marks_regs`, `host->diag`) |
| Legacy v1 entry symbol | `gridlock_plugin_init` (`GRIDLOCK_PLUGIN_INIT_SYMBOL`) with `api_version = 0x00020000u` |
| Monolithic header-only wrapper | Direct pure-C99 headers under `include/gridlock/plugin_*.h` + lightweight C++23 RAII / `std::expected` helpers (see [C++23 Guide](Plugin-CPP23-API.md)) |
| Report-only UI callbacks | Full declarative UI panels (`table`, `tree`, `text`, `custom_buffer`, `canvas`), floating `"popup"` `Qt::Tool` dialogs, 2D draw lists, scalar heatmaps, and click/key callbacks |

See [Plugin Architecture, Lifecycle & Security](Plugin-Architecture-and-Lifecycle.md) for host subsystem internals and [Using Plugins in GridLock](Plugins.md) for installation and trust management.
