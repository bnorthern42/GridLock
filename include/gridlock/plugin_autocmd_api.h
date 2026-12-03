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

enum gridlock_autocmd_event_kind_e {
  GRIDLOCK_AUTOCMD_BUF_READ_POST = 0,
  GRIDLOCK_AUTOCMD_BUF_WRITE_PRE = 1,
  GRIDLOCK_AUTOCMD_BUF_WRITE_POST = 2,
  GRIDLOCK_AUTOCMD_CURSOR_MOVED = 3,
  GRIDLOCK_AUTOCMD_MODE_CHANGED = 4,
  GRIDLOCK_AUTOCMD_BUILD_FINISHED = 5,
  GRIDLOCK_AUTOCMD_THEME_CHANGED = 6,
  GRIDLOCK_AUTOCMD_DEBUG_LAUNCH_PRE = 7,
  GRIDLOCK_AUTOCMD_DEBUG_SESSION_START = 8,
  GRIDLOCK_AUTOCMD_RANK_STOPPED = 9,
  GRIDLOCK_AUTOCMD_BREAKPOINT_HIT = 10,
  GRIDLOCK_AUTOCMD_FINALIZE_DETECTED = 11,
  GRIDLOCK_AUTOCMD_EVENT_COUNT = 12
};

typedef struct gridlock_autocmd_event_s {
  uint32_t struct_size;
  int32_t event_kind;
  uint64_t buffer_id;
  const char* file_or_uri_utf8;
  uint32_t line;
  uint32_t col;
  int32_t old_mode;
  int32_t new_mode;
  int32_t exit_code;
  const char* theme_id_utf8;
  bool is_dark_theme;
  int32_t rank_id;
  int32_t rank_count;
  const char* reason_utf8;
  bool* veto;
} gridlock_autocmd_event_t;

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_autocmd_fn_t)(
    void* plugin_ctx,
    const gridlock_autocmd_event_t* event);

typedef struct gridlock_autocmd_desc_s {
  uint32_t struct_size;
  int32_t event_kind;
  int32_t priority;
  const char* pattern_utf8;
  const char* group_utf8;
  bool once;
  gridlock_autocmd_fn_t callback;
  void* plugin_ctx;
} gridlock_autocmd_desc_t;

typedef struct gridlock_autocmd_api_s {
  uint32_t struct_size;
  GridLockStatus (GRIDLOCK_CALL *subscribe)(void* host_ctx,
                                            const gridlock_autocmd_desc_t* desc,
                                            uint64_t* out_hook_id);
  GridLockStatus (GRIDLOCK_CALL *unsubscribe)(void* host_ctx,
                                              uint64_t hook_id);
  GridLockStatus (GRIDLOCK_CALL *clear_group)(void* host_ctx,
                                              const char* group_utf8);
} gridlock_autocmd_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_AUTOCMD_API_H */
