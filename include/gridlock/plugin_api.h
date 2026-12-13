/*
 * plugin_api.h - GridLock Native Plugin ABI v2.0 Root Vtable & Descriptor
 *
 * Modular pure-C99 host vtable (`GRIDLOCK_PLUGIN_API_VERSION = 0x00020000u`)
 * exposing composable sub-tables for core services, virtual buffers & extmarks,
 * modal/chorded keymaps & commands, ordered/vetoable autocmds, debugger/MPI,
 * workstation UI surfaces, and marks/registers/diagnostics.
 */

#ifndef GRIDLOCK_PLUGIN_API_H
#define GRIDLOCK_PLUGIN_API_H

#include "plugin_autocmd_api.h"
#include "plugin_buf_api.h"
#include "plugin_core_api.h"
#include "plugin_dbg_api.h"
#include "plugin_editor_extras_api.h"
#include "plugin_keymap_api.h"
#include "plugin_ui_api.h"

#ifdef __cplusplus
extern "C" {
#endif

// Major ABI version encoded into `GRIDLOCK_PLUGIN_API_VERSION`.
// Incompatible vtable or struct layout changes increment this value.
#define GRIDLOCK_PLUGIN_ABI_MAJOR 2u
// Minor ABI version encoded into `GRIDLOCK_PLUGIN_API_VERSION`.
// Backwards-compatible field or vtable additions increment this value.
#define GRIDLOCK_PLUGIN_ABI_MINOR 0u
// Packed 32-bit plugin ABI v2.0 version constant (`0x00020000u`).
#define GRIDLOCK_PLUGIN_API_VERSION \
  GRIDLOCK_MAKE_API_VERSION(GRIDLOCK_PLUGIN_ABI_MAJOR, GRIDLOCK_PLUGIN_ABI_MINOR)

// Required C entrypoint symbol resolved via `dlsym`/`GetProcAddress` on load.
#define GRIDLOCK_PLUGIN_INIT_SYMBOL "gridlock_plugin_init"

// Forward alias for the root host service vtable passed to `gridlock_plugin_init`.
typedef struct gridlock_host_api_s gridlock_host_api_t;
// Forward alias for the plugin metadata and lifecycle callback descriptor.
typedef struct gridlock_plugin_descriptor_s gridlock_plugin_descriptor_t;

// Root host service vtable passed into `gridlock_plugin_init`.
// Plugins must verify `api_version` (`GRIDLOCK_API_VERSION_MAJOR == 2`) and
// `struct_size >= sizeof(gridlock_host_api_t)` before dereferencing sub-tables.
// Sub-table pointers are valid for the lifetime of the loaded plugin and must
// only be invoked on the host GUI thread unless a specific sub-table documents
// otherwise; pass `host_ctx` back unchanged to every sub-table function.
struct gridlock_host_api_s {
  // Host ABI version packed with `GRIDLOCK_MAKE_API_VERSION`.
  uint32_t api_version;
  // Byte size of `gridlock_host_api_t` populated by the host.
  uint32_t struct_size;
  // Opaque host handle forwarded as the first argument to every sub-table call.
  void* host_ctx;
  // Core memory allocation, logging, workspace paths, trust, and timers.
  const gridlock_core_api_t* core;
  // Virtual buffer CRUD, cursor/selection control, extmarks, and virtual lines.
  const gridlock_buf_api_t* buf;
  // Command registration, modal/chorded keymaps, and editor mode control.
  const gridlock_keymap_api_t* keymap;
  // Priority-ordered and vetoable host lifecycle event subscriptions.
  const gridlock_autocmd_api_t* autocmd;
  // Debugger/MPI queries, expression evaluation, memory I/O, and visualizers.
  const gridlock_dbg_api_t* dbg;
  // Declarative panels, popups, status segments, prompts, and 2D canvases.
  const gridlock_ui_api_t* ui;
  // Cross-file Vim marks and named text registers.
  const gridlock_marks_regs_api_t* marks_regs;
  // Namespaced per-buffer diagnostic squiggles and messages.
  const gridlock_diag_api_t* diag;
  // Zero-initialized padding reserved for future ABI v2.x sub-tables.
  void* reserved[4];
};

// Lifecycle hook invoked on the GUI thread when a debug session starts.
// `rank_count` reports the active MPI rank count (1 for serial targets).
typedef GridLockStatus (GRIDLOCK_CALL *GridLockSessionStartCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    int32_t rank_count);

// Lifecycle hook invoked on the GUI thread when a debugged rank stops.
// `stop_info` is borrowed only for the duration of the callback.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockRankStoppedCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    const GridLockStopInfo* stop_info);

// Lifecycle hook invoked on the GUI thread when the active debug session ends.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockSessionEndCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host);

// Teardown hook invoked before the host unloads the plugin shared library.
// Implementations must release `plugin_ctx` and any host-allocated memory; the
// host automatically revokes remaining autocmds, commands, panels, and timers.
typedef void (GRIDLOCK_CALL *GridLockPluginShutdownCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host);

// Notification invoked on the GUI thread whenever the active theme changes.
// `theme` is borrowed only for the duration of the callback.
typedef void (GRIDLOCK_CALL *GridLockThemeChangedCallback)(
    void* plugin_ctx,
    const GridLockThemeInfo* theme);

// Plugin identity and optional lifecycle callbacks populated by `gridlock_plugin_init`.
// The host zeroes `out_desc` and sets `struct_size` prior to initialization; the
// plugin must set `api_version = GRIDLOCK_PLUGIN_API_VERSION`, `struct_size`,
// and non-empty static/long-lived UTF-8 strings for `plugin_id_utf8`,
// `plugin_name_utf8`, and `plugin_version_utf8`. Unneeded callbacks stay NULL.
struct gridlock_plugin_descriptor_s {
  // ABI version implemented by the plugin (`GRIDLOCK_PLUGIN_API_VERSION`).
  uint32_t api_version;
  // Byte size of `gridlock_plugin_descriptor_t` filled by the plugin.
  uint32_t struct_size;
  // Reserved bitmask; must be 0 in ABI v2.0.
  uint32_t reserved_flags;
  // Unique reverse-DNS or slug plugin identifier (UTF-8, required).
  const char* plugin_id_utf8;
  // Human-readable plugin display name (UTF-8, required).
  const char* plugin_name_utf8;
  // Semantic version string such as `"1.0.0"` (UTF-8, required).
  const char* plugin_version_utf8;
  // Short summary shown in the Plugins Manager (UTF-8, optional).
  const char* description_utf8;
  // Opaque plugin state pointer passed back into all lifecycle callbacks.
  void* plugin_ctx;
  // Optional teardown callback invoked prior to library unload.
  GridLockPluginShutdownCallback shutdown;
  // Optional callback fired when a debugging session launches.
  GridLockSessionStartCallback on_session_start;
  // Optional callback fired when any MPI rank suspends execution.
  GridLockRankStoppedCallback on_rank_stopped;
  // Optional callback fired when the debugging session terminates.
  GridLockSessionEndCallback on_session_end;
  // Optional callback fired on live light/dark or palette switches.
  GridLockThemeChangedCallback on_theme_changed;
  // Zero-initialized padding reserved for future ABI v2.x extensions.
  void* reserved[4];
};

// CamelCase compatibility alias for `gridlock_host_api_t`.
typedef gridlock_host_api_t GridLockHostApi;
// CamelCase compatibility alias for `gridlock_plugin_descriptor_t`.
typedef gridlock_plugin_descriptor_t GridLockPluginDescriptor;

// Function pointer signature for the `GRIDLOCK_PLUGIN_INIT_SYMBOL` entrypoint.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_plugin_init_fn_t)(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc);

// Required plugin initialization entrypoint exported by every native plugin.
// Called once on the GUI thread after `dlopen`. Return `GRIDLOCK_OK` after
// filling `out_desc`, or a negative `GridLockStatusCode` to abort loading.
GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc);

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_API_H */
