# C99 Plugin ABI Reference (Legacy Redirect)

> [!NOTE]
> **This legacy specification has been superseded by GridLock's modular C99 Plugin ABI.**
> All canonical API documentation and the v1.0 migration table now live in the [Plugin API Hub](Plugin-API-Hub) and [C99 Plugin ABI Reference](Plugin-C99-ABI).

## Canonical Plugin References

* **[Plugin API Hub](Plugin-API-Hub)** - Architecture overview, language selection matrix (Lua/LuaJIT vs. C99 vs. C++23), lifecycle diagram, `--config-dir` isolation, and `--verify-plugin` CI checks.
* **[C99 Plugin ABI Reference](Plugin-C99-ABI)** - Complete `gridlock_host_api_t` modular sub-tables, `plugin.map` symbol-hiding linker script, version/size handshake checks, thread-safety guarantees, and v1.0 -> v2.x migration table.
* **[C++23 Plugin Guide](Plugin-CPP23-API)** - `extern "C"` boundaries, `noexcept` exception firewalls, `std::expected` / RAII wrappers, and Meson/CMake build recipes.
* **[Lua API Hub](Lua-API)** - Optional Tier-2 Lua scripting host, `init.lua`, tracepoints, GDB/MI inspection, and retained-mode 2D canvases.

See [Plugin Architecture, Lifecycle & Security](Plugin-Architecture-and-Lifecycle) for host subsystem internals and [Using Plugins in GridLock](Plugins) for installation and trust management.
