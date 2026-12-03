/*
 * plugin_editor_extras_api.h - GridLock Plugin ABI v2.0 Marks, Registers & Diagnostics (Milestone 2)
 *
 * Pure C99 ABI header: struct declarations exposed in v2.0; `marks_regs` and `diag` are NULL in Milestone 1.
 */

#ifndef GRIDLOCK_PLUGIN_EDITOR_EXTRAS_API_H
#define GRIDLOCK_PLUGIN_EDITOR_EXTRAS_API_H

#include "plugin_buf_api.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gridlock_mark_info_s {
  uint32_t struct_size;
  char mark_char;
  gridlock_buf_id_t buffer_id;
  uint32_t line;
  uint32_t col;
  char file_or_uri_utf8[512];
} gridlock_mark_info_t;

typedef struct gridlock_marks_regs_api_s {
  uint32_t struct_size;
  GridLockStatus (GRIDLOCK_CALL *set_mark)(void* host_ctx,
                                           char mark_char,
                                           gridlock_buf_id_t buf_id,
                                           uint32_t line,
                                           uint32_t col);
  GridLockStatus (GRIDLOCK_CALL *get_mark)(void* host_ctx,
                                           char mark_char,
                                           gridlock_mark_info_t* out_mark);
  GridLockStatus (GRIDLOCK_CALL *del_mark)(void* host_ctx, char mark_char);
  GridLockStatus (GRIDLOCK_CALL *get_register)(void* host_ctx,
                                               char reg_char,
                                               char* out_utf8,
                                               size_t cap,
                                               size_t* out_len);
  GridLockStatus (GRIDLOCK_CALL *set_register)(void* host_ctx,
                                               char reg_char,
                                               const char* content_utf8);
} gridlock_marks_regs_api_t;

enum gridlock_diag_severity_e {
  GRIDLOCK_DIAG_HINT = 0,
  GRIDLOCK_DIAG_INFO = 1,
  GRIDLOCK_DIAG_WARNING = 2,
  GRIDLOCK_DIAG_ERROR = 3
};

typedef struct gridlock_diagnostic_item_s {
  uint32_t struct_size;
  uint32_t line;
  uint32_t col;
  uint32_t end_col;
  int32_t severity;
  const char* code_utf8;
  const char* message_utf8;
} gridlock_diagnostic_item_t;

typedef struct gridlock_diag_api_s {
  uint32_t struct_size;
  GridLockStatus (GRIDLOCK_CALL *set_diagnostics)(
      void* host_ctx,
      gridlock_buf_id_t buf_id,
      uint32_t ns_id,
      const gridlock_diagnostic_item_t* items,
      size_t item_count);
  GridLockStatus (GRIDLOCK_CALL *clear_diagnostics)(void* host_ctx,
                                                    gridlock_buf_id_t buf_id,
                                                    uint32_t ns_id);
} gridlock_diag_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_EDITOR_EXTRAS_API_H */
