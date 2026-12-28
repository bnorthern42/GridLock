# GridLock Plugin API Documentation (ABI v2.2, Pre-1.0)

GridLock provides a modular, pure-C99 **Plugin ABI v2.2** (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020002u`, `MAJOR == 2`, `MINOR == 2`, entry symbol `gridlock_plugin_init`) with authoring support across **C99**, **C++23**, and **Lua / LuaJIT**, plus a complete pure-C99 language-pack starter template under [`plugins/examples/lang_pack_template/`](../plugins/examples/lang_pack_template/README.md).

> [!NOTE]
> **Pre-1.0 ABI Caveat:** Core `v2.0`/`v2.1` sub-tables maintain backward compatibility (`MAJOR == 2`), while newly added `v2.2` hooks (`host->lang` and `host->ide`) are pre-1.0 and may still be refined before GridLock `1.0`. Direct `MemView` hex-cell painting and overlay hooks remain internal to core C++; plugins inspect or modify target memory through `host->dbg->read_memory` / `write_memory` and render custom views via `host->ui` panels and retained-mode 2D canvases.

- **[C99 ABI v2.2 Reference](Plugin-C99-ABI)** - Complete `gridlock_host_api_t` vtable specification across all 11 sub-tables (`core`, `buf`, `keymap`, `autocmd`, `dbg`, `ui`, `marks_regs`, `diag`, `mcp`, `lang`, `ide`), `plugin.map` symbol hiding, version/size handshakes, threading guarantees, and buildable C99 examples.
- **[C++23 Plugin & Host Extension Guide](Plugin-CPP23-API)** - `extern "C"` linkage, `noexcept` exception firewalls, `std::expected` / `std::span` / RAII wrappers, `domain_mesh_probe` walkthrough, and Meson/CMake build recipes.
- **[Lua 5.1 / LuaJIT `gl.*` API Reference](Lua-API)** - Optional `plugins/gridlock_lua/` scripting host (`-Dlua=auto|enabled|disabled`), `init.lua` & offline LuaRocks loading, watchdog/sandbox model, complete `gl.*` parameter tables (`gl.dbg.eval`, `gl.dbg.add_breakpoint` tracepoints, `AnchorStore` extmarks), and live GDB stack/memory + 2D heatmap examples.

---

## 1. Quick Decision Matrix: Lua / LuaJIT vs. C99 vs. C++23

| Criterion | Lua / LuaJIT (`gl.*`) | Pure C99 (`plugin_api.h`) | C++23 (`extern "C"`) |
| :--- | :--- | :--- | :--- |
| **Best For** | Rapid workflow automation, keymaps, autocmds, live GDB/MI HUDs, 2D canvas prototypes, `init.lua` workstation configs | Minimal-dependency binary plugins, Rust/Zig/Fortran FFI targets, strict ABI-only scientific probes | Complex HPC/solver extensions (HDF5, VTK, Eigen, PETSc/MFEM), RAII resource management, high-throughput memory parsing |
| **Build Step** | None (hot-reload via `lua.reload_init` or `Ctrl+Alt+Shift+R` in Playground) | `cc -std=c99 -shared -fPIC` | Meson / CMake / Make (`-std=c++23`) |
| **Core Linkage** | `gl.*` runs via optional `libgridlock_lua.so`; core `InitLuaLoader` links Lua separately in CMake/Meson | Zero Qt 6 / zero C++ stdlib linkage | Zero Qt 6 linkage (`noexcept` C99 boundary) |
| **Safety Guardrails** | `1,000,000`-instruction watchdog + untrusted workspace sandbox | Host boundary validation + `alloc_bytes` leak tracking | Host boundary validation + `std::expected` / `noexcept` firewall |
| **Distribution** | Single `init.lua` or `~/.config/gridlock/lua/` modules | Prebuilt `.so`/`.dylib`/`.dll` or Git repo via `plugins.toml` | Prebuilt `.so`/`.dylib`/`.dll` or Git repo via `plugins.toml` |

---

## 2. Modular Header Map (`include/gridlock/`)

Native plugins compile strictly against the pure-C99 headers in `include/gridlock/` with zero Qt 6 headers across the plugin boundary. (Core `gridlock` only links Lua/LuaJIT in CMake/Meson when enabled for `InitLuaLoader`; the `gl.*` host stays in `libgridlock_lua.so`.)

| Header | Sub-table / Role |
| :--- | :--- |
| `include/gridlock/plugin_api.h` | Root `gridlock_host_api_t`, `gridlock_plugin_descriptor_t`, `gridlock_plugin_init` |
| `include/gridlock/plugin_core_api.h` | `host->core` (`alloc_bytes`, `free_bytes`, `log_message`, paths, trust, `defer_fn`) |
| `include/gridlock/plugin_buf_api.h` | `host->buf` (virtual buffers, line slices, cursor/selection, extmarks) |
| `include/gridlock/plugin_keymap_api.h` | `host->keymap` (commands, modal/chorded keymaps, leader key, editor mode) |
| `include/gridlock/plugin_autocmd_api.h` | `host->autocmd` (priority-ordered, glob-filtered, vetoable hooks) |
| `include/gridlock/plugin_dbg_api.h` | `host->dbg` (rank telemetry, `send_mi_async`, type visualizers, badges, DWARF/memory) |
| `include/gridlock/plugin_ui_api.h` | `host->ui` (panels, 2D retained-mode canvases, heatmaps, popups, status segments, prompts) |
| `include/gridlock/plugin_editor_extras_api.h` | `host->marks_regs` & `host->diag` (marks, registers, namespaced diagnostics) |
| `include/gridlock/plugin_mcp_api.h` | `host->mcp` (namespaced MCP tools and `gridlock://plugin/...` resources) |
| `include/gridlock/plugin_lang_api.h` | `host->lang` (**ABI v2.2**: semantic highlight spans, embedded language injections, fold ranges, AST outline entries) |
| `include/gridlock/plugin_ide_api.h` | `host->ide` (**ABI v2.2**: build-system providers, refactor providers, declarative LSP server profiles, code formatters, file-tree icons, language metadata, compiler diagnostic parsers) |
| `include/gridlock/plugin_cpp_helpers.hpp` | Optional header-only C++23 wrapper over `<gridlock/plugin_api.h>` (`std::expected`, `std::span`, RAII, `noexcept` firewalls) |

---

## 3. Plugin Lifecycle

```mermaid
sequenceDiagram
  participant Host as GridLock (PluginManager + PluginHostBridge)
  participant Plug as Plugin (.so / init.lua)
  participant Sub as IPluginSubsystems (buf, keymap, autocmd, dbg, ui, core)

  Host->>Plug: 1. init: gridlock_plugin_init(host, &out_desc)
  Plug-->>Host: Populate api_version (0x00020002u / major 2), metadata, plugin_ctx, shutdown
  Plug->>Sub: 2. register: commands, keymaps, autocmds, visualizers, panels/canvases
  loop Active Session
    Sub->>Plug: 3. dispatch: autocmd / keymap / command / MI reply / canvas click & key / defer_fn
    Plug->>Sub: Update panels, extmarks, diagnostics, badges, or canvas draw lists
  end
  Host->>Plug: 4. shutdown: on_session_end() -> shutdown(plugin_ctx, host)
  Host->>Sub: Sweep numericPluginId (close panels/popups, cancel timers, reclaim leaks)
  Host->>Plug: QLibrary::unload()
```

Every loaded plugin receives a private `gridlock_host_api_t` copy bound to a unique `PluginBindingContext`. When a plugin is disabled, hot-reloaded, or unloaded, every `IPluginSubsystem` automatically reclaims its panels, floating dialogs, timers, keymaps, autocmds, type visualizers, rank badges, diagnostics, marks, and tracked allocations.

---

## 4. Isolated Testing (`--config-dir`) & `--verify-plugin` CI Gate

### Isolated Configuration (`--config-dir` & `GRIDLOCK_CONFIG_DIR`)

Test **trusted** native plugins and `init.lua` scripts without touching `~/.config/gridlock`:

```bash
mkdir -p /tmp/gl-sandbox/plugins/mpi_workflow_lua
cp builddir/plugins/gridlock_lua/libgridlock_lua.so /tmp/gl-sandbox/plugins/
cp plugins/examples/mpi_workflow_lua/init.lua /tmp/gl-sandbox/plugins/mpi_workflow_lua/init.lua

# CLI flag (highest precedence) or environment variable:
./builddir/gridlock --config-dir /tmp/gl-sandbox
GRIDLOCK_CONFIG_DIR=/tmp/gl-sandbox ./builddir/gridlock
```

Precedence order: `--config-dir` > `GRIDLOCK_CONFIG_DIR` > `GRIDLOCK_TEST_CONFIG_DIR` > `~/.config/gridlock`. Note that `--config-dir` isolates configuration files only (it is not an OS security sandbox), and `gl.*`-only plugin scripts belong under `plugins/<name>/init.lua` so the core `InitLuaLoader` does not evaluate them.

### Headless CI Conformance Gate (`--verify-plugin`)

> [!WARNING]
> **Native code execution:** Only verify plugin binaries you **trust**. `gridlock --verify-plugin <path.so>` loads the native shared library (`QLibrary::load`) and executes `gridlock_plugin_init` with a mock 2-rank session. It is **not** a security sandbox.

```bash
# Example GitHub Actions / GitLab CI verification step (trusted plugin binary only):
QT_QPA_PLATFORM=offscreen gridlock --verify-plugin ./build/libmy_plugin.so
```

`--verify-plugin` exits `0` (`[PASS]`) only when all four gates pass (`exit 1` on `[FAIL]`):
1. **Symbol Hygiene:** Resolves `gridlock_plugin_init` and warns on extra global `STT_FUNC` or `STB_GNU_UNIQUE` symbols that prevent clean `dlclose()` hot-reloading.
2. **ABI v2.x Handshake:** Validates `GRIDLOCK_API_VERSION_MAJOR(out_desc->api_version) == 2` (current headers are `v2.2` / `0x00020002u`), `struct_size`, and non-empty UTF-8 metadata (`plugin_id_utf8`, `plugin_name_utf8`, `plugin_version_utf8`).
3. **Registration Validation:** Verifies commands, keymaps, visualizers, and PCRE2 regexes commit cleanly.
4. **Dry-Run Lifecycle & Zero Leaks:** Runs `init` -> `on_session_start(2)` -> `on_session_end()` -> `shutdown()` and fails if `outstandingAllocBytes() != 0`.

---

## 5. Live Plugin Playground (`-Dplugin_playground=true`)

Enable the opt-in **Plugin Playground** for instant, zero-install Lua and C99 iteration:

```bash
meson setup builddir -Dlua=auto -Dplugin_playground=true
ninja -C builddir
./builddir/gridlock --config-dir /tmp/gl-sandbox
```

Open the **`PLAYGROUND`** tab in the left sidebar (`FILES | SYMBOLS | STRINGS | PLAYGROUND`), pick a built-in Lua/C99 starter or blank scratchpad, press **`Ctrl+Alt+Shift+R`** (`Run / Reload`) to compile/evaluate in isolation, **`Ctrl+S`** to save to disk, or **`Unload`** to tear down all playground panels, timers, and keymaps cleanly.
