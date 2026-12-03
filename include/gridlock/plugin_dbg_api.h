/*
 * plugin_dbg_api.h - GridLock Plugin ABI v2.0 Debugger & MPI Sub-Table (Milestone 2)
 *
 * Pure C99 ABI header: struct declarations exposed in v2.0; `host->dbg` is NULL in Milestone 1.
 */

#ifndef GRIDLOCK_PLUGIN_DBG_API_H
#define GRIDLOCK_PLUGIN_DBG_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

struct gridlock_host_api_s;

typedef struct GridLockStopInfo {
  uint32_t struct_size;
  uint32_t abi_major;
  uint32_t abi_minor;
  uint32_t reserved_flags;
  int32_t rank;
  int32_t thread_id;
  int32_t line;
  int32_t frame_level;
  uint64_t pc_address;
  const char* reason_utf8;
  const char* file_utf8;
  const char* function_utf8;
} GridLockStopInfo;

typedef struct GridLockVariableContext {
  uint32_t struct_size;
  uint32_t abi_major;
  uint32_t abi_minor;
  uint32_t reserved_flags;
  int32_t rank;
  int32_t frame_level;
  uint64_t address;
  size_t byte_size;
  const char* action_id_utf8;
  const char* name_utf8;
  const char* expression_utf8;
  const char* type_utf8;
  const char* value_utf8;
} GridLockVariableContext;

typedef struct GridLockTypeInfo {
  uint32_t struct_size;
  uint32_t abi_major;
  uint32_t abi_minor;
  uint32_t reserved_flags;
  uint64_t byte_size;
  int32_t is_pointer;
  int32_t is_contiguous_container;
  char type_name_utf8[256];
} GridLockTypeInfo;

typedef struct GridLockContiguousRange {
  uint32_t struct_size;
  uint32_t abi_major;
  uint32_t abi_minor;
  uint32_t reserved_flags;
  uint64_t data_address;
  uint64_t element_count;
  uint64_t element_size;
  char element_type_utf8[128];
  char container_type_utf8[256];
} GridLockContiguousRange;

typedef GridLockStatus (GRIDLOCK_CALL *GridLockVariableActionCallback)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const GridLockVariableContext* var_ctx);

typedef struct gridlock_dbg_api_s {
  uint32_t struct_size;
  GridLockStatus (GRIDLOCK_CALL *get_rank_count)(void* host_ctx, int32_t* out_ranks);
  GridLockStatus (GRIDLOCK_CALL *get_active_rank)(void* host_ctx, int32_t* out_rank);
  GridLockStatus (GRIDLOCK_CALL *eval_expr)(void* host_ctx,
                                            int32_t rank,
                                            const char* expr_utf8,
                                            char* out_utf8,
                                            size_t cap,
                                            size_t* out_len);
  GridLockStatus (GRIDLOCK_CALL *read_memory)(void* host_ctx,
                                              int32_t rank,
                                              uint64_t address,
                                              void* out_bytes,
                                              size_t num_bytes,
                                              size_t* out_read);
  GridLockStatus (GRIDLOCK_CALL *write_memory)(void* host_ctx,
                                               int32_t rank,
                                               uint64_t address,
                                               const void* in_bytes,
                                               size_t num_bytes,
                                               size_t* out_written);
  GridLockStatus (GRIDLOCK_CALL *set_breakpoint)(void* host_ctx,
                                                 const char* file_utf8,
                                                 int32_t line,
                                                 const char* condition_utf8,
                                                 int32_t* out_bp_id);
  GridLockStatus (GRIDLOCK_CALL *remove_breakpoint)(void* host_ctx, int32_t bp_id);
  GridLockStatus (GRIDLOCK_CALL *query_type_info)(void* host_ctx,
                                                  int32_t rank,
                                                  const char* expr_utf8,
                                                  GridLockTypeInfo* out_info);
  GridLockStatus (GRIDLOCK_CALL *resolve_contiguous_range)(void* host_ctx,
                                                           int32_t rank,
                                                           const char* expr_utf8,
                                                           GridLockContiguousRange* out_range);
  GridLockStatus (GRIDLOCK_CALL *register_variable_action)(void* host_ctx,
                                                           const char* action_id,
                                                           const char* menu_label,
                                                           const char* type_regex,
                                                           GridLockVariableActionCallback cb,
                                                           void* plugin_ctx);
} gridlock_dbg_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_DBG_API_H */
