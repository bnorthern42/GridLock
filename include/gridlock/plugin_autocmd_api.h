/**
 * @file plugin_autocmd_api.h
 * @brief GridLock Plugin ABI v2.0 ordered and vetoable autocmd subscriptions.
 *
 * Pure C99 ABI header with zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_AUTOCMD_API_H
#define GRIDLOCK_PLUGIN_AUTOCMD_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Host lifecycle event types subscribable through @ref gridlock_autocmd_api_t.
///
/// @par Veto Semantics
/// `*_PRE` events provide a non-NULL `veto` pointer allowing handlers to cancel the pending
/// save or debug launch. `*_POST` and runtime notifications pass `veto == NULL`.
enum gridlock_autocmd_event_kind_e {
  /// @brief Fired after a file or virtual buffer finishes loading.
  GRIDLOCK_AUTOCMD_BUF_READ_POST = 0,
  /// @brief Vetoable hook fired immediately before writing a buffer to disk.
  GRIDLOCK_AUTOCMD_BUF_WRITE_PRE = 1,
  /// @brief Fired after a buffer save completes on disk.
  GRIDLOCK_AUTOCMD_BUF_WRITE_POST = 2,
  /// @brief Fired when the active editor primary cursor moves.
  GRIDLOCK_AUTOCMD_CURSOR_MOVED = 3,
  /// @brief Fired when the editor switches Vim or keymap modes.
  GRIDLOCK_AUTOCMD_MODE_CHANGED = 4,
  /// @brief Fired when a workspace build process finishes with `exit_code`.
  GRIDLOCK_AUTOCMD_BUILD_FINISHED = 5,
  /// @brief Fired after the active theme ID or light/dark polarity changes.
  GRIDLOCK_AUTOCMD_THEME_CHANGED = 6,
  /// @brief Vetoable hook fired immediately before launching a debug session.
  GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE = 7,
  /// @brief Fired once a debug session starts across `rank_count` MPI ranks.
  GRIDLOCK_AUTOCMD_DEBUG_SESSION_START = 8,
  /// @brief Fired when `rank_id` transitions to a stopped state.
  GRIDLOCK_AUTOCMD_RANK_STOPPED = 9,
  /// @brief Fired when a rank suspends specifically on a breakpoint hit.
  GRIDLOCK_AUTOCMD_BREAKPOINT_HIT = 10,
  /// @brief Fired when a rank enters `MPI_Finalize` synchronization.
  GRIDLOCK_AUTOCMD_FINALIZE_DETECTED = 11,
  /// @brief Fired when keyboard focus moves between editor split panes (`pane_id` populated).
  GRIDLOCK_EVENT_PANE_FOCUS_CHANGED = 12,
  /// @brief Sentinel count of valid @ref gridlock_autocmd_event_kind_e enumerators.
  GRIDLOCK_AUTOCMD_EVENT_COUNT = 13
};

/// @brief Event payload passed to @ref gridlock_autocmd_fn_t callbacks on the GUI thread.
///
/// Only fields relevant to `event_kind` are populated; borrowed strings remain valid solely
/// during the callback invocation. For vetoable `*_PRE` events, setting `*veto = true`
/// short-circuits remaining handlers and cancels the host action.
typedef struct gridlock_autocmd_event_s {
  /// @brief Byte size of @ref gridlock_autocmd_event_t populated by the host.
  uint32_t struct_size;
  /// @brief Event kind enumerator (@ref gridlock_autocmd_event_kind_e).
  int32_t event_kind;
  /// @brief Associated buffer handle, or @ref GRIDLOCK_INVALID_BUF_ID for non-buffer events.
  uint64_t buffer_id;
  /// @brief Associated file path or virtual URI (UTF-8, may be `NULL`).
  const char* file_or_uri_utf8;
  /// @brief Active theme identifier for @ref GRIDLOCK_AUTOCMD_THEME_CHANGED.
  const char* theme_id_utf8;
  /// @brief Stop or diagnostic reason text (UTF-8, may be `NULL`).
  const char* reason_utf8;
  /// @brief Non-NULL on vetoable `*_PRE` events; set `*veto = true` to cancel the action.
  bool* veto;
  /// @brief 0-based line number for cursor, stop, or breakpoint events.
  uint32_t line;
  /// @brief 0-based column number for cursor events.
  uint32_t col;
  /// @brief Previous editor mode for @ref GRIDLOCK_AUTOCMD_MODE_CHANGED.
  int32_t old_mode;
  /// @brief New editor mode for @ref GRIDLOCK_AUTOCMD_MODE_CHANGED.
  int32_t new_mode;
  /// @brief Process exit status for @ref GRIDLOCK_AUTOCMD_BUILD_FINISHED.
  int32_t exit_code;
  /// @brief 0-based MPI rank index for rank-scoped debug events.
  int32_t rank_id;
  /// @brief Total MPI ranks in the active debug session.
  int32_t rank_count;
  /// @brief True when the active theme is dark for @ref GRIDLOCK_AUTOCMD_THEME_CHANGED.
  bool is_dark_theme;
  /// @brief Explicit alignment padding (`0`) before `pane_id`.
  uint8_t _pad[3];
  /// @brief Focused editor split pane ID for @ref GRIDLOCK_EVENT_PANE_FOCUS_CHANGED (`0` if not applicable).
  uint64_t pane_id;
} gridlock_autocmd_event_t;

/// @brief Callback signature invoked synchronously in ascending priority order during dispatch.
///
/// @param[in] plugin_ctx Opaque plugin context registered in @ref gridlock_autocmd_desc_t.
/// @param[in] event Borrowed event payload for the current dispatch.
/// @returns @ref GRIDLOCK_OK on success or a negative @ref GridLockStatusCode.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_autocmd_fn_t)(
    void* plugin_ctx,
    const gridlock_autocmd_event_t* event);

/// @brief Subscription descriptor passed to @ref gridlock_autocmd_api_t::subscribe.
///
/// @par Ordering & Glob Filtering
/// Handlers execute in ascending `priority` order (lower numeric values run first; FIFO on
/// ties). When `pattern_utf8` is non-empty, the host matches it as a glob against
/// `file_or_uri_utf8` before invoking `callback`.
typedef struct gridlock_autocmd_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_autocmd_desc_t)`.
  uint32_t struct_size;
  /// @brief Target event kind (@ref gridlock_autocmd_event_kind_e).
  int32_t event_kind;
  /// @brief Optional glob filter matched against `file_or_uri_utf8` (`"*"` or `NULL` matches all).
  const char* pattern_utf8;
  /// @brief Optional logical group name for bulk removal via `clear_group`.
  const char* group_utf8;
  /// @brief Non-NULL callback function invoked when the event matches.
  gridlock_autocmd_fn_t callback;
  /// @brief Opaque plugin context pointer passed to `callback`.
  void* plugin_ctx;
  /// @brief Dispatch ordering priority (lower numeric values run first; default `0`).
  int32_t priority;
  /// @brief When true, the host unregisters this hook immediately after its first firing.
  bool once;
  /// @brief Explicit tail alignment padding (`0`).
  uint8_t _pad[3];
} gridlock_autocmd_desc_t;

/// @brief Host vtable for subscribing to and removing lifecycle autocmds.
///
/// All hooks owned by a plugin are automatically cleared when that plugin unloads.
typedef struct gridlock_autocmd_api_s {
  /// @brief Byte size of @ref gridlock_autocmd_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.0); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Registers an autocmd described by `desc` and writes its handle to `out_hook_id`.
  GridLockStatus (GRIDLOCK_CALL *subscribe)(void* host_ctx,
                                            const gridlock_autocmd_desc_t* desc,
                                            uint64_t* out_hook_id);
  /// @brief Removes a previously registered autocmd by `hook_id`.
  GridLockStatus (GRIDLOCK_CALL *unsubscribe)(void* host_ctx,
                                              uint64_t hook_id);
  /// @brief Removes all autocmds registered under `group_utf8` by the calling plugin.
  GridLockStatus (GRIDLOCK_CALL *clear_group)(void* host_ctx,
                                              const char* group_utf8);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[12];
} gridlock_autocmd_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_AUTOCMD_API_H */
