/**
 * @file plugin_api.h
 * @brief GridLock Native Plugin ABI v2.0 root host vtable and plugin descriptor.
 *
 * Modular pure-C99 host vtable (@ref GRIDLOCK_PLUGIN_API_VERSION = `0x00020000u`)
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
#include "plugin_ide_api.h"
#include "plugin_keymap_api.h"
#include "plugin_lang_api.h"
#include "plugin_mcp_api.h"
#include "plugin_ui_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Major ABI version encoded into @ref GRIDLOCK_PLUGIN_API_VERSION.
///
/// Incompatible vtable or struct layout changes increment this value.
#define GRIDLOCK_PLUGIN_ABI_MAJOR 2u
/// @brief Minor ABI version encoded into @ref GRIDLOCK_PLUGIN_API_VERSION.
///
/// Backwards-compatible field or vtable additions increment this value.
#define GRIDLOCK_PLUGIN_ABI_MINOR 2u
/// @brief Packed 32-bit plugin ABI v2.2 version constant (`0x00020002u`).
#define GRIDLOCK_PLUGIN_API_VERSION \
  GRIDLOCK_MAKE_API_VERSION(GRIDLOCK_PLUGIN_ABI_MAJOR, GRIDLOCK_PLUGIN_ABI_MINOR)

/// @brief Required C entrypoint symbol resolved via `dlsym` / `GetProcAddress` on load.
#define GRIDLOCK_PLUGIN_INIT_SYMBOL "gridlock_plugin_init"

/// @brief Forward alias for the root host service vtable passed to @ref gridlock_plugin_init.
typedef struct gridlock_host_api_s gridlock_host_api_t;
/// @brief Forward alias for the plugin metadata and lifecycle callback descriptor.
typedef struct gridlock_plugin_descriptor_s gridlock_plugin_descriptor_t;

/// @brief Root host service vtable passed into @ref gridlock_plugin_init.
///
/// @par ABI v2.0 Contract
/// Plugins must verify `GRIDLOCK_API_VERSION_MAJOR(host->api_version) == 2` and
/// `host->struct_size >= sizeof(gridlock_host_api_t)` before dereferencing any sub-table.
///
/// @par Threading & Lifetime
/// Sub-table pointers remain valid for the entire lifetime of the loaded plugin and must
/// be invoked only on the host GUI thread unless a specific sub-table documents otherwise.
/// Always forward `host_ctx` unchanged as the first argument to every sub-table call.
struct gridlock_host_api_s {
  /// @brief Host ABI version packed with @ref GRIDLOCK_MAKE_API_VERSION.
  uint32_t api_version;
  /// @brief Byte size of @ref gridlock_host_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Opaque host handle forwarded as the first argument to every sub-table call.
  void* host_ctx;
  /// @brief Core memory allocation, logging, workspace paths, trust, and timers.
  const gridlock_core_api_t* core;
  /// @brief Virtual buffer CRUD, cursor/selection control, extmarks, and virtual lines.
  const gridlock_buf_api_t* buf;
  /// @brief Command registration, modal/chorded keymaps, and editor mode control.
  const gridlock_keymap_api_t* keymap;
  /// @brief Priority-ordered and vetoable host lifecycle event subscriptions.
  const gridlock_autocmd_api_t* autocmd;
  /// @brief Debugger/MPI queries, expression evaluation, memory I/O, and visualizers.
  const gridlock_dbg_api_t* dbg;
  /// @brief Declarative panels, popups, status segments, prompts, and 2D canvases.
  const gridlock_ui_api_t* ui;
  /// @brief Cross-file Vim marks and named text registers.
  const gridlock_marks_regs_api_t* marks_regs;
  /// @brief Namespaced per-buffer diagnostic squiggles and messages.
  const gridlock_diag_api_t* diag;
  /// @brief Model Context Protocol (MCP) tool & resource extension vtable.
  const gridlock_mcp_api_t* mcp;
  /// @brief Language highlight, injection, fold, and outline provider vtable (ABI v2.2).
  const gridlock_lang_api_t* lang;
  /// @brief IDE build-system, refactor, LSP profile, formatter, and file-icon provider vtable (ABI v2.2).
  const gridlock_ide_api_t* ide;
  /// @brief Zero-initialized padding reserved for future ABI v2.x sub-tables.
  void* _reserved[10];
};

/// @brief Lifecycle hook invoked on the GUI thread when a debug session starts.
///
/// @param[in] plugin_ctx Opaque plugin state pointer from @ref gridlock_plugin_descriptor_t.
/// @param[in] host Root host service vtable.
/// @param[in] rank_count Active MPI rank count (`1` for serial targets).
/// @returns @ref GRIDLOCK_OK on success or a negative @ref GridLockStatusCode.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockSessionStartCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    int32_t rank_count);

/// @brief Lifecycle hook invoked on the GUI thread when a debugged rank stops.
///
/// @param[in] plugin_ctx Opaque plugin state pointer from @ref gridlock_plugin_descriptor_t.
/// @param[in] host Root host service vtable.
/// @param[in] stop_info Borrowed stop payload valid only for the duration of the callback.
/// @returns @ref GRIDLOCK_OK on success or a negative @ref GridLockStatusCode.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockRankStoppedCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host,
    const GridLockStopInfo* stop_info);

/// @brief Lifecycle hook invoked on the GUI thread when the active debug session ends.
///
/// @param[in] plugin_ctx Opaque plugin state pointer from @ref gridlock_plugin_descriptor_t.
/// @param[in] host Root host service vtable.
/// @returns @ref GRIDLOCK_OK on success or a negative @ref GridLockStatusCode.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockSessionEndCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host);

/// @brief Teardown hook invoked before the host unloads the plugin shared library.
///
/// Implementations must release `plugin_ctx` and any host-allocated memory; the host
/// automatically revokes remaining autocmds, commands, panels, and deferred timers.
///
/// @param[in] plugin_ctx Opaque plugin state pointer to release.
/// @param[in] host Root host service vtable.
typedef void (GRIDLOCK_CALL *GridLockPluginShutdownCallback)(
    void* plugin_ctx,
    const gridlock_host_api_t* host);

/// @brief Notification invoked on the GUI thread whenever the active theme changes.
///
/// @param[in] plugin_ctx Opaque plugin state pointer from @ref gridlock_plugin_descriptor_t.
/// @param[in] theme Borrowed theme snapshot valid only for the duration of the callback.
typedef void (GRIDLOCK_CALL *GridLockThemeChangedCallback)(
    void* plugin_ctx,
    const GridLockThemeInfo* theme);

/// @brief Plugin identity and optional lifecycle callbacks populated by @ref gridlock_plugin_init.
///
/// @par Initialization Contract
/// The host zeroes `out_desc` and sets `struct_size` prior to initialization. The plugin
/// must set `api_version = GRIDLOCK_PLUGIN_API_VERSION`, `struct_size`, and non-empty
/// static or long-lived UTF-8 strings for `plugin_id_utf8`, `plugin_name_utf8`, and
/// `plugin_version_utf8`. Unneeded callback pointers remain `NULL`.
struct gridlock_plugin_descriptor_s {
  /// @brief ABI version implemented by the plugin (@ref GRIDLOCK_PLUGIN_API_VERSION).
  uint32_t api_version;
  /// @brief Byte size of @ref gridlock_plugin_descriptor_t filled by the plugin.
  uint32_t struct_size;
  /// @brief Reserved bitmask; must be `0` in ABI v2.0.
  uint32_t reserved_flags;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Unique reverse-DNS or slug plugin identifier (UTF-8, required).
  const char* plugin_id_utf8;
  /// @brief Human-readable plugin display name (UTF-8, required).
  const char* plugin_name_utf8;
  /// @brief Semantic version string such as `"1.0.0"` (UTF-8, required).
  const char* plugin_version_utf8;
  /// @brief Short summary shown in the Plugins Manager (UTF-8, optional).
  const char* description_utf8;
  /// @brief Opaque plugin state pointer passed back into all lifecycle callbacks.
  void* plugin_ctx;
  /// @brief Optional teardown callback invoked prior to library unload.
  GridLockPluginShutdownCallback shutdown;
  /// @brief Optional callback fired when a debugging session launches.
  GridLockSessionStartCallback on_session_start;
  /// @brief Optional callback fired when any MPI rank suspends execution.
  GridLockRankStoppedCallback on_rank_stopped;
  /// @brief Optional callback fired when the debugging session terminates.
  GridLockSessionEndCallback on_session_end;
  /// @brief Optional callback fired on live light/dark or palette switches.
  GridLockThemeChangedCallback on_theme_changed;
  /// @brief Zero-initialized padding reserved for future ABI v2.x extensions.
  void* _reserved[12];
};

/// @brief CamelCase compatibility alias for @ref gridlock_host_api_t.
typedef gridlock_host_api_t GridLockHostApi;
/// @brief CamelCase compatibility alias for @ref gridlock_plugin_descriptor_t.
typedef gridlock_plugin_descriptor_t GridLockPluginDescriptor;

/// @brief Function pointer signature for the @ref GRIDLOCK_PLUGIN_INIT_SYMBOL entrypoint.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_plugin_init_fn_t)(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc);

/// @brief Required plugin initialization entrypoint exported by every native plugin.
///
/// Called once on the host GUI thread immediately after `dlopen`.
///
/// @par Example
/// @code{.c}
/// GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
///     const gridlock_host_api_t* host,
///     gridlock_plugin_descriptor_t* out_desc) {
///   if (!host || !out_desc || GRIDLOCK_API_VERSION_MAJOR(host->api_version) != 2u) {
///     return GRIDLOCK_ERR_ABI_MISMATCH;
///   }
///   out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;
///   out_desc->struct_size = sizeof(*out_desc);
///   out_desc->plugin_id_utf8 = "org.example.demo";
///   out_desc->plugin_name_utf8 = "Demo Plugin";
///   out_desc->plugin_version_utf8 = "1.0.0";
///   return GRIDLOCK_OK;
/// }
/// @endcode
///
/// @param[in] host Root host service vtable valid for the plugin's lifetime.
/// @param[out] out_desc Pre-zeroed descriptor to populate with plugin metadata and hooks.
/// @returns @ref GRIDLOCK_OK to complete loading, or a negative @ref GridLockStatusCode to abort.
GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(
    const gridlock_host_api_t* host,
    gridlock_plugin_descriptor_t* out_desc);

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_API_H */
