# GridLock Lua 5.1 / LuaJIT `gl.*` API Hub

GridLock ships an optional Tier-2 scripting host (`plugins/gridlock_lua/libgridlock_lua.so`, configured via `-Dlua=auto|enabled|disabled` / `-DGRIDLOCK_ENABLE_LUA=AUTO|ON|OFF`) compiled strictly against the pure-C99 `v2.x` ABI. When Lua is enabled in CMake or Meson, core `gridlock` also links Lua/LuaJIT for its separate `InitLuaLoader` (`gridlock.*` API); `--no-init-lua` skips only the core loader, not `libgridlock_lua.so`. Place `gl.*`-only scripts under `<config-dir>/plugins/<name>/init.lua` (in a trusted isolated profile for testing) so the core loader does not evaluate them.

See also: [Plugin API Hub](Plugin-API-Hub) · [C99 ABI Reference](Plugin-C99-ABI) · [C++23 Plugin Guide](Plugin-CPP23-API) · [Global `init.lua` Configuration](Init-Lua) · [Using Plugins](Plugins)

---

## Focused Lua API Guides

| Guide | Namespaces Covered |
| :--- | :--- |
| [Lua Editor and Hooks API](Lua-Editor-And-Hooks) | `gl.buf.*`, `gl.keymap.*`, `gl.autocmd.*`, `gl.editor.vim_mode`, `gl.marks.*`, `gl.regs.*`, `gl.diag.*` |
| [Lua Debugger and MPI API](Lua-Debugger-Api) | `gl.dbg.*` / `gl.mpi.*`, tracepoints, async GDB/MI, `ExecuteLua` event arguments, and examples |
| [Lua UI, Panels and Colors API](Lua-Ui-And-Panels) | `gl.ui.*` (declarative panels, 2D retained-mode canvas, heatmaps, popups, status bar, split panes) and `gl.colors.*` |
| [Lua Layout API](Lua-Layout-Api) | `gl.layout.*` / `gl.ui.panes.*` (detachable pane listing, docking area moves, pop-out, and redock) |
| [Lua Git and MCP API](Lua-Git-And-Mcp-Api) | `gl.git.*` (async patch and email workflows, dry-run by default) and `gl.mcp.*` (Model Context Protocol tools and resources) |

---

## 1. Startup, `package.path`, Watchdog & Sandboxing

- **Init Scripts:** Loads `<config-dir>/init.lua` (default `~/.config/gridlock/init.lua`, overridden by `--config-dir` or `GRIDLOCK_CONFIG_DIR`), installed `<config-dir>/plugins/<name>/init.lua`, and optional `<workspace>/.gridlock/init.lua` / `<workspace>/.gridlock/plugins/<name>/init.lua`.
- **Offline LuaRocks (Zero Networking):** Prepends `<config-dir>/lua/?.lua`, `<config-dir>/data/luarocks/share/lua/<abi>/?.lua`, and `<config-dir>/data/luarocks/lib/lua/<abi>/?.so` (matching `5.1` for LuaJIT or `5.4` for PUC Lua) and runs `pcall(require, "luarocks.loader")`.
- **Instruction-Count Watchdog:** Every `lua_pcall` runs under a `1,000,000`-instruction `lua_sethook` timeout guard so infinite loops never freeze the IDE.
- **Untrusted Workspace Sandbox:** Workspace `.gridlock/init.lua` scripts execute in a restricted environment stripping `os.execute`, `os.remove`, `os.rename`, `io.popen`, and `package.loadlib` unless the workspace is explicitly trusted.
- **Hot Reload:** Run **`Reload Lua Configuration`** (`lua.reload_init`) from the Command Palette (`Ctrl+Shift+P`), or iterate live in the `PLAYGROUND` sidebar (`Ctrl+Alt+Shift+R`; `Ctrl+Shift+R` is reserved for Redock).

---

## 2. `gl.api` & `gl.core` (Core Host Paths, Logging & Deferred Timers)

`gl.core` points to the exact same table as `gl.api`, so every entry below is exposed under both namespaces:

| `gl.api` Symbol | `gl.core` Alias | Signature / Parameters | Return / Behavior |
| :--- | :--- | :--- | :--- |
| `gl.api.abi_version` | `gl.core.abi_version` | Constant string | `"5.1"` (LuaJIT / Lua 5.1 ABI) or `"5.4"` (PUC Lua 5.4 ABI). |
| `gl.api.log` | `gl.core.log` | `([level], msg)` where `level` is `"trace" \| "debug" \| "info" \| "warn" \| "error"` (defaults to `"info"` when called as `log(msg)`) | Emits ANSI/OSC-sanitized workstation log. Returns nothing. |
| `gl.api.config_dir` | `gl.core.config_dir` | `()` | Returns active config directory string (`--config-dir` aware). |
| `gl.api.data_dir` | `gl.core.data_dir` | `()` | Returns plugin data directory string. |
| `gl.api.workspace_root` | `gl.core.workspace_root` | `()` | Returns active workspace root directory string. |
| `gl.api.is_workspace_trusted` | `gl.core.is_workspace_trusted` | `()` | Returns boolean workspace SHA-256 trust state. |
| `gl.api.defer_fn` | `gl.core.defer_fn` | `(delay_ms, fn)` or `(fn, [delay_ms])` (`delay_ms >= 0`) | Schedules one-shot `fn()` on the Qt GUI thread after `delay_ms` ms under the watchdog; cancelled automatically on unload/reload. Returns boolean. |
| `gl.api.defer` | `gl.core.defer` | `(delay_ms, fn)` or `(fn, [delay_ms])` | Shorthand alias for `gl.api.defer_fn` / `gl.core.defer_fn`. Returns boolean. |
