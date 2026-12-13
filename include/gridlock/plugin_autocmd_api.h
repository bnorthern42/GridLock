/*
 * plugin_autocmd_api.h - GridLock Plugin ABI v2.0 Ordered & Vetoable Autocmds
 *
 * Pure C99 ABI header: zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_AUTOCMD_API_H
#define GRIDLOCK_PLUGIN_AUTOCMD_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

// Host lifecycle event types subscribable through `gridlock_autocmd_api_t`.
// `*_PRE` events provide a non-NULL `veto` pointer allowing handlers to cancel
// the pending save or launch; `*_POST` and runtime notifications pass `veto == NULL`.
enum gridlock_autocmd_event_kind_e {
  // Fired after a file or virtual buffer finishes loading.
  GRIDLOCK_AUTOCMD_BUF_READ_POST = 0,
  // Vetoable hook fired immediately before writing a buffer to disk.
  GRIDLOCK_AUTOCMD_BUF_WRITE_PRE = 1,
  // Fired after a buffer save completes on disk.
  GRIDLOCK_AUTOCMD_BUF_WRITE_POST = 2,
  // Fired when the active editor primary cursor moves.
  GRIDLOCK_AUTOCMD_CURSOR_MOVED = 3,
  // Fired when the editor switches Vim or keymap modes.
  GRIDLOCK_AUTOCMD_MODE_CHANGED = 4,
  // Fired when a workspace build process finishes with `exit_code`.
  GRIDLOCK_AUTOCMD_BUILD_FINISHED = 5,
  // Fired after the active theme ID or light/dark polarity changes.
  GRIDLOCK_AUTOCMD_THEME_CHANGED = 6,
  // Vetoable hook fired immediately before launching a debug session.
  GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE = 7,
  // Fired once a debug session starts across `rank_count` MPI ranks.
  GRIDLOCK_AUTOCMD_DEBUG_SESSION_START = 8,
  // Fired when `rank_id` transitions to a stopped state.
  GRIDLOCK_AUTOCMD_RANK_STOPPED = 9,
  // Fired when a rank suspends specifically on a breakpoint hit.
  GRIDLOCK_AUTOCMD_BREAKPOINT_HIT = 10,
  // Fired when a rank enters `MPI_Finalize` synchronization.
  GRIDLOCK_AUTOCMD_FINALIZE_DETECTED = 11,
  // Sentinel count of valid `gridlock_autocmd_event_kind_e` enumerators.
  GRIDLOCK_AUTOCMD_EVENT_COUNT = 12
};

// Event payload passed to `gridlock_autocmd_fn_t` callbacks on the GUI thread.
// Only fields relevant to `event_kind` are populated; borrowed strings remain
// valid solely during the callback invocation. For vetoable `*_PRE` events,
// setting `*veto = true` aborts dispatch and cancels the host action.
typedef struct gridlock_autocmd_event_s {
  // Byte size of `gridlock_autocmd_event_t` populated by the host.
  uint32_t struct_size;
  // Event kind enumerator (`gridlock_autocmd_event_kind_e`).
  int32_t event_kind;
  // Associated buffer handle, or `GRIDLOCK_INVALID_BUF_ID` if non-buffer event.
  uint64_t buffer_id;
  // Associated file path or virtual URI (UTF-8, may be NULL).
  const char* file_or_uri_utf8;
  // 0-based line number for cursor/stop/breakpoint events.
  uint32_t line;
  // 0-based column number for cursor events.
  uint32_t col;
  // Previous editor mode for `GRIDLOCK_AUTOCMD_MODE_CHANGED`.
  int32_t old_mode;
  // New editor mode for `GRIDLOCK_AUTOCMD_MODE_CHANGED`.
  int32_t new_mode;
  // Process exit status for `GRIDLOCK_AUTOCMD_BUILD_FINISHED`.
  int32_t exit_code;
  // Active theme identifier for `GRIDLOCK_AUTOCMD_THEME_CHANGED`.
  const char* theme_id_utf8;
  // True when the active theme is dark for `GRIDLOCK_AUTOCMD_THEME_CHANGED`.
  bool is_dark_theme;
  // 0-based MPI rank index for rank-scoped debug events.
  int32_t rank_id;
  // Total MPI ranks in the active debug session.
  int32_t rank_count;
  // Stop or diagnostic reason text (UTF-8, may be NULL).
  const char* reason_utf8;
  // Non-NULL on vetoable `*_PRE` events; set `*veto = true` to cancel the action.
  bool* veto;
} gridlock_autocmd_event_t;

// Callback signature invoked synchronously in ascending priority order during dispatch.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_autocmd_fn_t)(
    void* plugin_ctx,
    const gridlock_autocmd_event_t* event);

// Subscription descriptor passed to `gridlock_autocmd_api_t::subscribe`.
// Handlers execute in ascending `priority` order (lower runs first; FIFO on
// ties). When `pattern_utf8` is non-empty, the host matches it as a glob
// against `file_or_uri_utf8` before invoking `callback`.
typedef struct gridlock_autocmd_desc_s {
  // Caller-filled `sizeof(gridlock_autocmd_desc_t)`.
  uint32_t struct_size;
  // Target event kind (`gridlock_autocmd_event_kind_e`).
  int32_t event_kind;
  // Dispatch ordering priority (lower numeric values run first; default 0).
  int32_t priority;
  // Optional glob filter matched against `file_or_uri_utf8` (`"*"` or NULL matches all).
  const char* pattern_utf8;
  // Optional logical group name for bulk removal via `clear_group`.
  const char* group_utf8;
  // When true, the host unregisters this hook immediately after its first firing.
  bool once;
  // Non-NULL callback function invoked when the event matches.
  gridlock_autocmd_fn_t callback;
  // Opaque plugin context pointer passed to `callback`.
  void* plugin_ctx;
} gridlock_autocmd_desc_t;

// Host vtable for subscribing to and removing lifecycle autocmds.
// All hooks owned by a plugin are automatically cleared when that plugin unloads.
typedef struct gridlock_autocmd_api_s {
  // Byte size of `gridlock_autocmd_api_t` populated by the host.
  uint32_t struct_size;
  // Registers an autocmd described by `desc` and writes its handle to `out_hook_id`.
  GridLockStatus (GRIDLOCK_CALL *subscribe)(void* host_ctx,
                                            const gridlock_autocmd_desc_t* desc,
                                            uint64_t* out_hook_id);
  // Removes a previously registered autocmd by `hook_id`.
  GridLockStatus (GRIDLOCK_CALL *unsubscribe)(void* host_ctx,
                                              uint64_t hook_id);
  // Removes all autocmds registered under `group_utf8` by the calling plugin.
  GridLockStatus (GRIDLOCK_CALL *clear_group)(void* host_ctx,
                                              const char* group_utf8);
} gridlock_autocmd_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_AUTOCMD_API_H */
