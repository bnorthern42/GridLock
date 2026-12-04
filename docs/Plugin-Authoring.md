# Plugin Authoring Guide (Migrated to `docs/plugins/`)

> [!NOTE]
> **Plugin authoring documentation has been split into dedicated language guides under the [Plugin API v2.0 Hub](Plugin-API-Hub.md) for GridLock ABI v2.0 (`0x00020000u`).**

## Choose Your Authoring Guide

* **[Plugin API v2.0 Documentation Hub](Plugin-API-Hub.md)** - Start here for the language comparison matrix, plugin lifecycle diagram, `--config-dir` sandbox testing, Plugin Playground (`-Dplugin_playground=true`), and `--verify-plugin` CI verification.
* **[C99 ABI v2.0 Reference](Plugin-C99-ABI.md)** - Pure-C99 vtable reference, `plugin.map` linker version script, struct version/size handshakes, and buildable C99 example.
* **[C++23 Plugin & Host Extension Guide](Plugin-CPP23-API.md)** - `extern "C"` / `noexcept` exception firewalls, `std::expected` & RAII handles, `examples/plugins/domain_mesh_probe/` walkthrough, and Meson/CMake build recipes.
* **[Lua 5.1 / LuaJIT `gl.*` API Reference](Plugin-Lua-API.md)** - `init.lua` & offline LuaRocks setup, sandbox & watchdog model, complete `gl.*` API tables, live GDB stack/memory inspection, and interactive 2D canvas & heatmap examples.
