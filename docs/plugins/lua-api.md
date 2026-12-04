# GridLock Lua 5.1 / LuaJIT `gl.*` API Reference

GridLock ships an optional Tier-2 scripting host (`plugins/gridlock_lua/libgridlock_lua.so`, configured via `-Dlua=auto|enabled|disabled`) compiled strictly against the pure-C99 `v2.0` ABI. Core `gridlock` has zero `liblua` dependency.

---

## 1. Startup, `package.path`, Watchdog & Sandboxing

- **Init Scripts:** Loads `<config-dir>/init.lua` (default `~/.config/gridlock/init.lua`) and optional `<workspace>/.gridlock/init.lua`.
- **Offline LuaRocks (Zero Networking):** Prepends `<config-dir>/lua/?.lua`, `<config-dir>/data/luarocks/share/lua/<abi>/?.lua`, and `<config-dir>/data/luarocks/lib/lua/<abi>/?.so` (matching `5.1` for LuaJIT or `5.4` for PUC Lua) and runs `pcall(require, "luarocks.loader")`.
- **Instruction-Count Watchdog:** Every `lua_pcall` runs under a `1,000,000`-instruction `lua_sethook` timeout guard so infinite loops never freeze the IDE.
- **Untrusted Workspace Sandbox:** Workspace `.gridlock/init.lua` scripts execute in a restricted environment stripping `os.execute`, `os.remove`, `os.rename`, `io.popen`, and `package.loadlib` unless the workspace is explicitly trusted.
- **Hot Reload:** Run **`Reload Lua Configuration`** (`lua.reload_init`) from the Command Palette (`Ctrl+Shift+P`).

---

## 2. `gl.api` / `gl.core`

`gl.core` is an alias for `gl.api`.

| Function | Signature / Description |
| --- | --- |
| `gl.api.abi_version` | String `"2.0"`. |
| `gl.api.log(level, msg)` | Logs at `"debug"`, `"info"`, `"warn"`, or `"error"`. |
| `gl.api.config_dir()` | Returns active config directory path (`--config-dir` / `GRIDLOCK_CONFIG_DIR` aware). |
| `gl.api.data_dir()` | Returns plugin data directory path. |
| `gl.api.workspace_root()` | Returns active workspace root path. |
| `gl.api.is_workspace_trusted()` | Returns boolean workspace trust state. |
| `gl.api.defer_fn(delay_ms, fn)` | Schedules `fn()` on the Qt GUI thread after `delay_ms` ms (also accepts `(fn, delay_ms)` and alias `gl.api.defer`). Cancelled automatically on unload. |

---

## 3. `gl.buf`

| Function | Signature / Description |
| --- | --- |
| `gl.buf.open_buffer(uri, [opts])` | Opens/focuses a virtual buffer (`gridlock://...`). `opts`: `{ title, readonly, focus }`. Alias: `gl.buf.open_virtual`. Returns `buf_id`. |
| `gl.buf.close_buffer(buf_id)` | Closes virtual buffer. |
| `gl.buf.active()` | Returns active `buf_id`. |
| `gl.buf.line_count(buf_id)` | Returns 0-based line count. |
| `gl.buf.get_lines(buf_id, start_0, end_0)` | Returns array of lines `[start_0, end_0)`. |
| `gl.buf.set_lines(buf_id, start_0, end_0, lines)` | Replaces `[start_0, end_0)` with `lines` array and syncs the editor immediately. |
| `gl.buf.get_cursor(buf_id)` / `set_cursor(buf_id, line, col)` | Reads/sets 0-based cursor position. |
| `gl.buf.create_namespace(name)` | Creates/retrieves extmark namespace ID `ns_id`. |
| `gl.buf.set_extmark(buf_id, ns_id, line_0, col_0, opts)` | Adds gutter sign, line highlight, or EOL virtual text (`{ sign_text, virt_text, hl_group, priority }`). |
| `gl.buf.clear_namespace(buf_id, ns_id, [start_0, end_0])` | Clears extmarks in `ns_id`. |

---

## 4. `gl.keymap`

| Function | Signature / Description |
| --- | --- |
| `gl.keymap.register_command(id, title, fn)` | Registers a command in Command Palette and `Tools -> Plugins` (grouped by plugin). |
| `gl.keymap.set(mode, lhs, rhs, [opts])` | Binds `lhs` (single key or chord like `"<leader>mr"` / `"C-c m r"`) in `mode` (`"global"`, `"normal"`, `"insert"`, `"visual"`, `"debug"`) to a command ID string or Lua function. `opts`: `{ buffer, desc }`. |
| `gl.keymap.del(mode, lhs, [buffer_id])` | Removes a keymap binding. |

---

## 5. `gl.autocmd`

| Function | Signature / Description |
| --- | --- |
| `gl.autocmd.create(event, opts)` | Subscribes to `event` with `opts = { pattern = "*", group = "...", priority = 0, callback = function(ev) ... end }`. Returns `handle`. |
| `gl.autocmd.delete(handle)` | Unsubscribes `handle`. |

Supported event names: `"BufReadPost"`, `"BufWritePre"` (vetoable by returning `false`), `"BufWritePost"`, `"CursorMoved"`, `"ModeChanged"`, `"BuildFinished"`, `"ThemeChanged"`, `"DebugLaunchPre"` (vetoable), `"DebugSessionStart"`, `"RankStopped"`, `"BreakpointHit"`, `"FinalizeDetected"`.

---

## 6. `gl.dbg` / `gl.mpi`

`gl.mpi` is an alias for `gl.dbg`.

| Function | Signature / Description |
| --- | --- |
| `gl.dbg.active_rank()` | Returns focused MPI rank ID. |
| `gl.dbg.rank_count()` | Returns total rank count. |
| `gl.dbg.rank_state(rank)` | Returns state string (`"stopped"`, `"running"`, `"idle"`, etc.). |
| `gl.dbg.send_mi_async(rank, mi_cmd, cb)` | Dispatches tokenized MI command asynchronously; invokes `cb(res)` with `{ ok, status, status_code, rank, raw, value, memory, begin, contents }` (leading MI token stripped from `raw`). |
| `gl.dbg.read_register(rank, reg_name, cb)` | Shorthand for `-data-evaluate-expression "(unsigned long long)$<reg>"`, invoking `cb(res)` with `res.value`. |
| `gl.dbg.read_memory(rank, addr, byte_len, cb)` | Shorthand for `-data-read-memory-bytes <addr> <byte_len>`, invoking `cb(res)` with `res.contents`, `res.begin`, and `res.memory`. |
| `gl.dbg.register_type_visualizer(opts)` | Registers regex type visualizer `{ id, type_regex, callback }`. |
| `gl.dbg.set_rank_badge(rank, text, [severity, tooltip])` / `clear_rank_badge(rank)` | Sets/clears rank badge on `ServerRackView`. |

---

## 7. `gl.ui`, `gl.marks`, `gl.regs`, `gl.diag`

| Function | Signature / Description |
| --- | --- |
| `gl.ui.create_panel(opts)` | Creates declarative panel `{ key, title, kind = "table"|"tree"|"text"|"custom_buffer"|"canvas", dock = "bottom"|"right"|"popup", columns = {...} }`. Returns `panel_id`. |
| `gl.ui.update_panel_rows(panel_id, rows)` / `gl.ui.close_panel(panel_id)` | Updates or destroys a panel. |
| `gl.ui.create_canvas(title_or_opts, [location])` | Creates a 2D canvas panel (`"bottom"`, `"right"`, or `"popup"` floating `Qt::Tool` window with draggable header & close button). |
| `gl.ui.canvas_draw(cid, cmds)` | Submits retained draw commands (`op`/`type`: `"clear"`, `"line"`, `"polyline"`, `"rect"`, `"circle"`, `"text"`; coords: `x,y,w,h` or `x0,y0,x1,y1`; colors: `color`/`rgba`/`stroke`/`fill`, `filled = true`, `font_pt`, `text`, `points`). |
| `gl.ui.canvas_heatmap(cid, grid2d, [opts])` | Blits 2D float table with `{ vmin, vmax, colormap = "viridis"|"plasma"|"coolwarm"|"grayscale" }`. |
| `gl.ui.canvas_blit(cid, rgba_bytes, w, h)` | Blits raw RGBA8888 string or byte array. |
| `gl.ui.canvas_on_click(cid, fn)` | Invokes `fn(ev)` on stationary left-click with `{ x, y, row, col, button, panel_id }`. |
| `gl.ui.canvas_on_key(cid, fn)` | Invokes `fn(ev)` on focused canvas key press with `{ key, code, modifiers, shift, ctrl, alt, panel_id }`. |
| `gl.ui.open_popup(opts)` / `close_popup(id)` | Anchored text popup over editor. |
| `gl.ui.set_status_segment(key, text, [opts])` / `remove_status_segment(key)` | Status-bar segment. |
| `gl.ui.prompt_input(opts, cb)` | Non-blocking input dialog. |
| `gl.marks.set` / `get` / `del`, `gl.regs.get` / `set`, `gl.diag.set` / `clear` | Marks, registers, and namespaced editor diagnostics. |

---

## 8. Working Examples

### Live GDB Stack Pointer Popup
```lua
local cid = gl.ui.create_canvas("Live Stack Inspector", "popup")
local function refresh()
  local rank = gl.dbg.active_rank()
  gl.dbg.read_register(rank, "$rsp", function(res)
    local label = res.ok and ("RSP = " .. res.value) or ("Waiting (" .. res.status .. ")")
    gl.ui.canvas_draw(cid, {
      { op = "clear", color = 0x1E1E2EFF },
      { op = "rect", x0 = 16, y0 = 16, x1 = 360, y1 = 72, rgba = 0x313244FF, filled = true },
      { op = "text", x0 = 28, y0 = 48, text = label, rgba = 0xA6E3A1FF, font_pt = 11 },
    })
  end)
end
gl.autocmd.create("RankStopped", { pattern = "*", callback = refresh })
refresh()
```

### Interactive 2D Canvas HUD (Timer + Click + Keyboard)
```lua
local cid = gl.ui.create_canvas("Interactive HUD", "popup")
local px, py = 120, 80
local function render()
  gl.ui.canvas_draw(cid, {
    { op = "clear", color = 0x11111BFF },
    { op = "rect", x = px, y = py, w = 32, h = 32, rgba = 0x89B4FAFF, filled = true },
  })
end
gl.ui.canvas_on_click(cid, function(ev) px, py = ev.x - 16, ev.y - 16; render() end)
gl.ui.canvas_on_key(cid, function(ev)
  if ev.key == "Left" then px = px - 12 elseif ev.key == "Right" then px = px + 12 end
  if ev.key == "Up" then py = py - 12 elseif ev.key == "Down" then py = py + 12 end
  render()
end)
render()
```
