# GridLock C99 Plugin ABI v2.0 Reference

Every GridLock native plugin targets the pure-C99 ABI defined in `include/gridlock/plugin_api.h` (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`, entry symbol `gridlock_plugin_init`). No Qt6 headers or C++ standard library symbols are required.

---

## 1. Root Vtable (`gridlock_host_api_t`) & Descriptor (`gridlock_plugin_descriptor_t`)

```c
#define GRIDLOCK_PLUGIN_ABI_MAJOR 2u
#define GRIDLOCK_PLUGIN_ABI_MINOR 0u
#define GRIDLOCK_PLUGIN_API_VERSION \
  GRIDLOCK_MAKE_API_VERSION(GRIDLOCK_PLUGIN_ABI_MAJOR, GRIDLOCK_PLUGIN_ABI_MINOR)
#define GRIDLOCK_PLUGIN_INIT_SYMBOL "gridlock_plugin_init"

typedef struct gridlock_host_api_s {
  uint32_t api_version;
  uint32_t struct_size;
  void* host_ctx;
  const gridlock_core_api_t* core;
  const gridlock_buf_api_t* buf;
  const gridlock_keymap_api_t* keymap;
  const gridlock_autocmd_api_t* autocmd;
  const gridlock_dbg_api_t* dbg;
  const gridlock_ui_api_t* ui;
  const gridlock_marks_regs_api_t* marks_regs;
  const gridlock_diag_api_t* diag;
  void* reserved[4];
} gridlock_host_api_t;
```

Your shared library exports:

```c
GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc);
```

Populate `out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION`, `out_desc->struct_size = sizeof(*out_desc)`, metadata (`plugin_id_utf8`, `plugin_name_utf8`, `plugin_version_utf8`, `description_utf8`), optional `plugin_ctx`, and lifecycle callbacks (`shutdown`, `on_session_start`, `on_rank_stopped`, `on_session_end`, `on_theme_changed`).

---

## 2. Sub-Table Function Reference

All calls pass `host->host_ctx` as the first argument and return `GridLockStatus` (`GRIDLOCK_OK = 0`, `GRIDLOCK_ERR_INVALID_ARG`, `GRIDLOCK_ERR_NOT_FOUND`, `GRIDLOCK_ERR_NOT_STOPPED`, `GRIDLOCK_ERR_TIMEOUT`, `GRIDLOCK_ERR_EVAL_FAILED`, `GRIDLOCK_ERR_CANCELLED`, `GRIDLOCK_ERR_UNSUPPORTED`).

### `host->core` (`include/gridlock/plugin_core_api.h`)
- `alloc_bytes(host_ctx, num_bytes)` / `free_bytes(host_ctx, ptr)` - Tracked heap allocation reclaimed automatically on unload.
- `log_message(host_ctx, level, message_utf8)` - ANSI/OSC-sanitized workstation log.
- `get_config_dir(host_ctx, out_utf8, cap, out_len)` / `get_data_dir(...)` / `get_workspace_root(...)` - UTF-8 path queries.
- `is_workspace_trusted(host_ctx, out_trusted)` - SHA-256 workspace trust check.
- `defer_fn(host_ctx, delay_ms, fn, user_data)` - GUI-thread timer callback cancelled automatically on plugin unload.

### `host->buf` (`include/gridlock/plugin_buf_api.h`)
- `open_virtual(host_ctx, uri_utf8, title_utf8, readonly, out_buf_id)` / `close_buffer(host_ctx, buf_id)` / `find_buffer(...)` / `get_active_buffer(...)`
- `get_line_count(host_ctx, buf_id, out_count)` / `get_lines(...)` / `set_lines(...)`
- `get_cursor(...)` / `set_cursor(...)` / `get_selection(...)` / `set_selection(...)`
- `create_namespace(host_ctx, name_utf8, out_ns_id)` / `set_extmark(...)` / `del_extmark(...)` / `clear_namespace(...)`

### `host->keymap` (`include/gridlock/plugin_keymap_api.h`)
- `register_command(host_ctx, desc)` / `unregister_command(host_ctx, command_id_utf8)` / `invoke_command(host_ctx, command_id_utf8, args_utf8)`
- `set_keymap(host_ctx, desc)` / `del_keymap(host_ctx, mode, buffer_id, lhs_utf8)` / `set_leader_key(host_ctx, leader_utf8)`
- `get_editor_mode(host_ctx, out_mode)` / `set_editor_mode(host_ctx, mode)` (`GRIDLOCK_KEYMAP_MODE_GLOBAL=0`, `NORMAL=1`, `INSERT=2`, `VISUAL=3`, `DEBUG=4`).

### `host->autocmd` (`include/gridlock/plugin_autocmd_api.h`)
- `subscribe(host_ctx, desc, out_handle)` / `unsubscribe(host_ctx, handle)` / `clear_group(host_ctx, group_utf8)`
- Events (`gridlock_autocmd_event_t`): `GRIDLOCK_AUTOCMD_BUF_READ_POST`, `BUF_WRITE_PRE` (vetoable), `BUF_WRITE_POST`, `CURSOR_MOVED`, `MODE_CHANGED`, `BUILD_FINISHED`, `THEME_CHANGED`, `DEBUG_LAUNCH_PRE` (vetoable), `DEBUG_SESSION_START`, `RANK_STOPPED`, `BREAKPOINT_HIT`, `FINALIZE_DETECTED`.

### `host->dbg` (`include/gridlock/plugin_dbg_api.h`)
- `active_rank(host_ctx, out_rank)` / `rank_count(host_ctx, out_ranks)` / `rank_state(host_ctx, rank, out_utf8, cap, out_len)`
- `send_mi_async(host_ctx, rank, mi_cmd_utf8, reply_cb, user_data)` - Tokenized async GDB/MI command; delivers token-stripped `^done,...` / `^error,...` payload on the GUI thread.
- `register_type_visualizer(host_ctx, desc)` / `unregister_type_visualizer(host_ctx, id_utf8)`
- `set_rank_badge(host_ctx, desc)` / `clear_rank_badge(host_ctx, rank)`
- `eval_expr(...)`, `read_memory(...)`, `write_memory(...)`, `set_breakpoint(...)`, `remove_breakpoint(...)`, `query_type_info(...)`, `resolve_contiguous_range(...)`, `register_variable_action(...)`.

### `host->ui` (`include/gridlock/plugin_ui_api.h`)
- `create_panel(host_ctx, desc, out_panel_id)` / `close_panel(host_ctx, panel_id)` / `update_panel_rows(...)`
  - Kinds: `GRIDLOCK_PANEL_TABLE`, `TREE`, `TEXT`, `CUSTOM_BUFFER`, `CANVAS`.
  - Dock areas: `GRIDLOCK_PANEL_DOCK_BOTTOM`, `RIGHT`, `POPUP` (non-modal `Qt::Tool` dialog with draggable header & close button).
- `open_popup(host_ctx, desc, out_popup_id)` / `close_popup(host_ctx, popup_id)`
- `set_status_segment(host_ctx, desc)` / `remove_status_segment(host_ctx, segment_id_utf8)`
- `prompt_input(...)` / `show_toast(...)` / `navigate_to_location(...)` / `get_theme_info(...)` / `emit_structured_event(...)`
- Retained-mode 2D Canvas: `canvas_submit_commands(...)` (`CLEAR`, `LINE`, `POLYLINE`, `RECT`, `CIRCLE`, `TEXT`), `canvas_blit_scalar_grid(...)` (`VIRIDIS`, `PLASMA`, `COOLWARM`, `GRAYSCALE`), `canvas_blit_rgba(...)`, `canvas_set_click_handler(...)`, `canvas_set_key_handler(...)`.

### `host->marks_regs` & `host->diag` (`include/gridlock/plugin_editor_extras_api.h`)
- `set_mark`, `get_mark`, `del_mark`, `get_register`, `set_register`
- `set_diagnostics`, `clear_diagnostics`

---

## 3. Memory, Threading & Loader Rules

- **Memory Ownership:** String pointers passed into host functions are copied by GridLock before returning. Use `host->core->alloc_bytes` / `free_bytes` for plugin state if you want automatic leak reclamation on unload.
- **UI Threading:** All `host->ui`, `host->buf`, and `host->keymap` callbacks execute on the Qt GUI thread. `defer_fn` and `send_mi_async` marshal replies onto the GUI thread automatically.
- **`dlopen` / `RTLD_GLOBAL`:** `PluginManager` loads plugins with `QLibrary::ExportExternalSymbolsHint` (`RTLD_GLOBAL` on Linux) so nested native modules (such as LuaRocks C `.so` modules) resolve symbols cleanly. Use a linker version script (`plugin.map`) to export only `gridlock_plugin_init` for safe hot-reloading.

---

## 4. Complete Buildable C99 Plugin Example

```c
#include <gridlock/plugin_api.h>
#include <stdio.h>

static void GRIDLOCK_CALL on_shutdown(void* ctx, const gridlock_host_api_t* host) {
  (void)ctx;
  if (host && host->core && host->core->log_message) {
    host->core->log_message(host->host_ctx, GRIDLOCK_LOG_INFO, "hello_c99: shutdown");
  }
}

static GridLockStatus GRIDLOCK_CALL on_hello_cmd(void* ctx, const char* cmd_id, const char* args) {
  const gridlock_host_api_t* host = (const gridlock_host_api_t*)ctx;
  (void)cmd_id; (void)args;
  if (host && host->ui && host->ui->show_toast) {
    host->ui->show_toast(host->host_ctx, GRIDLOCK_DIALOG_INFO, "Hello C99", "ABI v2.0 active!", 2500);
  }
  return GRIDLOCK_OK;
}

GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc) {
  if (!host || !out_desc || host->api_version != GRIDLOCK_PLUGIN_API_VERSION) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;
  out_desc->struct_size = (uint32_t)sizeof(*out_desc);
  out_desc->plugin_id_utf8 = "org.example.hello_c99";
  out_desc->plugin_name_utf8 = "Hello C99";
  out_desc->plugin_version_utf8 = "1.0.0";
  out_desc->description_utf8 = "Minimal C99 ABI v2.0 plugin";
  out_desc->plugin_ctx = (void*)host;
  out_desc->shutdown = &on_shutdown;

  if (host->keymap && host->keymap->register_command) {
    gridlock_command_desc_t cmd = {0};
    cmd.struct_size = (uint32_t)sizeof(cmd);
    cmd.command_id_utf8 = "example.hello";
    cmd.title_utf8 = "Hello C99 Toast";
    cmd.callback = &on_hello_cmd;
    cmd.plugin_ctx = (void*)host;
    host->keymap->register_command(host->host_ctx, &cmd);
  }
  return GRIDLOCK_OK;
}
```

Compile and verify:

```bash
gcc -std=c99 -shared -fPIC -O2 -Iinclude hello_c99.c -o libhello_c99.so
./builddir/gridlock --verify-plugin ./libhello_c99.so
```
