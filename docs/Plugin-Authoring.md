# Plugin Authoring Guide

> [!NOTE]
> **Plugin authoring documentation is organized into dedicated language guides under the [Plugin API v2.0 Hub](Plugin-API-Hub) (`0x00020000u`).**

## Choose Your Authoring Guide

* **[Plugin API v2.0 Documentation Hub](Plugin-API-Hub)** - Language comparison matrix, plugin lifecycle diagram, `--config-dir` sandbox testing, Plugin Playground (`-Dplugin_playground=true`), and `--verify-plugin` CI verification.
* **[C99 ABI v2.0 Reference](Plugin-C99-ABI)** - Pure-C99 vtable reference, `plugin.map` linker version script, struct version/size handshakes, and buildable C99 example.
* **[C++23 Plugin & Host Extension Guide](Plugin-CPP23-API)** - `extern "C"` / `noexcept` exception firewalls, `std::expected` & RAII handles, `examples/plugins/domain_mesh_probe/` walkthrough, and Meson/CMake build recipes.
* **[Lua 5.1 / LuaJIT `gl.*` API Reference](Plugin-Lua-API)** - `init.lua` & offline LuaRocks setup, sandbox & watchdog model, complete `gl.*` API tables (`gl.dbg.eval`, `gl.dbg.add_breakpoint` tracepoints, `AnchorStore` extmarks), live GDB stack/memory inspection, and 2D canvas & heatmap examples.
