# Lua UI, Declarative Panels, 2D Canvas & Colors API (`gl.ui`, `gl.colors`)

Back to [Lua API Hub](Lua-API) · [Plugin API Hub](Plugin-API-Hub).

---

## 1. 2D Retained-Mode Canvas API (`gl.ui.*`)

| Symbol | Signature / Parameters | Behavior & Event Payload |
| :--- | :--- | :--- |
| `gl.ui.create_canvas` | `(title_or_opts, [location, key])` (`title_or_opts`: string title or `{ key, title, dock, location }`; `location`: `"bottom"` default, `"right"`, `"dock"`, or `"popup"` / `"floating"` `Qt::Tool` window) | Creates a retained-mode 2D canvas panel and returns `cid` (`panel_id`, or `nil`). Floating `"popup"` dialogs automatically take keyboard focus on open. |
| `gl.ui.canvas_draw` | `(cid, cmds)` (`cmds`: array of draw command tables) | Submits retained draw ops (`op` or `type`): `"clear"`, `"line"`, `"polyline"`, `"rect"`, `"circle"`, `"text"`. Supports `{ x, y, w, h }` or `{ x0, y0, x1, y1 }`, `radius`/`r`, `stroke_width`/`width`, `color`/`rgba`/`stroke`/`fill` (`0xRRGGBBAA` or `"#RRGGBB"`), `filled = true`, `points = {{x, y}, ...}`, `text`, `font_pt`. Returns boolean. |
| `gl.ui.canvas_heatmap` | `(cid, grid2d, [opts])` (`grid2d`: 2D `grid[row][col]` array or flat array with `opts.rows`/`opts.cols`; `opts = { vmin, vmax, colormap = "viridis" \| "plasma" \| "coolwarm" \| "grayscale" }`) | Blits scalar matrix onto canvas with automatic zoom/pan and live hover `(row, col, value)` readout. Returns boolean. |
| `gl.ui.canvas_blit` | `(cid, rgba_bytes, w, h)` (`rgba_bytes`: raw `w * h * 4` byte string or byte array; `1 <= w, h <= 4096`) | Blits RGBA8888 image buffer directly to canvas. Returns boolean. |
| `gl.ui.canvas_on_click` | `(cid, fn)` (`fn`: `function(ev)` or `nil` to clear) | Fires on stationary left-click (`< 4 px` drag) with `ev = { x, y, row, col, button, panel_id }`. Returns boolean. |
| `gl.ui.canvas_on_key` | `(cid, fn)` (`fn`: `function(ev)` or `nil` to clear) | Fires on focused canvas key press with `ev = { key, code, modifiers, shift, ctrl, alt, panel_id }`. Returns boolean. |

---

## 2. Declarative Panels, Popups, Status Bar, Prompts & Split Panes (`gl.ui.*`)

| Symbol | Signature / Parameters | Return / Behavior |
| :--- | :--- | :--- |
| `gl.ui.create_panel` | `(title_or_opts, [dock, kind])` (`(title, [dock, kind])` or `{ key, title, kind = "table" \| "tree" \| "text" \| "custom_buffer" \| "canvas", dock = "bottom" \| "right" \| "popup", columns = { ... }, custom_buffer_id, fa_icon }`) | Creates declarative panel and returns integer `panel_id` (or `nil`). |
| `gl.ui.update_panel_rows` | `(panel_id, rows)` (`rows = { { id = "r0", parent_id = nil, color = "accent", tooltip = "...", cells = { "0", "3.2e-9" } }, ... }`) | Replaces rows in `"table"` or `"tree"` panel `panel_id`. Returns boolean. |
| `gl.ui.close_panel` | `(panel_id)` | Closes `panel_id` and releases its UI surface. Returns boolean. |
| `gl.ui.open_popup` | `(opts)` (`opts = { title, body, buffer_id, line, col, width, height, border, focusable }`) | Opens anchored editor popup and returns integer `popup_id` (or `nil`). |
| `gl.ui.close_popup` | `(popup_id)` | Closes anchored popup `popup_id`. Returns boolean. |
| `gl.ui.set_status_segment` | `(segment_id, text, [opts])` (`opts = { tooltip, color, priority, fa_icon, on_click = function(id) }`) | Adds or updates clickable status-bar segment `segment_id`. Returns boolean. |
| `gl.ui.remove_status_segment` | `(segment_id)` | Removes status-bar segment `segment_id`. Returns boolean. |
| `gl.ui.prompt_input` | `(opts, cb)` (`opts = { title, label, default, placeholder }`; `cb = function(accepted, value)`) | Opens non-blocking input dialog and invokes `cb(accepted, value)` on completion. Returns boolean. |
| `gl.ui.get_active_pane` | `()` | Returns the currently focused editor split pane ID (`1` = primary, `2` = secondary, `0` if none). |
| `gl.ui.split_pane` | `([orientation], [file_path])` (`orientation`: `"vertical"` / `"horizontal"` or `1` / `0`) | Splits the active editor pane and returns the new `pane_id` (or `nil`). |
| `gl.ui.focus_pane` | `(pane_id)` | Moves keyboard focus to split pane `pane_id`. Returns boolean. |
| `gl.ui.close_pane` | `(pane_id)` | Closes split pane `pane_id`. Returns boolean. |

---

## 3. File & Editor Tab Color Highlighting (`gl.colors.*`)

Programmatic access to GridLock's optional (default-off) **Project Explorer** and **Editor Tab** color highlight service:

| Symbol | Signature / Parameters | Return / Behavior |
| :--- | :--- | :--- |
| `gl.colors.is_enabled` | `()` | Returns boolean indicating whether file/tab color highlighting is enabled in Preferences. |
| `gl.colors.get` | `(path)` | Returns assigned hex color string (e.g. `"#2E7D32"`) for `path`, or `nil` if uncolored. |
| `gl.colors.set` | `(path, hex_color)` | Assigns a `#RRGGBB` highlight color to file or folder `path` (persisted per project). Returns boolean. |
| `gl.colors.clear` | `(path)` | Clears any custom highlight color on `path`. Returns boolean. |
| `gl.colors.reset_all` | `()` | Clears all custom file/folder highlight colors in the active project. Returns boolean. |
| `gl.colors.list` | `()` | Returns a table mapping workspace paths to their assigned hex color strings. |
| `gl.colors.on_changed` | `(fn)` | Registers a listener callback invoked when highlight assignments change; returns integer token. |
| `gl.colors.off_changed` | `(token)` | Unregisters a previously registered `on_changed` listener token. Returns boolean. |

---

## 4. Example: 2D Scalar Heatmap Visualizer (`canvas_heatmap` + `canvas_on_click`)

```lua
local cid = gl.ui.create_canvas("2D Thermal Field (Viridis)", "bottom")
local rows, cols = 32, 32
local grid = {}
for r = 1, rows do
  grid[r] = {}
  for c = 1, cols do
    local dx, dy = (c - cols / 2) / 8.0, (r - rows / 2) / 8.0
    grid[r][c] = math.exp(-(dx * dx + dy * dy))
  end
end

gl.ui.canvas_heatmap(cid, grid, { vmin = 0.0, vmax = 1.0, colormap = "viridis" })
gl.ui.canvas_on_click(cid, function(ev)
  local val = (grid[ev.row + 1] and grid[ev.row + 1][ev.col + 1]) or 0.0
  gl.api.log("info", string.format("Cell (%d, %d) = %.4f", ev.row, ev.col, val))
end)
```
