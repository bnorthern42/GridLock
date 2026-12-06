/*
 * plugin_dbg_api.h - GridLock Plugin ABI v2.0 Debugger & MPI Sub-Table (Milestone 2A)
 *
 * Pure C99 ABI header: zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_DBG_API_H
#define GRIDLOCK_PLUGIN_DBG_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

struct gridlock_host_api_s;

typedef int32_t GridLockBadgeSeverity;
enum GridLockBadgeSeverityCode {
  GRIDLOCK_BADGE_INFO = 0,
  GRIDLOCK_BADGE_SUCCESS = 1,
  GRIDLOCK_BADGE_WARNING = 2,
  GRIDLOCK_BADGE_ERROR = 3
};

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

typedef void (GRIDLOCK_CALL *gridlock_mi_reply_fn_t)(
    void* user_data,
    int32_t rank,
    GridLockStatus status,
    const char* mi_payload_utf8);

typedef struct gridlock_visualizer_input_s {
  uint32_t struct_size;
  int32_t rank;
  const char* name_utf8;
  const char* expression_utf8;
  const char* type_utf8;
  const char* raw_value_utf8;
  uint64_t address;
} gridlock_visualizer_input_t;

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_visualizer_emit_child_fn_t)(
    void* writer_ctx,
    const char* name_utf8,
    const char* value_utf8,
    const char* type_utf8);

typedef struct gridlock_visualizer_output_s {
  uint32_t struct_size;
  void* writer_ctx;
  GridLockStatus (GRIDLOCK_CALL *set_summary)(void* writer_ctx, const char* summary_utf8);
  gridlock_visualizer_emit_child_fn_t add_child;
} gridlock_visualizer_output_t;

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_type_visualizer_fn_t)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const gridlock_visualizer_input_t* input,
    gridlock_visualizer_output_t* output);

typedef struct gridlock_type_visualizer_desc_s {
  uint32_t struct_size;
  const char* visualizer_id_utf8;
  const char* type_regex_utf8;
  int32_t priority;
  gridlock_type_visualizer_fn_t format_fn;
  void* plugin_ctx;
} gridlock_type_visualizer_desc_t;

typedef struct gridlock_rank_badge_desc_s {
  uint32_t struct_size;
  int32_t rank;
  const char* badge_text_utf8;
  const char* tooltip_utf8;
  GridLockBadgeSeverity severity;
} gridlock_rank_badge_desc_t;

typedef struct gridlock_mpi_collective_info_s {
  uint32_t struct_size;
  int32_t rank;
  int32_t in_mpi_wait;
  int32_t caller_line;
  int32_t mismatch;
  char collective_utf8[64];
  char caller_file_utf8[256];
  char caller_func_utf8[128];
} gridlock_mpi_collective_info_t;

typedef enum GridLockMpiQueueKind {
  GRIDLOCK_MPI_QUEUE_POSTED_RECV = 0,
  GRIDLOCK_MPI_QUEUE_UNEXPECTED  = 1,
  GRIDLOCK_MPI_QUEUE_ACTIVE_SEND = 2,
  GRIDLOCK_MPI_QUEUE_OPEN_REQ    = 3,
  GRIDLOCK_MPI_QUEUE_DIAGNOSTIC  = 4
} GridLockMpiQueueKind;

typedef struct gridlock_mpi_queue_record_s {
  uint32_t struct_size;
  int32_t kind;          /* GridLockMpiQueueKind */
  int32_t rank;
  int32_t peer;
  int32_t tag;
  int32_t expected_tag;
  int32_t callsite_line;
  uint8_t has_issue;
  uint8_t overwritten;
  uint8_t orphaned;
  uint8_t reserved0;
  uint64_t bytes;
  uint64_t request_ptr;
  uint64_t callsite_pc;
  char direction_utf8[16];
  char primitive_utf8[32];
  char comm_utf8[48];
  char status_utf8[64];
  char callsite_file_utf8[256];
  char summary_utf8[256];
} gridlock_mpi_queue_record_t;

typedef struct gridlock_event_point_record_s {
  uint32_t struct_size;
  uint64_t id;
  int32_t type;
  int32_t enabled;
  uint64_t hit_count;
  int32_t line;
  char display_code_utf8[32];
  char type_utf8[32];
  char target_utf8[256];
  char scope_utf8[64];
  char condition_utf8[256];
} gridlock_event_point_record_t;

typedef struct gridlock_event_point_create_desc_s {
  uint32_t struct_size;
  const char* type_utf8;
  const char* target_utf8;
  const char* condition_utf8;
  const char* scope_utf8;
  const char* log_template_utf8;
  int32_t suspend;
  int32_t create_checkpoint;
  int32_t capture_stack;
} gridlock_event_point_create_desc_t;

typedef struct gridlock_timepoint_rank_stat_t {
  int32_t rank;
  uint64_t sample_count;
  double last_ms;
  double min_ms;
  double avg_ms;
  double max_ms;
} gridlock_timepoint_rank_stat_t;

#define GRIDLOCK_MAX_TIMEPOINT_RANK_STATS 64

typedef struct gridlock_timepoint_record_t {
  uint32_t struct_size;
  uint64_t id;
  char display_code_utf8[32];
  char start_target_utf8[192];
  char end_target_utf8[192];
  uint64_t total_samples;
  double min_ms;
  double avg_ms;
  double max_ms;
  double skew_pct;
  uint32_t rank_stat_count;
  gridlock_timepoint_rank_stat_t per_rank[GRIDLOCK_MAX_TIMEPOINT_RANK_STATS];
} gridlock_timepoint_record_t;

typedef struct gridlock_dbg_api_s {
  uint32_t struct_size;
  GridLockStatus (GRIDLOCK_CALL *active_rank)(void* host_ctx, int32_t* out_rank);
  GridLockStatus (GRIDLOCK_CALL *rank_count)(void* host_ctx, int32_t* out_ranks);
  GridLockStatus (GRIDLOCK_CALL *rank_state)(void* host_ctx,
                                             int32_t rank,
                                             char* out_state_utf8,
                                             size_t cap,
                                             size_t* out_len);
  GridLockStatus (GRIDLOCK_CALL *send_mi_async)(void* host_ctx,
                                                int32_t rank,
                                                const char* mi_command_utf8,
                                                gridlock_mi_reply_fn_t reply_cb,
                                                void* user_data);
  GridLockStatus (GRIDLOCK_CALL *register_type_visualizer)(void* host_ctx,
                                                           const gridlock_type_visualizer_desc_t* desc);
  GridLockStatus (GRIDLOCK_CALL *unregister_type_visualizer)(void* host_ctx,
                                                             const char* visualizer_id_utf8);
  GridLockStatus (GRIDLOCK_CALL *set_rank_badge)(void* host_ctx,
                                                 const gridlock_rank_badge_desc_t* desc);
  GridLockStatus (GRIDLOCK_CALL *clear_rank_badge)(void* host_ctx, int32_t rank);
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
  GridLockStatus (GRIDLOCK_CALL *query_mpi_collectives)(void* host_ctx,
                                                        gridlock_mpi_collective_info_t* out_entries,
                                                        size_t max_entries,
                                                        size_t* out_count);
  GridLockStatus (GRIDLOCK_CALL *query_mpi_queues)(void* host_ctx,
                                                   int32_t rank_filter,
                                                   gridlock_mpi_queue_record_t* out_records,
                                                   size_t max_records,
                                                   size_t* out_count);
  GridLockStatus (GRIDLOCK_CALL *query_event_points)(void* host_ctx,
                                                     gridlock_event_point_record_t* out_records,
                                                     size_t max_records,
                                                     size_t* out_count);
  GridLockStatus (GRIDLOCK_CALL *add_event_point)(void* host_ctx,
                                                  const gridlock_event_point_create_desc_t* desc,
                                                  uint64_t* out_id);
  GridLockStatus (GRIDLOCK_CALL *query_timepoints)(void* host_ctx,
                                                   gridlock_timepoint_record_t* out_records,
                                                   size_t max_records,
                                                   size_t* out_count);
} gridlock_dbg_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_DBG_API_H */
