# Lua Detachable Pane Layout API (`gl.layout.*` / `gl.ui.panes.*`)

Back to [Lua API Hub](Lua-API) · [Plugin API Hub](Plugin-API-Hub).

GridLock's unified `DetachablePaneHost` and `PaneLayoutController` expose pane listing, dock-area movement, floating pop-out, and redocking to Lua scripts under `gl.layout` (also aliased as `gl.ui.panes`).

---

## 1. Functions

| Symbol | Alias | Signature / Parameters | Return / Behavior |
| :--- | :--- | :--- | :--- |
| `gl.layout.list_panes` | `gl.ui.panes.list_panes` | `()` | Returns a 1-indexed array of registered detachable pane descriptors `{ id = string, title = string, location = "bottom" \| "left" \| "right" \| "floating", popped_out = bool }`. |
| `gl.layout.get_pane_location` | `gl.ui.panes.get_pane_location` | `(pane_id)` | Returns `{ id, location, popped_out }` for `pane_id`, or `nil, err` if unknown. |
| `gl.layout.move_pane` | `gl.ui.panes.move_pane` | `(pane_id, area)` (`area`: `"bottom" \| "left" \| "right" \| "floating"`) | Moves `pane_id` to `area` and persists the layout. Returns `true` on success or `false, err`. |
| `gl.layout.pop_out` | `gl.ui.panes.pop_out` | `(pane_id)` | Detaches `pane_id` into a resizable floating window with a single left-side **Redock** button and themed **Move** menu. Returns `true` or `false, err`. |
| `gl.layout.redock` | `gl.ui.panes.redock` | `(pane_id)` | Redocks floating `pane_id` back to its last docked home area. Returns `true` or `false, err`. |

---

## 2. Example: Pop Out & Redock Git Workbench from Lua

```lua
for _, pane in ipairs(gl.layout.list_panes()) do
  gl.api.log("info", string.format("Pane %s (%s) @ %s", pane.id, pane.title, pane.location))
end

local ok, err = gl.layout.pop_out("git.dock")
if not ok then
  gl.api.log("warn", "Could not pop out git.dock: " .. tostring(err))
end

-- Later, return the pane to the bottom dock area:
gl.layout.redock("git.dock")
```
