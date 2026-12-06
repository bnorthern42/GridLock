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

typedef uint64_t gridlock_buf_id_t;

#define GRIDLOCK_INVALID_BUF_ID ((uint64_t)0u)

enum gridlock_buf_flags_e {
  GRIDLOCK_BUF_FLAG_NONE = 0u,
  GRIDLOCK_BUF_FLAG_READONLY = (1u << 0),
  GRIDLOCK_BUF_FLAG_SCRATCH = (1u << 1),
  GRIDLOCK_BUF_FLAG_FOCUS_TAB = (1u << 2)
};

enum gridlock_virt_text_pos_e {
  GRIDLOCK_VIRT_TEXT_EOL = 0,
  GRIDLOCK_VIRT_TEXT_OVERLAY = 1
};

typedef struct gridlock_extmark_desc_s {
  uint32_t struct_size;
  uint32_t id;
  uint32_t line;
  uint32_t col;
  const char* sign_text_utf8;
  const char* sign_hl_token_utf8;
  const char* virt_text_utf8;
  const char* virt_text_hl_token_utf8;
  int32_t virt_text_pos;
  const char* line_hl_token_utf8;
} gridlock_extmark_desc_t;

typedef struct gridlock_virt_chunk_s {
  const char* text_utf8;
  const char* hl_group_utf8;
} gridlock_virt_chunk_t;

typedef struct gridlock_virt_line_s {
  const gridlock_virt_chunk_t* chunks;
  size_t chunk_count;
} gridlock_virt_line_t;

typedef struct gridlock_buf_api_s {
  uint32_t struct_size;
  GridLockStatus (GRIDLOCK_CALL *open_virtual)(void* host_ctx,
                                               const char* uri_utf8,
                                               const char* title_utf8,
                                               uint32_t flags,
                                               gridlock_buf_id_t* out_buf_id);
  GridLockStatus (GRIDLOCK_CALL *close_buffer)(void* host_ctx,
                                               gridlock_buf_id_t buf_id);
  GridLockStatus (GRIDLOCK_CALL *find_buffer)(void* host_ctx,
                                              const char* path_or_uri_utf8,
                                              gridlock_buf_id_t* out_buf_id);
  GridLockStatus (GRIDLOCK_CALL *get_active_buffer)(void* host_ctx,
                                                    gridlock_buf_id_t* out_buf_id);
  GridLockStatus (GRIDLOCK_CALL *get_line_count)(void* host_ctx,
                                                 gridlock_buf_id_t buf_id,
                                                 uint32_t* out_count);
  GridLockStatus (GRIDLOCK_CALL *get_lines)(void* host_ctx,
                                            gridlock_buf_id_t buf_id,
                                            int32_t start_line,
                                            int32_t end_line,
                                            char* out_utf8,
                                            size_t cap,
                                            size_t* out_len);
  GridLockStatus (GRIDLOCK_CALL *set_lines)(void* host_ctx,
                                            gridlock_buf_id_t buf_id,
                                            int32_t start_line,
                                            int32_t end_line,
                                            const char* const* lines_utf8,
                                            size_t line_count);
  GridLockStatus (GRIDLOCK_CALL *get_cursor)(void* host_ctx,
                                             gridlock_buf_id_t buf_id,
                                             uint32_t* out_line,
                                             uint32_t* out_col);
  GridLockStatus (GRIDLOCK_CALL *set_cursor)(void* host_ctx,
                                             gridlock_buf_id_t buf_id,
                                             uint32_t line,
                                             uint32_t col);
  GridLockStatus (GRIDLOCK_CALL *get_selection)(void* host_ctx,
                                                gridlock_buf_id_t buf_id,
                                                uint32_t* out_start_line,
                                                uint32_t* out_start_col,
                                                uint32_t* out_end_line,
                                                uint32_t* out_end_col,
                                                char* out_utf8,
                                                size_t cap,
                                                size_t* out_len);
  GridLockStatus (GRIDLOCK_CALL *set_selection)(void* host_ctx,
                                                gridlock_buf_id_t buf_id,
                                                uint32_t start_line,
                                                uint32_t start_col,
                                                uint32_t end_line,
                                                uint32_t end_col);
  GridLockStatus (GRIDLOCK_CALL *create_namespace)(void* host_ctx,
                                                   const char* name_utf8,
                                                   uint32_t* out_ns_id);
  GridLockStatus (GRIDLOCK_CALL *set_extmark)(void* host_ctx,
                                              gridlock_buf_id_t buf_id,
                                              uint32_t ns_id,
                                              const gridlock_extmark_desc_t* desc,
                                              uint32_t* out_extmark_id);
  GridLockStatus (GRIDLOCK_CALL *del_extmark)(void* host_ctx,
                                              gridlock_buf_id_t buf_id,
                                              uint32_t ns_id,
                                              uint32_t extmark_id);
  GridLockStatus (GRIDLOCK_CALL *clear_namespace)(void* host_ctx,
                                                  gridlock_buf_id_t buf_id,
                                                  uint32_t ns_id);
  GridLockStatus (GRIDLOCK_CALL *set_extmark_virt_lines)(void* host_ctx,
                                                         gridlock_buf_id_t buf_id,
                                                         uint32_t ns_id,
                                                         uint32_t extmark_id,
                                                         const gridlock_virt_line_t* lines,
                                                         size_t line_count);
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
