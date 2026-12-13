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

// Forward declaration of the root host vtable passed into debugger callbacks.
struct gridlock_host_api_s;

// Signed 32-bit severity tag attached to per-rank Server Rack badges.
typedef int32_t GridLockBadgeSeverity;
// Semantic color levels for MPI rank status badges rendered in `ServerRackView`.
enum GridLockBadgeSeverityCode {
  // Neutral informational accent.
  GRIDLOCK_BADGE_INFO = 0,
  // Healthy or converged rank state.
  GRIDLOCK_BADGE_SUCCESS = 1,
  // Non-fatal skew, contention, or stalled warning.
  GRIDLOCK_BADGE_WARNING = 2,
  // Deadlock, divergence, or fatal error indicator.
  GRIDLOCK_BADGE_ERROR = 3
};

// Stop-event snapshot delivered to `GridLockRankStoppedCallback`.
// String pointers (`reason_utf8`, `file_utf8`, `function_utf8`) are borrowed
// for the duration of the callback; `line` is 1-based (`<= 0` when sourceless).
typedef struct GridLockStopInfo {
  // Byte size of `GridLockStopInfo` populated by the host.
  uint32_t struct_size;
  // Host ABI major version (`GRIDLOCK_PLUGIN_ABI_MAJOR`).
  uint32_t abi_major;
  // Host ABI minor version (`GRIDLOCK_PLUGIN_ABI_MINOR`).
  uint32_t abi_minor;
  // Reserved bitmask (0 in ABI v2.0).
  uint32_t reserved_flags;
  // 0-based MPI rank index that stopped.
  int32_t rank;
  // OS or debugger thread ID within `rank`.
  int32_t thread_id;
  // 1-based source line number, or `<= 0` for sourceless/stripped frames.
  int32_t line;
  // Active call stack frame depth (0 = innermost frame).
  int32_t frame_level;
  // Program counter virtual address (`$rip` / `$pc`), or 0 if unavailable.
  uint64_t pc_address;
  // Stop reason string such as `"breakpoint-hit"` or `"end-stepping-range"`.
  const char* reason_utf8;
  // Remapped source file path (UTF-8, may be NULL or empty if sourceless).
  const char* file_utf8;
  // Active function symbol name (UTF-8, may be NULL).
  const char* function_utf8;
} GridLockStopInfo;

// Selected variable metadata passed to `GridLockVariableActionCallback`.
typedef struct GridLockVariableContext {
  // Byte size of `GridLockVariableContext` populated by the host.
  uint32_t struct_size;
  // Host ABI major version.
  uint32_t abi_major;
  // Host ABI minor version.
  uint32_t abi_minor;
  // Reserved bitmask (0 in ABI v2.0).
  uint32_t reserved_flags;
  // 0-based MPI rank currently focused in the Variables dock.
  int32_t rank;
  // Active stack frame index.
  int32_t frame_level;
  // Resolved virtual base address of the variable or pointer target (0 if scalar).
  uint64_t address;
  // Known object or allocation byte size (0 if unknown).
  size_t byte_size;
  // Registered action ID invoked from the context menu.
  const char* action_id_utf8;
  // Display name of the selected variable node.
  const char* name_utf8;
  // Evaluable debugger expression path (e.g., `"mesh.coords"` or `"*(uint64_t*)0x..."`).
  const char* expression_utf8;
  // Debugger-reported static type string.
  const char* type_utf8;
  // Formatted current value string displayed in the Variables tree.
  const char* value_utf8;
} GridLockVariableContext;

// Static type inspection result filled by `gridlock_dbg_api_t::query_type_info`.
typedef struct GridLockTypeInfo {
  // Caller-filled `sizeof(GridLockTypeInfo)`.
  uint32_t struct_size;
  // Host ABI major version populated on output.
  uint32_t abi_major;
  // Host ABI minor version populated on output.
  uint32_t abi_minor;
  // Reserved bitmask (0 in ABI v2.0).
  uint32_t reserved_flags;
  // `sizeof(type)` in bytes reported by the debugger backend.
  uint64_t byte_size;
  // Non-zero when the evaluated expression has pointer type.
  int32_t is_pointer;
  // Non-zero when the type is a recognized contiguous container (`std::vector`, `std::span`, etc.).
  int32_t is_contiguous_container;
  // NUL-terminated canonical type name (UTF-8).
  char type_name_utf8[256];
} GridLockTypeInfo;

// Resolved contiguous memory span filled by `resolve_contiguous_range`.
// Enables zero-copy bulk reads (`read_memory`) of C++/Fortran arrays and vectors.
typedef struct GridLockContiguousRange {
  // Caller-filled `sizeof(GridLockContiguousRange)`.
  uint32_t struct_size;
  // Host ABI major version populated on output.
  uint32_t abi_major;
  // Host ABI minor version populated on output.
  uint32_t abi_minor;
  // Reserved bitmask (0 in ABI v2.0).
  uint32_t reserved_flags;
  // Target virtual address of element 0.
  uint64_t data_address;
  // Number of valid contiguous elements.
  uint64_t element_count;
  // Byte stride/size of each element.
  uint64_t element_size;
  // NUL-terminated element type name (e.g., `"double"`).
  char element_type_utf8[128];
  // NUL-terminated owning container type name (e.g., `"std::vector<double>"`).
  char container_type_utf8[256];
} GridLockContiguousRange;

// Callback invoked on the GUI thread when a user selects a registered variable action.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockVariableActionCallback)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const GridLockVariableContext* var_ctx);

// Completion callback for asynchronous GDB/MI commands issued via `send_mi_async`.
// Invoked on the GUI thread; receives `GRIDLOCK_ERR_CANCELLED` if aborted on teardown.
typedef void (GRIDLOCK_CALL *gridlock_mi_reply_fn_t)(
    void* user_data,
    int32_t rank,
    GridLockStatus status,
    const char* mi_payload_utf8);

// Read-only variable descriptor passed to a custom type visualizer callback.
typedef struct gridlock_visualizer_input_s {
  // Byte size of `gridlock_visualizer_input_t` populated by the host.
  uint32_t struct_size;
  // 0-based MPI rank being inspected.
  int32_t rank;
  // Local variable or field name.
  const char* name_utf8;
  // Full debugger expression path for nested evaluation or memory reads.
  const char* expression_utf8;
  // Static type signature that matched `type_regex_utf8`.
  const char* type_utf8;
  // Raw backend-formatted value prior to custom visualization.
  const char* raw_value_utf8;
  // Resolved target virtual address (0 if unavailable).
  uint64_t address;
} gridlock_visualizer_input_t;

// Writer function appending one synthetic child row inside a type visualizer callback.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_visualizer_emit_child_fn_t)(
    void* writer_ctx,
    const char* name_utf8,
    const char* value_utf8,
    const char* type_utf8);

// Output sink passed to `gridlock_type_visualizer_fn_t` for summary and child rows.
// `writer_ctx` is owned by the host and valid only during `format_fn`.
typedef struct gridlock_visualizer_output_s {
  // Byte size of `gridlock_visualizer_output_t` populated by the host.
  uint32_t struct_size;
  // Opaque host writer handle passed to `set_summary` and `add_child`.
  void* writer_ctx;
  // Overrides the parent row's display value string in the Variables tree.
  GridLockStatus (GRIDLOCK_CALL *set_summary)(void* writer_ctx, const char* summary_utf8);
  // Appends a synthetic child `(name, value, type)` row beneath the variable.
  gridlock_visualizer_emit_child_fn_t add_child;
} gridlock_visualizer_output_t;

// Custom pretty-printer callback transforming matching variable rows in `VariableTreeModel`.
// Returning `GRIDLOCK_OK` applies the emitted summary/children; any non-zero status
// falls back to the next lower-priority visualizer or raw backend display.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_type_visualizer_fn_t)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const gridlock_visualizer_input_t* input,
    gridlock_visualizer_output_t* output);

// Registration descriptor for a regex-matched variable type visualizer.
// Higher `priority` values take precedence when multiple visualizers match a type.
typedef struct gridlock_type_visualizer_desc_s {
  // Caller-filled `sizeof(gridlock_type_visualizer_desc_t)`.
  uint32_t struct_size;
  // Unique visualizer identifier for updates and unregistration.
  const char* visualizer_id_utf8;
  // ECMAScript/PCRE regular expression matched against variable type strings.
  const char* type_regex_utf8;
  // Precedence weight (higher wins on overlapping type matches).
  int32_t priority;
  // Non-NULL formatting callback invoked on matching variables.
  gridlock_type_visualizer_fn_t format_fn;
  // Opaque plugin context passed to `format_fn`.
  void* plugin_ctx;
} gridlock_type_visualizer_desc_t;

// Per-rank status pill descriptor rendered on `ServerRackView` cards.
typedef struct gridlock_rank_badge_desc_s {
  // Caller-filled `sizeof(gridlock_rank_badge_desc_t)`.
  uint32_t struct_size;
  // 0-based MPI rank index receiving the badge.
  int32_t rank;
  // Short pill text displayed on the rank card (UTF-8, required).
  const char* badge_text_utf8;
  // Optional detailed hover tooltip text (UTF-8).
  const char* tooltip_utf8;
  // Semantic color severity (`GridLockBadgeSeverityCode`).
  GridLockBadgeSeverity severity;
} gridlock_rank_badge_desc_t;

// Per-rank MPI collective alignment snapshot returned by `query_mpi_collectives`.
typedef struct gridlock_mpi_collective_info_s {
  // Caller-filled `sizeof(gridlock_mpi_collective_info_t)`.
  uint32_t struct_size;
  // 0-based MPI rank index.
  int32_t rank;
  // Non-zero when `rank` is currently blocked inside an MPI collective or wait.
  int32_t in_mpi_wait;
  // 1-based user source line invoking the collective (0 if unknown).
  int32_t caller_line;
  // Non-zero when `rank` is participating in a mismatched collective callsite.
  int32_t mismatch;
  // MPI collective primitive name (e.g., `"MPI_Allreduce"`).
  char collective_utf8[64];
  // User source file path of the collective callsite.
  char caller_file_utf8[256];
  // Enclosing user function name calling the collective.
  char caller_func_utf8[128];
} gridlock_mpi_collective_info_t;

// Classification of records returned by `gridlock_dbg_api_t::query_mpi_queues`.
typedef enum GridLockMpiQueueKind {
  // Posted non-blocking or blocking receive awaiting a matching send.
  GRIDLOCK_MPI_QUEUE_POSTED_RECV = 0,
  // Arrived message with no matching posted receive yet.
  GRIDLOCK_MPI_QUEUE_UNEXPECTED  = 1,
  // In-flight send operation awaiting remote completion.
  GRIDLOCK_MPI_QUEUE_ACTIVE_SEND = 2,
  // Tracked `MPI_Request` handle not yet freed or waited on.
  GRIDLOCK_MPI_QUEUE_OPEN_REQ    = 3,
  // Synthesized queue anomaly diagnostic (tag mismatch, overwrite, orphan).
  GRIDLOCK_MPI_QUEUE_DIAGNOSTIC  = 4
} GridLockMpiQueueKind;

// Snapshot of a single MPI message-queue entry or diagnostic returned by `query_mpi_queues`.
typedef struct gridlock_mpi_queue_record_s {
  // Caller-filled `sizeof(gridlock_mpi_queue_record_t)`.
  uint32_t struct_size;
  // Record category (`GridLockMpiQueueKind`).
  int32_t kind;          /* GridLockMpiQueueKind */
  // 0-based owning MPI rank.
  int32_t rank;
  // Peer MPI rank (`-1` / `MPI_ANY_SOURCE` if wildcard).
  int32_t peer;
  // Message tag (`-1` / `MPI_ANY_TAG` if wildcard).
  int32_t tag;
  // Expected tag when a tag mismatch diagnostic is detected (`-1` otherwise).
  int32_t expected_tag;
  // 1-based source line of the originating MPI callsite (0 if unknown).
  int32_t callsite_line;
  // Non-zero when this entry has an associated queue health issue.
  uint8_t has_issue;
  // Non-zero when an `MPI_Request` handle was overwritten before completion.
  uint8_t overwritten;
  // Non-zero when an operation lacks a matching peer operation.
  uint8_t orphaned;
  // Reserved alignment padding byte (0).
  uint8_t reserved0;
  // Payload size in bytes.
  uint64_t bytes;
  // Target virtual address of the `MPI_Request` object (0 if unavailable).
  uint64_t request_ptr;
  // Virtual instruction address of the callsite (0 if unavailable).
  uint64_t callsite_pc;
  // Operation direction tag (`"send"`, `"recv"`, or `"req"`).
  char direction_utf8[16];
  // MPI primitive name (`"MPI_Isend"`, `"MPI_Irecv"`, etc.).
  char primitive_utf8[32];
  // Communicator label (e.g., `"MPI_COMM_WORLD"`).
  char comm_utf8[48];
  // Human-readable operation state string.
  char status_utf8[64];
  // Resolved source file path of the callsite.
  char callsite_file_utf8[256];
  // Concise human-readable description or diagnostic summary.
  char summary_utf8[256];
} gridlock_mpi_queue_record_t;

// Read-only snapshot of an EventPoint returned by `query_event_points`.
typedef struct gridlock_event_point_record_s {
  // Caller-filled `sizeof(gridlock_event_point_record_t)`.
  uint32_t struct_size;
  // Unique monotonic EventPoint ID.
  uint64_t id;
  // Internal `EventPointType` enumerator integer.
  int32_t type;
  // Non-zero when the EventPoint is currently armed.
  int32_t enabled;
  // Cumulative trigger count recorded across all scoped ranks.
  uint64_t hit_count;
  // 1-based source line number for line/timepoint EventPoints (0 otherwise).
  int32_t line;
  // Short display code such as `"BP-001"` or `"TP-002"`.
  char display_code_utf8[32];
  // Human-readable EventPoint category string.
  char type_utf8[32];
  // Formatted target location, symbol, or watch expression.
  char target_utf8[256];
  // Formatted MPI rank trigger scope (`"All Ranks"`, `"Rank 0"`, etc.).
  char scope_utf8[64];
  // Optional boolean condition expression (empty if unconditional).
  char condition_utf8[256];
} gridlock_event_point_record_t;

// Creation descriptor passed to `gridlock_dbg_api_t::add_event_point`.
typedef struct gridlock_event_point_create_desc_s {
  // Caller-filled `sizeof(gridlock_event_point_create_desc_t)`.
  uint32_t struct_size;
  // EventPoint type string (`"line"`, `"symbol"`, `"watchpoint"`, `"tracepoint"`, `"timepoint"`).
  const char* type_utf8;
  // Target specification (`"file.cpp:42"`, symbol name, or watch expression).
  const char* target_utf8;
  // Optional guard condition evaluated before firing (NULL for unconditional).
  const char* condition_utf8;
  // Optional MPI rank scope string (`"all"`, `"0"`, `"0-3"`, `"0,2"`; NULL = all).
  const char* scope_utf8;
  // Optional logpoint format template string (NULL to disable logging).
  const char* log_template_utf8;
  // Non-zero to suspend scoped ranks when the EventPoint triggers.
  int32_t suspend;
  // Non-zero to capture a CoW checkpoint automatically on hit.
  int32_t create_checkpoint;
  // Non-zero to record a stack trace snapshot on hit.
  int32_t capture_stack;
} gridlock_event_point_create_desc_t;

// Per-rank latency statistics embedded inside `gridlock_timepoint_record_t`.
typedef struct gridlock_timepoint_rank_stat_t {
  // 0-based MPI rank index.
  int32_t rank;
  // Number of completed start->end timing samples on `rank`.
  uint64_t sample_count;
  // Most recent interval duration in milliseconds.
  double last_ms;
  // Minimum observed interval duration in milliseconds.
  double min_ms;
  // Arithmetic mean interval duration in milliseconds.
  double avg_ms;
  // Maximum observed interval duration in milliseconds.
  double max_ms;
} gridlock_timepoint_rank_stat_t;

// Maximum number of per-rank timing rows stored inline in `gridlock_timepoint_record_t`.
#define GRIDLOCK_MAX_TIMEPOINT_RANK_STATS 64

// Aggregated cross-rank latency report returned by `query_timepoints`.
typedef struct gridlock_timepoint_record_t {
  // Caller-filled `sizeof(gridlock_timepoint_record_t)`.
  uint32_t struct_size;
  // Owning EventPoint ID.
  uint64_t id;
  // Display code such as `"TP-001"`.
  char display_code_utf8[32];
  // Start anchor file:line or symbol specification.
  char start_target_utf8[192];
  // End anchor file:line or symbol specification.
  char end_target_utf8[192];
  // Total completed timing samples across all ranks.
  uint64_t total_samples;
  // Global minimum duration across ranks in milliseconds.
  double min_ms;
  // Global average duration across ranks in milliseconds.
  double avg_ms;
  // Global maximum duration across ranks in milliseconds.
  double max_ms;
  // Cross-rank straggler skew percentage `((max - min) / avg) * 100`.
  double skew_pct;
  // Number of valid entries populated in `per_rank` (`<= GRIDLOCK_MAX_TIMEPOINT_RANK_STATS`).
  uint32_t rank_stat_count;
  // Per-rank timing breakdowns.
  gridlock_timepoint_rank_stat_t per_rank[GRIDLOCK_MAX_TIMEPOINT_RANK_STATS];
} gridlock_timepoint_record_t;

// Host vtable for debugger state queries, memory I/O, MPI telemetry, and visualizers.
// Memory reads/writes and expression evaluation require the target `rank` to be
// stopped (`GRIDLOCK_ERR_NOT_STOPPED` otherwise). Array-query functions accept
// `out_entries == NULL` or `max_entries == 0` to report total count in `out_count`.
typedef struct gridlock_dbg_api_s {
  // Byte size of `gridlock_dbg_api_t` populated by the host.
  uint32_t struct_size;
  // Writes the currently focused 0-based MPI rank into `out_rank`.
  GridLockStatus (GRIDLOCK_CALL *active_rank)(void* host_ctx, int32_t* out_rank);
  // Writes the active session's MPI rank count (0 when idle) into `out_ranks`.
  GridLockStatus (GRIDLOCK_CALL *rank_count)(void* host_ctx, int32_t* out_ranks);
  // Copies the execution state string (`"Stopped"`, `"Running"`, `"Exited"`, etc.) for `rank`.
  GridLockStatus (GRIDLOCK_CALL *rank_state)(void* host_ctx,
                                             int32_t rank,
                                             char* out_state_utf8,
                                             size_t cap,
                                             size_t* out_len);
  // Dispatches a raw GDB/MI command asynchronously to `rank` and invokes `reply_cb`.
  GridLockStatus (GRIDLOCK_CALL *send_mi_async)(void* host_ctx,
                                                int32_t rank,
                                                const char* mi_command_utf8,
                                                gridlock_mi_reply_fn_t reply_cb,
                                                void* user_data);
  // Registers a custom variable type visualizer described by `desc`.
  GridLockStatus (GRIDLOCK_CALL *register_type_visualizer)(void* host_ctx,
                                                           const gridlock_type_visualizer_desc_t* desc);
  // Removes a previously registered type visualizer by `visualizer_id_utf8`.
  GridLockStatus (GRIDLOCK_CALL *unregister_type_visualizer)(void* host_ctx,
                                                             const char* visualizer_id_utf8);
  // Displays or updates a custom status badge on `desc->rank` in `ServerRackView`.
  GridLockStatus (GRIDLOCK_CALL *set_rank_badge)(void* host_ctx,
                                                 const gridlock_rank_badge_desc_t* desc);
  // Removes all plugin badges attached to `rank` by the calling plugin.
  GridLockStatus (GRIDLOCK_CALL *clear_rank_badge)(void* host_ctx, int32_t rank);
  // Evaluates debugger expression `expr_utf8` on stopped `rank` into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *eval_expr)(void* host_ctx,
                                            int32_t rank,
                                            const char* expr_utf8,
                                            char* out_utf8,
                                            size_t cap,
                                            size_t* out_len);
  // Reads up to `num_bytes` from virtual `address` in stopped `rank` into `out_bytes`.
  GridLockStatus (GRIDLOCK_CALL *read_memory)(void* host_ctx,
                                              int32_t rank,
                                              uint64_t address,
                                              void* out_bytes,
                                              size_t num_bytes,
                                              size_t* out_read);
  // Writes `num_bytes` from `in_bytes` to virtual `address` in stopped `rank`.
  GridLockStatus (GRIDLOCK_CALL *write_memory)(void* host_ctx,
                                               int32_t rank,
                                               uint64_t address,
                                               const void* in_bytes,
                                               size_t num_bytes,
                                               size_t* out_written);
  // Installs a line breakpoint at `file_utf8:line` (1-based) with optional `condition_utf8`.
  GridLockStatus (GRIDLOCK_CALL *set_breakpoint)(void* host_ctx,
                                                 const char* file_utf8,
                                                 int32_t line,
                                                 const char* condition_utf8,
                                                 int32_t* out_bp_id);
  // Removes a breakpoint previously created with `set_breakpoint`.
  GridLockStatus (GRIDLOCK_CALL *remove_breakpoint)(void* host_ctx, int32_t bp_id);
  // Queries static type metadata for `expr_utf8` on stopped `rank`.
  GridLockStatus (GRIDLOCK_CALL *query_type_info)(void* host_ctx,
                                                  int32_t rank,
                                                  const char* expr_utf8,
                                                  GridLockTypeInfo* out_info);
  // Resolves base pointer, count, and element size for a contiguous container `expr_utf8`.
  GridLockStatus (GRIDLOCK_CALL *resolve_contiguous_range)(void* host_ctx,
                                                           int32_t rank,
                                                           const char* expr_utf8,
                                                           GridLockContiguousRange* out_range);
  // Registers a Variables context-menu action shown for types matching `type_regex`.
  GridLockStatus (GRIDLOCK_CALL *register_variable_action)(void* host_ctx,
                                                           const char* action_id,
                                                           const char* menu_label,
                                                           const char* type_regex,
                                                           GridLockVariableActionCallback cb,
                                                           void* plugin_ctx);
  // Copies current per-rank MPI collective alignment entries into `out_entries`.
  GridLockStatus (GRIDLOCK_CALL *query_mpi_collectives)(void* host_ctx,
                                                        gridlock_mpi_collective_info_t* out_entries,
                                                        size_t max_entries,
                                                        size_t* out_count);
  // Copies MPI message-queue records filtered by `rank_filter` (`-1` = all ranks).
  GridLockStatus (GRIDLOCK_CALL *query_mpi_queues)(void* host_ctx,
                                                   int32_t rank_filter,
                                                   gridlock_mpi_queue_record_t* out_records,
                                                   size_t max_records,
                                                   size_t* out_count);
  // Copies active EventPoint snapshots into `out_records`.
  GridLockStatus (GRIDLOCK_CALL *query_event_points)(void* host_ctx,
                                                     gridlock_event_point_record_t* out_records,
                                                     size_t max_records,
                                                     size_t* out_count);
  // Registers a new EventPoint from `desc` and returns its ID in `out_id`.
  GridLockStatus (GRIDLOCK_CALL *add_event_point)(void* host_ctx,
                                                  const gridlock_event_point_create_desc_t* desc,
                                                  uint64_t* out_id);
  // Copies cross-rank Timepoint latency statistics into `out_records`.
  GridLockStatus (GRIDLOCK_CALL *query_timepoints)(void* host_ctx,
                                                   gridlock_timepoint_record_t* out_records,
                                                   size_t max_records,
                                                   size_t* out_count);
} gridlock_dbg_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_DBG_API_H */
