# Lua Editor, Keymaps, Autocmds, Marks & Diagnostics API

Back to [Lua API Hub](Lua-API) · [Plugin API Hub](Plugin-API-Hub).

---

## 1. `gl.buf` (Direct `BufferEngine` & `AnchorStore` Bridge)

All `gl.buf` operations read and mutate `BufferEngine` (`PieceTable` + `AnchorStore`) directly, with zero shadow text copies.

| Symbol | Signature / Parameters | Return / Behavior |
| :--- | :--- | :--- |
| `gl.buf.open_buffer` | `(uri, [title], [opts])` (`title` defaults to `uri`; `opts = { readonly = bool, scratch = bool, focus = bool }` or numeric `GRIDLOCK_BUF_FLAG_*`) | Opens or focuses a virtual buffer (`gridlock://...`) and returns integer `buf_id` (or `nil`). |
| `gl.buf.open_virtual` | `(uri, [title], [opts])` | Alias for `gl.buf.open_buffer`. Returns integer `buf_id` (or `nil`). |
| `gl.buf.close_buffer` | `(buf_id)` | Closes virtual buffer `buf_id`. Returns boolean. |
| `gl.buf.active` | `()` | Returns active editor `buf_id` (`0` when none). |
| `gl.buf.line_count` | `(buf_id)` | Returns total line count of `buf_id`. |
| `gl.buf.get_lines` | `(buf_id, [start_0], [end_0])` | Returns 1-indexed Lua array of lines in 0-based half-open slice `[start_0, end_0)` (`end_0 = -1` reads through EOF). |
| `gl.buf.set_lines` | `(buf_id, start_0, end_0, lines)` | Replaces 0-based line slice `[start_0, end_0)` in `BufferEngine` (`PieceTable`) with `lines` array and repaints attached `EditorViewport` panes immediately. Returns boolean. |
| `gl.buf.get_cursor` | `(buf_id)` | Returns `line_1, col_0` (**1-based** line, **0-based** UTF-8 byte column). |
| `gl.buf.set_cursor` | `(buf_id, line_1, [col_0])` | Moves cursor to **1-based** `line_1` and **0-based** `col_0` (default `0`). Returns boolean. |
| `gl.buf.create_namespace` | `(name)` | Creates or retrieves extmark namespace ID `ns_id` (or `nil`). |
| `gl.buf.set_extmark` | `(buf_id, ns_id, desc)` where `desc = { id, line, col, sign_text, sign_hl, virt_text, virt_text_hl, virt_lines, line_hl, virt_text_pos = "eol" \| "overlay" }` (`line` is **1-based**; `virt_lines` is an array of virtual lines of `{ { text, hl_group }, ... }` chunks rendered below `line` without mutating `PieceTable`) | Adds or updates an `AnchorStore` extmark (and optional multi-line `virt_lines` block) and returns integer `extmark_id` (or `nil`). |
| `gl.buf.clear_namespace` | `(buf_id, ns_id)` | Clears all extmarks in `ns_id` on `buf_id`. Returns boolean. |
| `gl.buf.set_fold` | `(buf_id, start_line_1, end_line_1, [folded])` (`folded` defaults to `true`) | Sets folded/expanded state for 1-based range `[start_line_1, end_line_1]` in `buf_id`. Returns boolean. |
| `gl.buf.toggle_fold` | `(buf_id, line_1)` | Toggles the enclosing fold block at 1-based `line_1` in `buf_id`. Returns boolean. |
| `gl.buf.add_inlay_hint` | `(buf_id, opts)` (`opts = { line, col, label, kind = "type" \| "parameter" \| 1 \| 2, tooltip, padding_left, padding_right }`) | Attaches a plugin-owned inlay hint pill at 1-based `line`, 0-based `col` and returns integer `hint_id` (or `nil`). |
| `gl.buf.clear_inlay_hints` | `(buf_id, [hint_id])` (`hint_id` defaults to `0` = clear all owned by this plugin) | Removes one or all inlay hints owned by this plugin on `buf_id`. Returns boolean. |
| `gl.buf.insert_snippet` | `(buf_id, line_1, col_0, snippet_text)` | Expands a TextMate/LSP snippet template at 1-based `line_1`, 0-based `col_0` in `buf_id`. Returns boolean. |
| `gl.buf.format` | `(buf_id, [start_line_1], [end_line_1])` (`0, 0` = whole buffer) | Triggers deterministic host formatting for 1-based range `[start_line_1, end_line_1]`. Returns boolean. |

---

## 2. `gl.keymap`, `gl.autocmd` & `gl.editor`

| Symbol | Signature / Parameters | Return / Behavior |
| :--- | :--- | :--- |
| `gl.keymap.register_command` | `(id, title, fn, [desc], [fa_icon_or_opts])` | Registers a command in Command Palette (`Ctrl+Shift+P`) and `Tools -> Plugins` (optional Font Awesome 7 `fa_icon` codepoint). Returns boolean. |
| `gl.keymap.set` | `(mode, lhs, rhs, [opts])` (`mode`: `"global" \| "normal" \| "insert" \| "visual" \| "debug"`; `rhs`: command ID string or `function()`; `opts`: `{ buffer, args, desc, silent, nowait }`) | Binds single key or multi-key chord (`"<leader>mr"`, `"C-c m r"`, `"ctrl+x m"`). Returns boolean. |
| `gl.keymap.del` | `(mode, lhs, [buffer_id])` | Removes a keymap binding. Returns boolean. |
| `gl.keymap.register_group` | `(prefix_lhs, label, [mode])` | Registers a `WhichKeyPopup` group label (for example `"+Git"`) at `prefix_lhs` (defaults to `"normal"` mode). Returns boolean. |
| `gl.keymap.bind_snippet` | `(mode, lhs, snippet_prefix, [desc])` | Binds multi-stroke chord `lhs` directly to expanding snippet `snippet_prefix` in `SnippetSession` tab-stop mode. Returns boolean. |
| `gl.autocmd.create` | `(event, fn_or_opts)` (`function(ev)` or `{ pattern = "*", group = "...", priority = 0, once = false, callback = function(ev) }`) | Subscribes to `event` and returns integer `handle` (or `nil`). |
| `gl.autocmd.on` | `(event, fn_or_opts)` | Alias for `gl.autocmd.create`. Subscribes to `event` (including `"PaneFocusChanged"`) and returns integer `handle` (or `nil`). |
| `gl.autocmd.delete` | `(handle)` | Unsubscribes `handle`. Returns boolean. |
| `gl.editor.vim_mode` | `([enabled])` (omit `enabled` to query; pass boolean `true` or `false` to update `editor.vim_mode` and synchronize open source editors) | Queries or toggles [Vim Modal Editing](Vim-Modal-Editing). Returns current boolean state. |

Supported autocmd events: `"BufReadPost"`, `"BufWritePre"` *(vetoable: return `true` or set `ev.veto = true` to cancel)*, `"BufWritePost"`, `"CursorMoved"`, `"ModeChanged"`, `"BuildFinished"`, `"ThemeChanged"`, `"DebugLaunchPre"` *(vetoable: return `true` or set `ev.veto = true`)*, `"DebugSessionStart"`, `"RankStopped"`, `"BreakpointHit"`, `"FinalizeDetected"`, `"PaneFocusChanged"`.

Callback event table `ev` fields: `{ event, buffer_id, file, line, col, old_mode, new_mode, exit_code, theme_id, is_dark_theme, rank_id, rank_count, reason, veto, pane_id }`.

---

## 3. Buffer Marks (`gl.marks.*`), Named Registers (`gl.regs.*`) & Diagnostics (`gl.diag.*`)

| Symbol | Signature / Parameters | Return / Behavior |
| :--- | :--- | :--- |
| `gl.marks.set` | `(mark, buf_id, line_1, [col_0], [opts])` **or** `(buf_id, line_1, [col_0], opts)` (`opts = { id, virt_text, virt_text_hl, virt_lines = { { { text, hl_group }, ... }, ... } }`) | Sets a named buffer mark or `gl.marks` extmark with optional EOL `virt_text` and multi-line `virt_lines` ghost-code blocks rendered below `line_1` without mutating `PieceTable` or shifting real gutter line numbers. Returns boolean (named mark) or integer `extmark_id` (buffer extmark). |
| `gl.marks.get` | `(mark)` **or** `(buf_id, extmark_id)` | Returns `{ buffer_id, line, col, file }` for a named mark, or `{ id, virt_lines }` for an extmark (or `nil` if unset). |
| `gl.marks.del` | `(mark)` **or** `(buf_id, extmark_id)` | Deletes a named buffer mark or a `gl.marks` extmark (and its `virt_lines`). Returns boolean. |
| `gl.marks.clear` | `([buf_id])` | Clears all `gl.marks` extmarks and `virt_lines` in `buf_id` (or across all open buffers when `buf_id` is omitted or `0`). Returns boolean. |
| `gl.regs.get` | `(reg)` (`reg`: single-char register name) | Returns string contents of named plugin register `reg` (or `nil` if unset). |
| `gl.regs.set` | `(reg, value)` (`reg`: single-char register name; `value`: string) | Stores `value` in named plugin register `reg`. Returns boolean. |
| `gl.diag.set` | `(buf_id, ns_id, items)` (`items = { { line, col, end_col, severity = "error" \| "warning" \| "info" \| "hint", code, message }, ... }`) | Publishes namespaced editor diagnostics on `buf_id` (`line` is **1-based**). Returns boolean. |
| `gl.diag.clear` | `([buf_id, ns_id])` | Clears diagnostics for `(buf_id, ns_id)` (defaults to `0, 0`). Returns boolean. |
