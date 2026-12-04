# Plugin Authoring Guide (Migrated to `docs/plugins/`)

> [!NOTE]
> **Plugin authoring documentation has been split into dedicated language guides under [`docs/plugins/`](plugins/README.md) for GridLock ABI v2.0 (`0x00020000u`).**

## Choose Your Authoring Guide

* **[Plugin API v2.0 Documentation Hub](plugins/README.md)** — Start here for the language comparison matrix, plugin lifecycle diagram, `--config-dir` sandbox testing, Plugin Playground (`-Dplugin_playground=true`), and `--verify-plugin` CI verification.
* **[C99 ABI v2.0 Reference](plugins/c99-api.md)** — Pure-C99 vtable reference, `plugin.map` linker version script, struct version/size handshakes, and buildable C99 example.
* **[C++23 Plugin & Host Extension Guide](plugins/cpp23-api.md)** — `extern "C"` / `noexcept` exception firewalls, `std::expected` & RAII handles, `examples/plugins/domain_mesh_probe/` walkthrough, and Meson/CMake build recipes.
* **[Lua 5.1 / LuaJIT `gl.*` API Reference](plugins/lua-api.md)** — `init.lua` & offline LuaRocks setup, sandbox & watchdog model, complete `gl.*` API tables, live GDB stack/memory inspection, and interactive 2D canvas & heatmap examples.
