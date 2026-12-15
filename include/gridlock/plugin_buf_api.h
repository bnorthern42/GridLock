/**
 * @file plugin_buf_api.h
 * @brief GridLock Plugin ABI v2.0 virtual buffers, cursors, selections, and extmarks.
 *
 * Pure C99 ABI header with zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_BUF_API_H
#define GRIDLOCK_PLUGIN_BUF_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Opaque monotonic handle identifying an open file or virtual editor buffer.
typedef uint64_t gridlock_buf_id_t;

/// @brief Sentinel value representing an invalid or unresolved buffer handle.
#define GRIDLOCK_INVALID_BUF_ID ((uint64_t)0u)

/// @brief Creation option flags passed to @ref gridlock_buf_api_t::open_virtual.
enum gridlock_buf_flags_e {
  /// @brief Default writable, non-scratch buffer behavior.
  GRIDLOCK_BUF_FLAG_NONE = 0u,
  /// @brief Disallows user edits and `set_lines` mutations (@ref GRIDLOCK_ERR_READ_ONLY).
  GRIDLOCK_BUF_FLAG_READONLY = (1u << 0),
  /// @brief Marks buffer as ephemeral (no dirty-save prompts on tab close).
  GRIDLOCK_BUF_FLAG_SCRATCH = (1u << 1),
  /// @brief Activates and focuses the editor tab immediately upon opening.
  GRIDLOCK_BUF_FLAG_FOCUS_TAB = (1u << 2)
};

/// @brief Horizontal placement mode for single-line extmark virtual text.
enum gridlock_virt_text_pos_e {
  /// @brief Renders virtual text after the last character of the anchored line.
  GRIDLOCK_VIRT_TEXT_EOL = 0,
  /// @brief Renders virtual text overlaid starting at the extmark column.
  GRIDLOCK_VIRT_TEXT_OVERLAY = 1
};

/// @brief Semantic kind for plugin-contributed inlay hints (`1 = Type`, `2 = Parameter`).
enum gridlock_inlay_hint_kind_e {
  /// @brief Inferred type annotation pill (for example `: double`).
  GRIDLOCK_INLAY_HINT_TYPE = 1,
  /// @brief Call-site parameter name pill (for example `comm:`).
  GRIDLOCK_INLAY_HINT_PARAMETER = 2
};

/// @brief Descriptor for attaching a plugin-contributed inlay hint pill via `add_inlay_hint`.
///
/// Uses strictly 1-based `line_one_based` and 0-based `column_zero_based` buffer coordinates.
typedef struct gridlock_inlay_hint_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_inlay_hint_desc_t)`.
  uint32_t struct_size;
  /// @brief Hint kind (@ref gridlock_inlay_hint_kind_e: `1 = Type`, `2 = Parameter`).
  uint32_t kind;
  /// @brief 1-based anchor line number inside the target buffer.
  uint64_t line_one_based;
  /// @brief 0-based UTF-8 column offset within `line_one_based`.
  uint64_t column_zero_based;
  /// @brief Displayed pill text (UTF-8, required).
  const char* label_utf8;
  /// @brief Optional hover tooltip text (UTF-8, `NULL` to omit).
  const char* tooltip_utf8;
  /// @brief Non-zero to add leading visual space before the pill.
  uint8_t padding_left;
  /// @brief Non-zero to add trailing visual space after the pill.
  uint8_t padding_right;
  /// @brief Explicit tail alignment padding (`0`).
  uint8_t _pad[6];
} gridlock_inlay_hint_desc_t;

/// @brief Descriptor for creating or updating a buffer extmark via `set_extmark`.
///
/// @par Coordinate & Highlight Semantics
/// Line and column indices are 0-based. Set `id = 0` to allocate a fresh ID, or pass an
/// existing ID within `ns_id` to update it in place. Highlight token strings reference
/// theme semantic groups (for example, `"info"`, `"warning"`, or `"error"`).
typedef struct gridlock_extmark_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_extmark_desc_t)`.
  uint32_t struct_size;
  /// @brief Existing extmark ID to update, or `0` to auto-assign a new ID.
  uint32_t id;
  /// @brief 0-based anchor line index inside the target buffer.
  uint32_t line;
  /// @brief 0-based anchor UTF-8 byte column within `line`.
  uint32_t col;
  /// @brief Optional short gutter sign glyph (UTF-8, `NULL` to omit).
  const char* sign_text_utf8;
  /// @brief Optional highlight token applied to `sign_text_utf8`.
  const char* sign_hl_token_utf8;
  /// @brief Optional inline virtual text rendered on `line` (UTF-8, `NULL` to omit).
  const char* virt_text_utf8;
  /// @brief Optional highlight token applied to `virt_text_utf8`.
  const char* virt_text_hl_token_utf8;
  /// @brief Virtual text placement (@ref gridlock_virt_text_pos_e).
  int32_t virt_text_pos;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Optional full-width background line highlight token (`NULL` to omit).
  const char* line_hl_token_utf8;
} gridlock_extmark_desc_t;

/// @brief Single styled text span within a virtual line below an anchored extmark.
typedef struct gridlock_virt_chunk_s {
  /// @brief UTF-8 text payload for this span (non-NULL).
  const char* text_utf8;
  /// @brief Theme highlight group name such as `"Keyword"`, `"Warning"`, or `"Info"`.
  const char* hl_group_utf8;
} gridlock_virt_chunk_t;

/// @brief Non-editable virtual line composed of styled chunks rendered below an extmark.
typedef struct gridlock_virt_line_s {
  /// @brief Array of `chunk_count` styled text spans.
  const gridlock_virt_chunk_t* chunks;
  /// @brief Number of elements in `chunks`.
  size_t chunk_count;
} gridlock_virt_line_t;

/// @brief Host vtable for virtual buffers, line ranges, cursors, selections, and extmarks.
///
/// @par Line Range & Threading Invariants
/// All line ranges `[start_line, end_line)` are 0-based half-open intervals; passing
/// `end_line == -1` addresses the end of the buffer. Extmarks and virtual lines track edits
/// automatically via the host `AnchorStore` and must be called on the GUI thread.
typedef struct gridlock_buf_api_s {
  /// @brief Byte size of @ref gridlock_buf_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.0); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Opens or reuses a virtual buffer keyed by `uri_utf8` with `flags`.
  GridLockStatus (GRIDLOCK_CALL *open_virtual)(void* host_ctx,
                                               const char* uri_utf8,
                                               const char* title_utf8,
                                               uint32_t flags,
                                               gridlock_buf_id_t* out_buf_id);
  /// @brief Closes a plugin-owned virtual buffer and removes its tab if open.
  GridLockStatus (GRIDLOCK_CALL *close_buffer)(void* host_ctx,
                                               gridlock_buf_id_t buf_id);
  /// @brief Resolves an open file path or virtual URI to its @ref gridlock_buf_id_t.
  GridLockStatus (GRIDLOCK_CALL *find_buffer)(void* host_ctx,
                                              const char* path_or_uri_utf8,
                                              gridlock_buf_id_t* out_buf_id);
  /// @brief Returns the currently focused editor buffer ID in `out_buf_id`.
  GridLockStatus (GRIDLOCK_CALL *get_active_buffer)(void* host_ctx,
                                                    gridlock_buf_id_t* out_buf_id);
  /// @brief Writes the total line count of `buf_id` into `out_count`.
  GridLockStatus (GRIDLOCK_CALL *get_line_count)(void* host_ctx,
                                                 gridlock_buf_id_t buf_id,
                                                 uint32_t* out_count);
  /// @brief Copies `\n`-joined lines `[start_line, end_line)` into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *get_lines)(void* host_ctx,
                                            gridlock_buf_id_t buf_id,
                                            int32_t start_line,
                                            int32_t end_line,
                                            char* out_utf8,
                                            size_t cap,
                                            size_t* out_len);
  /// @brief Replaces lines `[start_line, end_line)` with `line_count` UTF-8 strings.
  GridLockStatus (GRIDLOCK_CALL *set_lines)(void* host_ctx,
                                            gridlock_buf_id_t buf_id,
                                            int32_t start_line,
                                            int32_t end_line,
                                            const char* const* lines_utf8,
                                            size_t line_count);
  /// @brief Reads the primary 0-based cursor `(line, col)` in `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *get_cursor)(void* host_ctx,
                                             gridlock_buf_id_t buf_id,
                                             uint32_t* out_line,
                                             uint32_t* out_col);
  /// @brief Moves the primary 0-based cursor in `buf_id` to `(line, col)` (clamped).
  GridLockStatus (GRIDLOCK_CALL *set_cursor)(void* host_ctx,
                                             gridlock_buf_id_t buf_id,
                                             uint32_t line,
                                             uint32_t col);
  /// @brief Reads the primary selection endpoints and selected UTF-8 text from `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *get_selection)(void* host_ctx,
                                                gridlock_buf_id_t buf_id,
                                                uint32_t* out_start_line,
                                                uint32_t* out_start_col,
                                                uint32_t* out_end_line,
                                                uint32_t* out_end_col,
                                                char* out_utf8,
                                                size_t cap,
                                                size_t* out_len);
  /// @brief Sets the primary selection span on `buf_id` using 0-based coordinates.
  GridLockStatus (GRIDLOCK_CALL *set_selection)(void* host_ctx,
                                                gridlock_buf_id_t buf_id,
                                                uint32_t start_line,
                                                uint32_t start_col,
                                                uint32_t end_line,
                                                uint32_t end_col);
  /// @brief Creates or looks up a named extmark/diagnostic namespace ID.
  GridLockStatus (GRIDLOCK_CALL *create_namespace)(void* host_ctx,
                                                   const char* name_utf8,
                                                   uint32_t* out_ns_id);
  /// @brief Creates or updates an extmark inside `(buf_id, ns_id)` and returns its ID.
  GridLockStatus (GRIDLOCK_CALL *set_extmark)(void* host_ctx,
                                              gridlock_buf_id_t buf_id,
                                              uint32_t ns_id,
                                              const gridlock_extmark_desc_t* desc,
                                              uint32_t* out_extmark_id);
  /// @brief Deletes a single extmark and any attached virtual lines from `(buf_id, ns_id)`.
  GridLockStatus (GRIDLOCK_CALL *del_extmark)(void* host_ctx,
                                              gridlock_buf_id_t buf_id,
                                              uint32_t ns_id,
                                              uint32_t extmark_id);
  /// @brief Removes all extmarks belonging to `ns_id` from `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *clear_namespace)(void* host_ctx,
                                                  gridlock_buf_id_t buf_id,
                                                  uint32_t ns_id);
  /// @brief Attaches or replaces virtual lines rendered below `extmark_id`.
  GridLockStatus (GRIDLOCK_CALL *set_extmark_virt_lines)(void* host_ctx,
                                                         gridlock_buf_id_t buf_id,
                                                         uint32_t ns_id,
                                                         uint32_t extmark_id,
                                                         const gridlock_virt_line_t* lines,
                                                         size_t line_count);
  /// @brief Serializes the virtual lines attached to `extmark_id` as UTF-8 JSON.
  GridLockStatus (GRIDLOCK_CALL *get_extmark_virt_lines)(void* host_ctx,
                                                         gridlock_buf_id_t buf_id,
                                                         uint32_t ns_id,
                                                         uint32_t extmark_id,
                                                         char* out_json_utf8,
                                                         size_t cap,
                                                         size_t* out_len);
  /// @brief Sets the folded/expanded state of a 1-based `[start_line, end_line]` range in `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *set_fold_state)(void* host_ctx,
                                                 uint64_t buf_id,
                                                 uint64_t start_line,
                                                 uint64_t end_line,
                                                 bool folded);
  /// @brief Toggles the enclosing fold block at 1-based `line` in `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *toggle_fold_at)(void* host_ctx,
                                                 uint64_t buf_id,
                                                 uint64_t line);
  /// @brief Attaches a plugin-owned inlay hint pill to `buf_id` and returns its non-zero hint ID (`0` on error).
  uint64_t (GRIDLOCK_CALL *add_inlay_hint)(void* host_ctx,
                                           uint64_t buf_id,
                                           const gridlock_inlay_hint_desc_t* desc);
  /// @brief Clears a single plugin-owned inlay hint (`hint_id > 0`) or all hints owned by this plugin (`0`).
  GridLockStatus (GRIDLOCK_CALL *clear_inlay_hints)(void* host_ctx,
                                                    uint64_t buf_id,
                                                    uint64_t hint_id_or_zero_for_all);
  /// @brief Expands a TextMate/LSP snippet template at 1-based `line`, 0-based `column` in `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *insert_snippet)(void* host_ctx,
                                                 uint64_t buf_id,
                                                 uint64_t line,
                                                 uint64_t column,
                                                 const char* snippet_utf8);
  /// @brief Formats 1-based `[start_line, end_line]` (`0, 0` = whole buffer) asynchronously via host formatter.
  GridLockStatus (GRIDLOCK_CALL *format_buffer)(void* host_ctx,
                                                uint64_t buf_id,
                                                uint64_t start_line,
                                                uint64_t end_line);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[12];
} gridlock_buf_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_BUF_API_H */
