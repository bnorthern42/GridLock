# GridLock Plugin Authoring Guide (ABI v2.0 & Lua Host)

GridLock provides a two-tier extensibility architecture modeled after Emacs, Vim, and Neovim while preserving zero mandatory third-party scripting dependencies in core GridLock binaries:

1. **Tier-1 Pure-C99 Native ABI (`v2.0`, `0x00020000u`):** Shared libraries (`.so`, `.dylib`, `.dll`) compiled strictly against `include/gridlock/plugin_api.h` with zero C++ or Qt6 headers.
2. **Tier-2 Optional Lua / LuaJIT Scripting Host (`plugins/gridlock_lua/`):** An optional C++23 plugin (`-Dlua=auto|enabled|disabled`) that embeds LuaJIT (`5.1`) or PUC Lua (`5.4`) and exposes idiomatic `gl.*` bindings directly over the `v2.0` C99 host vtable.

---

## 1. Safe Isolated Testing (`--config-dir` & `GRIDLOCK_CONFIG_DIR`)

You can develop and test plugins without reading or modifying your personal `~/.config/gridlock` directory (`config.toml`, `plugins/`, `init.lua`) by passing `--config-dir <path>` on the command line or setting `GRIDLOCK_CONFIG_DIR`.

**Precedence order:**
1. `--config-dir <path>` CLI flag
2. `GRIDLOCK_CONFIG_DIR` environment variable
3. Default XDG config location (`~/.config/gridlock`)

When `--config-dir` or `GRIDLOCK_CONFIG_DIR` is active:
- `ConfigManager` reads and writes `config.toml`, `workstation.conf`, and `debugger.conf` inside the isolated directory (and skips legacy `~/.config/GridLock/` migration).
- `PluginManager` discovers user-global plugins in `<config-dir>/plugins/`.
- `host->core->get_config_dir()` returns `<config-dir>`, and `host->core->get_data_dir()` returns `<config-dir>/data`.
- `gridlock_lua` loads `<config-dir>/init.lua` and resolves local Lua modules strictly from `<config-dir>/lua/` and `<config-dir>/data/luarocks/` without polluting `XDG_CONFIG_HOME` or desktop Qt themes.

```bash
# Example: test reference C99 and Lua plugins in a disposable sandbox
mkdir -p /tmp/gl-sandbox/plugins
cp builddir/plugins/examples/libsparse_matrix_viz.so /tmp/gl-sandbox/plugins/
cp builddir/plugins/gridlock_lua/libgridlock_lua.so /tmp/gl-sandbox/plugins/
cp plugins/examples/mpi_workflow_lua/init.lua /tmp/gl-sandbox/init.lua

./builddir/gridlock --config-dir /tmp/gl-sandbox
# Or via environment variable:
GRIDLOCK_CONFIG_DIR=/tmp/gl-sandbox ./builddir/gridlock
```

---

## 2. Pure-C99 ABI v2.0 Architecture (`include/gridlock/`)

All native plugins include a single umbrella header, `#include "gridlock/plugin_api.h"`, which aggregates eight pure-C99 sub-table headers:

| Header | Host Vtable Field | Responsibility |
| --- | --- | --- |
| `plugin_core_api.h` | `host->core` | Tracked heap allocation (`alloc_bytes`/`free_bytes`), structured logging (`log_message`), config/data/workspace paths, `is_workspace_trusted`, and GUI-thread `defer_fn` timers. |
| `plugin_buf_api.h` | `host->buf` | Virtual/scratch buffers (`open_virtual`, `close_buffer`), 0-based line slices (`get_lines`/`set_lines`), cursor/selection sync, namespaces, and extmarks (gutter signs, line highlights, inline virtual text). |
| `plugin_keymap_api.h` | `host->keymap` | Command Palette registration (`register_command`), modal/chorded keymaps (`set_keymap` supporting Emacs `C-c m r` and Vim `<leader>mr`), leader key, and editor mode queries. |
| `plugin_autocmd_api.h` | `host->autocmd` | Priority-sorted, glob-filtered, vetoable hooks (`BufReadPost`, `BufWritePre`, `BufWritePost`, `CursorMoved`, `ModeChanged`, `BuildFinished`, `ThemeChanged`, `DebugLaunchPre`, `DebugSessionStart`, `RankStopped`, `BreakpointHit`, `FinalizeDetected`). |
| `plugin_dbg_api.h` | `host->dbg` | Active rank, rank count, rank state, GUI-marshaled async GDB/MI (`send_mi_async`), regex custom `Variables` type visualizers (`register_type_visualizer`), and `ServerRackView` rank badges (`set_rank_badge`). |
| `plugin_ui_api.h` | `host->ui` | Declarative `table`/`tree`/`text`/`custom_buffer` panels (`create_panel`, `update_panel_rows`), anchored floating popups (`open_popup`), clickable status-bar segments (`set_status_segment`), non-blocking `prompt_input`, toasts, and theme queries. |
| `plugin_editor_extras_api.h` | `host->marks_regs` | Cross-file Vim/Emacs-style marks (`set_mark`, `get_mark`, `del_mark`) and named registers (`get_register`, `set_register`). |
| `plugin_editor_extras_api.h` | `host->diag` | Namespaced per-buffer diagnostics (`set_diagnostics`, `clear_diagnostics`) painted with theme-aware wavy underlines in `SourceCodeView` and mirrored into `BuildDiagnosticsDockWidget`. |

### Entry Point & Lifecycle Contract

Every native plugin exports `gridlock_plugin_init`:

```c
#include "gridlock/plugin_api.h"

GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc) {
  if (host == NULL || out_desc == NULL) return GRIDLOCK_ERR_INVALID_ARG;
  if (host->api_version != GRIDLOCK_PLUGIN_API_VERSION ||
      host->struct_size < (uint32_t)sizeof(gridlock_host_api_t)) {
    return GRIDLOCK_ERR_ABI_MISMATCH;
  }

  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;
  out_desc->struct_size = (uint32_t)sizeof(gridlock_plugin_descriptor_t);
  out_desc->reserved_flags = 0u;
  out_desc->plugin_id_utf8 = "org.example.my_plugin";
  out_desc->plugin_name_utf8 = "My GridLock Plugin";
  out_desc->plugin_version_utf8 = "1.0.0";
  out_desc->description_utf8 = "Example pure-C99 v2.0 plugin.";
  return GRIDLOCK_OK;
}
```

**Automatic Cleanup:** Every host subsystem implements `IPluginSubsystem::onPluginUnloading()`. When a plugin is disabled, reloaded, or unloaded, GridLock invokes `out_desc->shutdown` and automatically sweeps any remaining virtual buffers, extmarks, commands, keymaps, autocmds, type visualizers, rank badges, panels, popups, status segments, marks, registers, diagnostics, and tracked `alloc_bytes` heap blocks owned by that plugin.

### Building a Native C99 Plugin

See the complete reference implementation in `plugins/examples/sparse_matrix_viz/sparse_matrix_viz.c`:

```bash
gcc -std=c99 -Wall -Wextra -Werror -pedantic -shared -fPIC \
    -Iinclude plugins/examples/sparse_matrix_viz/sparse_matrix_viz.c \
    -o libsparse_matrix_viz.so
```

You can also validate ABI compliance offline before installing a binary:

```bash
./builddir/gridlock --verify-plugin ./libsparse_matrix_viz.so
```

---

## 3. Optional Lua / LuaJIT Scripting Host (`plugins/gridlock_lua/`)

### Build Configuration

GridLock discovers `luajit` first and falls back to `lua-5.4` / `lua5.4` / `lua`:

```bash
# Auto-detect LuaJIT or Lua 5.4 (default)
meson setup builddir -Dlua=auto

# Require Lua/LuaJIT
meson setup builddir -Dlua=enabled

# Minimal HPC build with zero Lua dependency
meson setup builddir -Dlua=disabled
```

Core `gridlock` never links `liblua`. Only `plugins/gridlock_lua/libgridlock_lua.so` links Lua, and `PluginManager` loads native plugins with `RTLD_GLOBAL` (`QLibrary::ExportExternalSymbolsHint`) so locally installed native C `.so` LuaRocks modules resolve Lua C API symbols cleanly.

### Idiomatic `gl.*` API Overview

- **`gl.api`**: `log(level, msg)`, `config_dir()`, `data_dir()`, `workspace_root()`, `is_workspace_trusted()`, `defer(delay_ms, fn)`, `abi_version` (`"5.1"` or `"5.4"`).
- **`gl.buf`**: `open_buffer(uri, title, opts)`, `close_buffer(buf_id)`, `active()`, `line_count(buf_id)`, `get_lines(buf_id, start, end)`, `set_lines(buf_id, start, end, lines)`, `get_cursor(buf_id)`, `set_cursor(buf_id, line, col)`, `create_namespace(name)`, `set_extmark(buf_id, ns_id, opts)`, `clear_namespace(buf_id, ns_id)`.
- **`gl.keymap`**: `register_command(id, title, fn, desc)`, `set(mode, lhs, rhs_cmd_or_fn, opts)`, `del(mode, lhs, buf_id)`.
- **`gl.autocmd`**: `create(event_name, { pattern, priority, group, callback })`, `delete(hook_id)`.
- **`gl.dbg` / `gl.mpi`**: `active_rank()`, `rank_count()`, `rank_state(rank)`, `send_mi_async(rank, cmd, fn)`, `register_type_visualizer({ id, type_regex, priority, format })`, `set_rank_badge(rank, text, severity, tooltip)`, `clear_rank_badge(rank)`.
- **`gl.ui`**: `create_panel(opts_or_title, location, kind)`, `create_canvas(title, location)`, `update_panel_rows(panel_id, rows)`, `close_panel(panel_id)`, `canvas_draw(panel_id, cmds)`, `canvas_heatmap(panel_id, grid, opts)`, `canvas_blit(panel_id, rgba_bytes, width, height)`, `canvas_on_click(panel_id, fn)`, `open_popup(opts)`, `close_popup(popup_id)`, `set_status_segment(id, text, opts)`, `remove_status_segment(id)`, `prompt_input(opts, fn)`.
- **`gl.marks`, `gl.regs`, `gl.diag`**: `gl.marks.set/get/del`, `gl.regs.get/set`, `gl.diag.set/clear`.

#### 2D Retained-Mode Canvas, Heatmaps & Floating Overlays

Both C99 (`GRIDLOCK_PANEL_CANVAS` + `canvas_submit_commands`, `canvas_blit_scalar_grid`, `canvas_blit_rgba`, `canvas_set_click_handler`) and Lua plugins can render interactive 2D plots, colormapped scalar heatmaps (`viridis`, `plasma`, `coolwarm`, `grayscale`), and RGBA8888 framebuffers in `"bottom"`, `"right"`, or floating `"popup"` (`Qt::Tool` overlay) containers with wheel zoom, drag pan, double-click view reset, and click callbacks:

```lua
local cid = gl.ui.create_canvas("Stack Memory Inspector", "popup")
gl.ui.canvas_heatmap(cid, {
  { 0.0, 0.25, 0.50, 0.75 },
  { 0.1, 0.40, 0.70, 1.00 },
}, { vmin = 0.0, vmax = 1.0, colormap = "viridis" })
gl.ui.canvas_draw(cid, {
  { op = "polyline", points = { {0, 0}, {1, 1}, {2, 0.5}, {3, 1.5} }, color = "#38bdf8", width = 2 },
  { op = "text", x = 0.2, y = 0.3, text = "Residual", color = "#e2e8f0", font_pt = 9 },
})
gl.ui.canvas_on_click(cid, function(wx, wy, row, col, btn)
  gl.api.log("info", string.format("Clicked cell [%d, %d] (%.2f, %.2f) btn=%d", row, col, wx, wy, btn))
end)
```

Run **`Reload Lua Configuration`** (`lua.reload_init`) from the Command Palette (`Ctrl+Shift+P`) to cleanly tear down script-created resources and reload `init.lua` without restarting GridLock.

See `plugins/examples/mpi_workflow_lua/init.lua` for a complete MPI telemetry pack using `gl.buf`, `gl.keymap`, `gl.autocmd`, and `gl.ui`.

---

## 4. Offline LuaRocks Path Setup (Zero Networking)

GridLock never performs HTTP requests, automatic package downloads, or `luarocks search` calls. On startup, `gridlock_lua` prepends local directories to `package.path` and `package.cpath` matching the active Lua ABI (`5.1` for LuaJIT, `5.4` for PUC Lua 5.4) and runs `pcall(require, "luarocks.loader")`:

| Purpose | Standard Directory | Isolated `--config-dir` Directory |
| --- | --- | --- |
| User init script | `~/.config/gridlock/init.lua` | `<config-dir>/init.lua` |
| User Lua modules | `~/.config/gridlock/lua/?.lua` | `<config-dir>/lua/?.lua` |
| Offline LuaRocks Lua tree | `~/.local/share/gridlock/luarocks/share/lua/<abi>/?.lua` | `<config-dir>/data/luarocks/share/lua/<abi>/?.lua` |
| Offline LuaRocks C modules | `~/.local/share/gridlock/luarocks/lib/lua/<abi>/?.so` | `<config-dir>/data/luarocks/lib/lua/<abi>/?.so` |

To stage rocks offline on a build host and copy them to an air-gapped cluster:

```bash
luarocks --tree ~/.local/share/gridlock/luarocks install <rock-file>.src.rock --only-sources=""
```

---

## 5. Workspace Trust & Execution Safety

1. **SHA-256 Workspace Binary Gating:** Shared libraries inside `<workspace>/.gridlock/plugins/` are hashed before `dlopen()`. Untrusted binaries are never loaded, preventing ELF `.init_array` constructors from executing without explicit user approval in **Preferences -> Plugins**.
2. **Untrusted Workspace Lua Sandbox:** Before running `<workspace>/.gridlock/init.lua`, `gridlock_lua` queries `core->is_workspace_trusted()`. Unapproved workspace scripts run inside an isolated environment table with `os.execute`, `os.remove`, `os.rename`, `os.exit`, `io.popen`, `io.open`, `package.loadlib`, `dofile`, and `loadfile` stripped.
3. **Instruction-Count Watchdog:** Every top-level Lua script load and callback invocation (`lua_pcall`) runs under a `lua_sethook(..., LUA_MASKCOUNT, 1000000)` budget. Infinite loops (`while true do end`) abort cleanly with a logged error diagnostic instead of freezing the IDE.

---

## Related Guides

- [Plugin Architecture and Lifecycle](Plugin-Architecture-and-Lifecycle)
- [Plugin C99 ABI Reference](Plugin-C99-ABI-Reference)
- [Configuration and Customization](Configuration-and-Customization)
