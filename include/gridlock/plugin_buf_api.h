/*
 * plugin_buf_api.h - GridLock Plugin ABI v2.0 Virtual Buffers & Extmarks
 *
 * Pure C99 ABI header: zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_BUF_API_H
#define GRIDLOCK_PLUGIN_BUF_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

// Opaque monotonic handle identifying an open file or virtual editor buffer.
typedef uint64_t gridlock_buf_id_t;

// Sentinel value representing an invalid or unresolved buffer handle.
#define GRIDLOCK_INVALID_BUF_ID ((uint64_t)0u)

// Creation option flags passed to `gridlock_buf_api_t::open_virtual`.
enum gridlock_buf_flags_e {
  // Default writable, non-scratch buffer behavior.
  GRIDLOCK_BUF_FLAG_NONE = 0u,
  // Disallows user edits and `set_lines` mutations (`GRIDLOCK_ERR_READ_ONLY`).
  GRIDLOCK_BUF_FLAG_READONLY = (1u << 0),
  // Marks buffer as ephemeral (no dirty-save prompts on tab close).
  GRIDLOCK_BUF_FLAG_SCRATCH = (1u << 1),
  // Activates and focuses the editor tab immediately upon opening.
  GRIDLOCK_BUF_FLAG_FOCUS_TAB = (1u << 2)
};

// Horizontal placement mode for single-line extmark virtual text.
enum gridlock_virt_text_pos_e {
  // Renders virtual text after the last character of the anchored line.
  GRIDLOCK_VIRT_TEXT_EOL = 0,
  // Renders virtual text overlaid starting at the extmark column.
  GRIDLOCK_VIRT_TEXT_OVERLAY = 1
};

// Descriptor for creating or updating a buffer extmark via `set_extmark`.
// Line and column indices are 0-based. Set `id = 0` to allocate a fresh ID, or
// pass an existing ID within `ns_id` to update it in place. Highlight token
// strings reference theme semantic groups (e.g., `"info"`, `"warning"`, `"error"`).
typedef struct gridlock_extmark_desc_s {
  // Caller-filled `sizeof(gridlock_extmark_desc_t)`.
  uint32_t struct_size;
  // Existing extmark ID to update, or 0 to auto-assign a new ID.
  uint32_t id;
  // 0-based anchor line index inside the target buffer.
  uint32_t line;
  // 0-based anchor UTF-8 byte column within `line`.
  uint32_t col;
  // Optional short gutter sign glyph (UTF-8, NULL to omit).
  const char* sign_text_utf8;
  // Optional highlight token applied to `sign_text_utf8`.
  const char* sign_hl_token_utf8;
  // Optional inline virtual text rendered on `line` (UTF-8, NULL to omit).
  const char* virt_text_utf8;
  // Optional highlight token applied to `virt_text_utf8`.
  const char* virt_text_hl_token_utf8;
  // Virtual text placement (`gridlock_virt_text_pos_e`).
  int32_t virt_text_pos;
  // Optional full-width background line highlight token (NULL to omit).
  const char* line_hl_token_utf8;
} gridlock_extmark_desc_t;

// Single styled text span within a virtual line below an anchored extmark.
typedef struct gridlock_virt_chunk_s {
  // UTF-8 text payload for this span (non-NULL).
  const char* text_utf8;
  // Theme highlight group name such as `"Keyword"`, `"Warning"`, or `"Info"`.
  const char* hl_group_utf8;
} gridlock_virt_chunk_t;

// Non-editable virtual line composed of styled chunks rendered below an extmark.
typedef struct gridlock_virt_line_s {
  // Array of `chunk_count` styled text spans.
  const gridlock_virt_chunk_t* chunks;
  // Number of elements in `chunks`.
  size_t chunk_count;
} gridlock_virt_line_t;

// Host vtable for virtual buffers, line ranges, cursors, selections, and extmarks.
// All line ranges `[start_line, end_line)` are 0-based half-open intervals;
// `end_line == -1` addresses the end of the buffer. Extmarks and virtual lines
// track edits automatically via the host `AnchorStore` and must be called on
// the GUI thread.
typedef struct gridlock_buf_api_s {
  // Byte size of `gridlock_buf_api_t` populated by the host.
  uint32_t struct_size;
  // Opens or reuses a virtual buffer keyed by `uri_utf8` with `flags`.
  GridLockStatus (GRIDLOCK_CALL *open_virtual)(void* host_ctx,
                                               const char* uri_utf8,
                                               const char* title_utf8,
                                               uint32_t flags,
                                               gridlock_buf_id_t* out_buf_id);
  // Closes a plugin-owned virtual buffer and removes its tab if open.
  GridLockStatus (GRIDLOCK_CALL *close_buffer)(void* host_ctx,
                                               gridlock_buf_id_t buf_id);
  // Resolves an open file path or virtual URI to its `gridlock_buf_id_t`.
  GridLockStatus (GRIDLOCK_CALL *find_buffer)(void* host_ctx,
                                              const char* path_or_uri_utf8,
                                              gridlock_buf_id_t* out_buf_id);
  // Returns the currently focused editor buffer ID in `out_buf_id`.
  GridLockStatus (GRIDLOCK_CALL *get_active_buffer)(void* host_ctx,
                                                    gridlock_buf_id_t* out_buf_id);
  // Writes the total line count of `buf_id` into `out_count`.
  GridLockStatus (GRIDLOCK_CALL *get_line_count)(void* host_ctx,
                                                 gridlock_buf_id_t buf_id,
                                                 uint32_t* out_count);
  // Copies `\n`-joined lines `[start_line, end_line)` into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *get_lines)(void* host_ctx,
                                            gridlock_buf_id_t buf_id,
                                            int32_t start_line,
                                            int32_t end_line,
                                            char* out_utf8,
                                            size_t cap,
                                            size_t* out_len);
  // Replaces lines `[start_line, end_line)` with `line_count` UTF-8 strings.
  GridLockStatus (GRIDLOCK_CALL *set_lines)(void* host_ctx,
                                            gridlock_buf_id_t buf_id,
                                            int32_t start_line,
                                            int32_t end_line,
                                            const char* const* lines_utf8,
                                            size_t line_count);
  // Reads the primary 0-based cursor `(line, col)` in `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *get_cursor)(void* host_ctx,
                                             gridlock_buf_id_t buf_id,
                                             uint32_t* out_line,
                                             uint32_t* out_col);
  // Moves the primary 0-based cursor in `buf_id` to `(line, col)` (clamped).
  GridLockStatus (GRIDLOCK_CALL *set_cursor)(void* host_ctx,
                                             gridlock_buf_id_t buf_id,
                                             uint32_t line,
                                             uint32_t col);
  // Reads the primary selection endpoints and selected UTF-8 text from `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *get_selection)(void* host_ctx,
                                                gridlock_buf_id_t buf_id,
                                                uint32_t* out_start_line,
                                                uint32_t* out_start_col,
                                                uint32_t* out_end_line,
                                                uint32_t* out_end_col,
                                                char* out_utf8,
                                                size_t cap,
                                                size_t* out_len);
  // Sets the primary selection span on `buf_id` using 0-based coordinates.
  GridLockStatus (GRIDLOCK_CALL *set_selection)(void* host_ctx,
                                                gridlock_buf_id_t buf_id,
                                                uint32_t start_line,
                                                uint32_t start_col,
                                                uint32_t end_line,
                                                uint32_t end_col);
  // Creates or looks up a named extmark/diagnostic namespace ID.
  GridLockStatus (GRIDLOCK_CALL *create_namespace)(void* host_ctx,
                                                   const char* name_utf8,
                                                   uint32_t* out_ns_id);
  // Creates or updates an extmark inside `(buf_id, ns_id)` and returns its ID.
  GridLockStatus (GRIDLOCK_CALL *set_extmark)(void* host_ctx,
                                              gridlock_buf_id_t buf_id,
                                              uint32_t ns_id,
                                              const gridlock_extmark_desc_t* desc,
                                              uint32_t* out_extmark_id);
  // Deletes a single extmark and any attached virtual lines from `(buf_id, ns_id)`.
  GridLockStatus (GRIDLOCK_CALL *del_extmark)(void* host_ctx,
                                              gridlock_buf_id_t buf_id,
                                              uint32_t ns_id,
                                              uint32_t extmark_id);
  // Removes all extmarks belonging to `ns_id` from `buf_id`.
  GridLockStatus (GRIDLOCK_CALL *clear_namespace)(void* host_ctx,
                                                  gridlock_buf_id_t buf_id,
                                                  uint32_t ns_id);
  // Attaches or replaces virtual lines rendered below `extmark_id`.
  GridLockStatus (GRIDLOCK_CALL *set_extmark_virt_lines)(void* host_ctx,
                                                         gridlock_buf_id_t buf_id,
                                                         uint32_t ns_id,
                                                         uint32_t extmark_id,
                                                         const gridlock_virt_line_t* lines,
                                                         size_t line_count);
  // Serializes the virtual lines attached to `extmark_id` as UTF-8 JSON.
  GridLockStatus (GRIDLOCK_CALL *get_extmark_virt_lines)(void* host_ctx,
                                                         gridlock_buf_id_t buf_id,
                                                         uint32_t ns_id,
                                                         uint32_t extmark_id,
                                                         char* out_json_utf8,
                                                         size_t cap,
                                                         size_t* out_len);
} gridlock_buf_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_BUF_API_H */
