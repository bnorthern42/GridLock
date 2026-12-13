/*
 * plugin_editor_extras_api.h - GridLock Plugin ABI v2.0 Marks, Registers & Diagnostics
 *
 * Pure C99 ABI header: cross-file marks, named registers, and namespaced plugin diagnostics.
 */

#ifndef GRIDLOCK_PLUGIN_EDITOR_EXTRAS_API_H
#define GRIDLOCK_PLUGIN_EDITOR_EXTRAS_API_H

#include "plugin_buf_api.h"

#ifdef __cplusplus
extern "C" {
#endif

// Resolved editor mark location returned by `gridlock_marks_regs_api_t::get_mark`.
// Lowercase marks (`'a'..'z'`) are buffer-local; uppercase marks (`'A'..'Z'`)
// resolve across files via `file_or_uri_utf8` and track edits via `AnchorStore`.
typedef struct gridlock_mark_info_s {
  // Caller-filled `sizeof(gridlock_mark_info_t)` verified by the host.
  uint32_t struct_size;
  // ASCII mark identifier (`'a'..'z'` or `'A'..'Z'`).
  char mark_char;
  // Target buffer handle if currently open, or `GRIDLOCK_INVALID_BUF_ID`.
  gridlock_buf_id_t buffer_id;
  // 0-based anchor line number.
  uint32_t line;
  // 0-based anchor column offset.
  uint32_t col;
  // NUL-terminated UTF-8 file path or virtual URI associated with the mark.
  char file_or_uri_utf8[512];
} gridlock_mark_info_t;

// Host vtable for cross-file Vim marks and named text registers (`a-z`, `"`, `+`).
// Register reads follow the standard `cap` / `out_len` truncation contract.
typedef struct gridlock_marks_regs_api_s {
  // Byte size of `gridlock_marks_regs_api_t` populated by the host.
  uint32_t struct_size;
  // Sets mark `mark_char` at 0-based `(line, col)` inside `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *set_mark)(void* host_ctx,
                                           char mark_char,
                                           gridlock_buf_id_t buf_id,
                                           uint32_t line,
                                           uint32_t col);
  // Populates `out_mark` for `mark_char`, returning `GRIDLOCK_ERR_NOT_FOUND` if unset.
  GridLockStatus (GRIDLOCK_CALL *get_mark)(void* host_ctx,
                                           char mark_char,
                                           gridlock_mark_info_t* out_mark);
  // Deletes mark `mark_char` if present.
  GridLockStatus (GRIDLOCK_CALL *del_mark)(void* host_ctx, char mark_char);
  // Copies the UTF-8 contents of register `reg_char` into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *get_register)(void* host_ctx,
                                               char reg_char,
                                               char* out_utf8,
                                               size_t cap,
                                               size_t* out_len);
  // Overwrites register `reg_char` with NUL-terminated `content_utf8`.
  GridLockStatus (GRIDLOCK_CALL *set_register)(void* host_ctx,
                                               char reg_char,
                                               const char* content_utf8);
} gridlock_marks_regs_api_t;

// Diagnostic severity levels rendered as editor squiggles and gutter markers.
enum gridlock_diag_severity_e {
  // Subtle informational suggestion or refactoring hint.
  GRIDLOCK_DIAG_HINT = 0,
  // Informational diagnostic note.
  GRIDLOCK_DIAG_INFO = 1,
  // Non-fatal warning underlined with the theme warning token.
  GRIDLOCK_DIAG_WARNING = 2,
  // Fatal error underlined with the theme error token.
  GRIDLOCK_DIAG_ERROR = 3
};

// Single buffer diagnostic span submitted via `gridlock_diag_api_t::set_diagnostics`.
// `line`, `col`, and `end_col` are 0-based; when `end_col <= col`, the host
// highlights the enclosing token or end-of-line marker.
typedef struct gridlock_diagnostic_item_s {
  // Caller-filled `sizeof(gridlock_diagnostic_item_t)`.
  uint32_t struct_size;
  // 0-based line index where the diagnostic starts.
  uint32_t line;
  // 0-based starting column index.
  uint32_t col;
  // 0-based exclusive ending column index on `line`.
  uint32_t end_col;
  // Severity level (`gridlock_diag_severity_e`).
  int32_t severity;
  // Optional short diagnostic code such as `"MPI001"` (UTF-8, may be NULL).
  const char* code_utf8;
  // Human-readable diagnostic message shown in hover tooltips (UTF-8, required).
  const char* message_utf8;
} gridlock_diagnostic_item_t;

// Host vtable for publishing namespaced diagnostics onto editor buffers.
// Namespace IDs are allocated via `gridlock_buf_api_t::create_namespace` so
// multiple linters or plugins never overwrite one another's squiggles.
typedef struct gridlock_diag_api_s {
  // Byte size of `gridlock_diag_api_t` populated by the host.
  uint32_t struct_size;
  // Atomically replaces all diagnostics in `(buf_id, ns_id)` with `items`.
  GridLockStatus (GRIDLOCK_CALL *set_diagnostics)(
      void* host_ctx,
      gridlock_buf_id_t buf_id,
      uint32_t ns_id,
      const gridlock_diagnostic_item_t* items,
      size_t item_count);
  // Clears all diagnostics published under `(buf_id, ns_id)`.
  GridLockStatus (GRIDLOCK_CALL *clear_diagnostics)(void* host_ctx,
                                                    gridlock_buf_id_t buf_id,
                                                    uint32_t ns_id);
} gridlock_diag_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_EDITOR_EXTRAS_API_H */
