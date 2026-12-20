/**
 * @file plugin_editor_extras_api.h
 * @brief GridLock Plugin ABI v2.0 cross-file marks, named registers, and diagnostics.
 *
 * Pure C99 ABI header with zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_EDITOR_EXTRAS_API_H
#define GRIDLOCK_PLUGIN_EDITOR_EXTRAS_API_H

#include "plugin_buf_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Resolved editor mark location returned by @ref gridlock_marks_regs_api_t::get_mark.
///
/// Lowercase marks (`'a'..'z'`) are buffer-local; uppercase marks (`'A'..'Z'`) resolve
/// across files via `file_or_uri_utf8` and track edits via `AnchorStore`.
typedef struct gridlock_mark_info_s {
  /// @brief Caller-filled `sizeof(gridlock_mark_info_t)` verified by the host.
  uint32_t struct_size;
  /// @brief ASCII mark identifier (`'a'..'z'` or `'A'..'Z'`).
  char mark_char;
  /// @brief Explicit alignment padding (`0`).
  uint8_t _pad0[3];
  /// @brief Target buffer handle if currently open, or @ref GRIDLOCK_INVALID_BUF_ID.
  gridlock_buf_id_t buffer_id;
  /// @brief 0-based anchor line number.
  uint32_t line;
  /// @brief 0-based anchor column offset.
  uint32_t col;
  /// @brief NUL-terminated UTF-8 file path or virtual URI associated with the mark.
  char file_or_uri_utf8[512];
} gridlock_mark_info_t;

/// @brief Host vtable for cross-file Vim marks and named text registers (`a-z`, `"`, `+`).
///
/// Register reads follow the standard `cap` / `out_len` truncation contract.
typedef struct gridlock_marks_regs_api_s {
  /// @brief Byte size of @ref gridlock_marks_regs_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.0); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Sets mark `mark_char` at 0-based `(line, col)` inside `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *set_mark)(void* host_ctx,
                                           char mark_char,
                                           gridlock_buf_id_t buf_id,
                                           uint32_t line,
                                           uint32_t col);
  /// @brief Populates `out_mark` for `mark_char`, returning @ref GRIDLOCK_ERR_NOT_FOUND if unset.
  GridLockStatus (GRIDLOCK_CALL *get_mark)(void* host_ctx,
                                           char mark_char,
                                           gridlock_mark_info_t* out_mark);
  /// @brief Deletes mark `mark_char` if present.
  GridLockStatus (GRIDLOCK_CALL *del_mark)(void* host_ctx, char mark_char);
  /// @brief Copies the UTF-8 contents of register `reg_char` into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *get_register)(void* host_ctx,
                                               char reg_char,
                                               char* out_utf8,
                                               size_t cap,
                                               size_t* out_len);
  /// @brief Overwrites register `reg_char` with NUL-terminated `content_utf8`.
  GridLockStatus (GRIDLOCK_CALL *set_register)(void* host_ctx,
                                               char reg_char,
                                               const char* content_utf8);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[12];
} gridlock_marks_regs_api_t;

/// @brief Diagnostic severity levels rendered as editor squiggles and gutter markers.
enum gridlock_diag_severity_e {
  /// @brief Subtle informational suggestion or refactoring hint.
  GRIDLOCK_DIAG_HINT = 0,
  /// @brief Informational diagnostic note.
  GRIDLOCK_DIAG_INFO = 1,
  /// @brief Non-fatal warning underlined with the theme warning token.
  GRIDLOCK_DIAG_WARNING = 2,
  /// @brief Fatal error underlined with the theme error token.
  GRIDLOCK_DIAG_ERROR = 3
};

/// @brief Single buffer diagnostic span submitted via @ref gridlock_diag_api_t::set_diagnostics.
///
/// `line`, `col`, and `end_col` are 0-based; when `end_col <= col`, the host highlights
/// the enclosing token or end-of-line marker.
typedef struct gridlock_diagnostic_item_s {
  /// @brief Caller-filled `sizeof(gridlock_diagnostic_item_t)`.
  uint32_t struct_size;
  /// @brief 0-based line index where the diagnostic starts.
  uint32_t line;
  /// @brief 0-based starting column index.
  uint32_t col;
  /// @brief 0-based exclusive ending column index on `line`.
  uint32_t end_col;
  /// @brief Severity level (@ref gridlock_diag_severity_e).
  int32_t severity;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Optional short diagnostic code such as `"MPI001"` (UTF-8, may be `NULL`).
  const char* code_utf8;
  /// @brief Human-readable diagnostic message shown in hover tooltips (UTF-8, required).
  const char* message_utf8;
} gridlock_diagnostic_item_t;

/// @brief File-path-addressed diagnostic entry pushed into Code Diagnostics (ABI v2.1).
///
/// Supports both open editor buffers and unopened workspace files. `line`, `col`,
/// and `end_col` are 1-based (`0` = file-level or unspecified).
typedef struct gridlock_file_diagnostic_item_s {
  /// @brief Caller-filled `sizeof(gridlock_file_diagnostic_item_t)`.
  uint32_t struct_size;
  /// @brief 1-based source line number (`0` = file-level diagnostic).
  uint32_t line;
  /// @brief 1-based starting column (`0` = unspecified).
  uint32_t col;
  /// @brief 1-based exclusive ending column (`0` = unspecified).
  uint32_t end_col;
  /// @brief Severity level (@ref gridlock_diag_severity_e).
  int32_t severity;
  /// @brief 0-based MPI rank associated with the finding, or `-1` if rank-agnostic.
  int32_t rank;
  /// @brief Target source file path (UTF-8, absolute or workspace-relative, required).
  const char* file_utf8;
  /// @brief Optional diagnostic rule/check code such as `"ARCHER-RACE"` (UTF-8, may be `NULL`).
  const char* code_utf8;
  /// @brief Human-readable diagnostic message (UTF-8, required).
  const char* message_utf8;
} gridlock_file_diagnostic_item_t;

/// @brief Host vtable for publishing namespaced diagnostics onto editor buffers.
///
/// Namespace IDs are allocated via @ref gridlock_buf_api_t::create_namespace so multiple
/// linters or plugins never overwrite one another's squiggles.
typedef struct gridlock_diag_api_s {
  /// @brief Byte size of @ref gridlock_diag_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.0); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Atomically replaces all diagnostics in `(buf_id, ns_id)` with `items`.
  GridLockStatus (GRIDLOCK_CALL *set_diagnostics)(
      void* host_ctx,
      gridlock_buf_id_t buf_id,
      uint32_t ns_id,
      const gridlock_diagnostic_item_t* items,
      size_t item_count);
  /// @brief Clears all diagnostics published under `(buf_id, ns_id)`.
  GridLockStatus (GRIDLOCK_CALL *clear_diagnostics)(void* host_ctx,
                                                    gridlock_buf_id_t buf_id,
                                                    uint32_t ns_id);
  /// @brief Atomically replaces all file diagnostics owned by `(plugin, source_utf8)` in Code Diagnostics (ABI v2.1).
  GridLockStatus (GRIDLOCK_CALL *set_file_diagnostics)(
      void* host_ctx,
      const char* source_utf8,
      const gridlock_file_diagnostic_item_t* items,
      size_t item_count);
  /// @brief Clears file diagnostics owned by `(plugin, source_utf8)` (`source_utf8 == NULL` clears all sources for calling plugin) (ABI v2.1).
  GridLockStatus (GRIDLOCK_CALL *clear_file_diagnostics)(void* host_ctx,
                                                         const char* source_utf8);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[10];
} gridlock_diag_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_EDITOR_EXTRAS_API_H */
