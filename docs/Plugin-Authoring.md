# Plugin Authoring Guide

> [!NOTE]
> **Plugin authoring documentation is organized into dedicated language guides under the [Plugin API Hub](Plugin-API-Hub).**

## Choose Your Authoring Guide

* **[Plugin API Hub](Plugin-API-Hub)** - Language comparison matrix, plugin lifecycle diagram, `--config-dir` isolation, Plugin Playground (`-Dplugin_playground=true`), and `--verify-plugin` CI verification.
* **[C99 Plugin ABI Reference](Plugin-C99-ABI)** - Pure-C99 vtable reference, `plugin.map` linker version script, struct version/size handshakes, migration table, and buildable C99 example.
* **[C++23 Plugin Guide](Plugin-CPP23-API)** - `extern "C"` / `noexcept` exception firewalls, `std::expected` & RAII handles, `examples/plugins/domain_mesh_probe/` walkthrough, and Meson/CMake build recipes.
* **[Lua API Hub](Lua-API)** - `init.lua` & offline LuaRocks setup, sandbox & watchdog model, `gl.*` API tables, GDB/MI inspection, and 2D canvas & heatmap examples.
