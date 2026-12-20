/**
 * @file plugin_dbg_api.h
 * @brief GridLock Plugin ABI v2.0 debugger, memory I/O, EventPoint, and MPI sub-table.
 *
 * Pure C99 ABI header with zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_DBG_API_H
#define GRIDLOCK_PLUGIN_DBG_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Forward declaration of the root host vtable passed into debugger callbacks.
struct gridlock_host_api_s;

/// @brief Signed 32-bit severity tag attached to per-rank Server Rack badges.
typedef int32_t GridLockBadgeSeverity;
/// @brief Semantic color levels for MPI rank status badges rendered in `ServerRackView`.
enum GridLockBadgeSeverityCode {
  /// @brief Neutral informational accent.
  GRIDLOCK_BADGE_INFO = 0,
  /// @brief Healthy or converged rank state.
  GRIDLOCK_BADGE_SUCCESS = 1,
  /// @brief Non-fatal skew, contention, or stalled warning.
  GRIDLOCK_BADGE_WARNING = 2,
  /// @brief Deadlock, divergence, or fatal error indicator.
  GRIDLOCK_BADGE_ERROR = 3
};

/// @brief Stop-event snapshot delivered to @ref GridLockRankStoppedCallback.
///
/// String pointers (`reason_utf8`, `file_utf8`, `function_utf8`) are borrowed for the
/// duration of the callback; `line` is 1-based (`<= 0` when sourceless).
typedef struct GridLockStopInfo {
  /// @brief Byte size of @ref GridLockStopInfo populated by the host.
  uint32_t struct_size;
  /// @brief Host ABI major version (@ref GRIDLOCK_PLUGIN_ABI_MAJOR).
  uint32_t abi_major;
  /// @brief Host ABI minor version (@ref GRIDLOCK_PLUGIN_ABI_MINOR).
  uint32_t abi_minor;
  /// @brief Reserved bitmask (`0` in ABI v2.0).
  uint32_t reserved_flags;
  /// @brief 0-based MPI rank index that stopped.
  int32_t rank;
  /// @brief OS or debugger thread ID within `rank`.
  int32_t thread_id;
  /// @brief 1-based source line number, or `<= 0` for sourceless or stripped frames.
  int32_t line;
  /// @brief Active call stack frame depth (`0` = innermost frame).
  int32_t frame_level;
  /// @brief Program counter virtual address (`$rip` / `$pc`), or `0` if unavailable.
  uint64_t pc_address;
  /// @brief Stop reason string such as `"breakpoint-hit"` or `"end-stepping-range"`.
  const char* reason_utf8;
  /// @brief Remapped source file path (UTF-8, may be `NULL` or empty if sourceless).
  const char* file_utf8;
  /// @brief Active function symbol name (UTF-8, may be `NULL`).
  const char* function_utf8;
} GridLockStopInfo;

/// @brief Selected variable metadata passed to @ref GridLockVariableActionCallback.
typedef struct GridLockVariableContext {
  /// @brief Byte size of @ref GridLockVariableContext populated by the host.
  uint32_t struct_size;
  /// @brief Host ABI major version.
  uint32_t abi_major;
  /// @brief Host ABI minor version.
  uint32_t abi_minor;
  /// @brief Reserved bitmask (`0` in ABI v2.0).
  uint32_t reserved_flags;
  /// @brief 0-based MPI rank currently focused in the Variables dock.
  int32_t rank;
  /// @brief Active stack frame index.
  int32_t frame_level;
  /// @brief Resolved virtual base address of the variable or pointer target (`0` if scalar).
  uint64_t address;
  /// @brief Known object or allocation byte size (`0` if unknown).
  size_t byte_size;
  /// @brief Registered action ID invoked from the context menu.
  const char* action_id_utf8;
  /// @brief Display name of the selected variable node.
  const char* name_utf8;
  /// @brief Evaluable debugger expression path (for example, `"mesh.coords"`).
  const char* expression_utf8;
  /// @brief Debugger-reported static type string.
  const char* type_utf8;
  /// @brief Formatted current value string displayed in the Variables tree.
  const char* value_utf8;
} GridLockVariableContext;

/// @brief Static type inspection result filled by @ref gridlock_dbg_api_t::query_type_info.
typedef struct GridLockTypeInfo {
  /// @brief Caller-filled `sizeof(GridLockTypeInfo)`.
  uint32_t struct_size;
  /// @brief Host ABI major version populated on output.
  uint32_t abi_major;
  /// @brief Host ABI minor version populated on output.
  uint32_t abi_minor;
  /// @brief Reserved bitmask (`0` in ABI v2.0).
  uint32_t reserved_flags;
  /// @brief `sizeof(type)` in bytes reported by the debugger backend.
  uint64_t byte_size;
  /// @brief Non-zero when the evaluated expression has pointer type.
  int32_t is_pointer;
  /// @brief Non-zero when the type is a recognized contiguous container (`std::vector`, `std::span`).
  int32_t is_contiguous_container;
  /// @brief NUL-terminated canonical type name (UTF-8).
  char type_name_utf8[256];
} GridLockTypeInfo;

/// @brief Resolved contiguous memory span filled by @ref gridlock_dbg_api_t::resolve_contiguous_range.
///
/// Enables zero-copy bulk reads (`read_memory`) of C++ and Fortran arrays and vectors.
typedef struct GridLockContiguousRange {
  /// @brief Caller-filled `sizeof(GridLockContiguousRange)`.
  uint32_t struct_size;
  /// @brief Host ABI major version populated on output.
  uint32_t abi_major;
  /// @brief Host ABI minor version populated on output.
  uint32_t abi_minor;
  /// @brief Reserved bitmask (`0` in ABI v2.0).
  uint32_t reserved_flags;
  /// @brief Target virtual address of element `0`.
  uint64_t data_address;
  /// @brief Number of valid contiguous elements.
  uint64_t element_count;
  /// @brief Byte stride/size of each element.
  uint64_t element_size;
  /// @brief NUL-terminated element type name (for example, `"double"`).
  char element_type_utf8[128];
  /// @brief NUL-terminated owning container type name (for example, `"std::vector<double>"`).
  char container_type_utf8[256];
} GridLockContiguousRange;

/// @brief Callback invoked on the GUI thread when a user selects a registered variable action.
typedef GridLockStatus (GRIDLOCK_CALL *GridLockVariableActionCallback)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const GridLockVariableContext* var_ctx);

/// @brief Completion callback for asynchronous GDB/MI commands issued via `send_mi_async`.
///
/// Invoked on the GUI thread; receives @ref GRIDLOCK_ERR_CANCELLED if aborted on teardown.
typedef void (GRIDLOCK_CALL *gridlock_mi_reply_fn_t)(
    void* user_data,
    int32_t rank,
    GridLockStatus status,
    const char* mi_payload_utf8);

/// @brief Read-only variable descriptor passed to a custom type visualizer callback.
typedef struct gridlock_visualizer_input_s {
  /// @brief Byte size of @ref gridlock_visualizer_input_t populated by the host.
  uint32_t struct_size;
  /// @brief 0-based MPI rank being inspected.
  int32_t rank;
  /// @brief Local variable or field name.
  const char* name_utf8;
  /// @brief Full debugger expression path for nested evaluation or memory reads.
  const char* expression_utf8;
  /// @brief Static type signature that matched `type_regex_utf8`.
  const char* type_utf8;
  /// @brief Raw backend-formatted value prior to custom visualization.
  const char* raw_value_utf8;
  /// @brief Resolved target virtual address (`0` if unavailable).
  uint64_t address;
} gridlock_visualizer_input_t;

/// @brief Writer function appending one synthetic child row inside a type visualizer callback.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_visualizer_emit_child_fn_t)(
    void* writer_ctx,
    const char* name_utf8,
    const char* value_utf8,
    const char* type_utf8);

/// @brief Output sink passed to @ref gridlock_type_visualizer_fn_t for summary and child rows.
///
/// `writer_ctx` is owned by the host and valid only during `format_fn`.
typedef struct gridlock_visualizer_output_s {
  /// @brief Byte size of @ref gridlock_visualizer_output_t populated by the host.
  uint32_t struct_size;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Opaque host writer handle passed to `set_summary` and `add_child`.
  void* writer_ctx;
  /// @brief Overrides the parent row's display value string in the Variables tree.
  GridLockStatus (GRIDLOCK_CALL *set_summary)(void* writer_ctx, const char* summary_utf8);
  /// @brief Appends a synthetic child `(name, value, type)` row beneath the variable.
  gridlock_visualizer_emit_child_fn_t add_child;
} gridlock_visualizer_output_t;

/// @brief Custom pretty-printer callback transforming matching variable rows in `VariableTreeModel`.
///
/// Returning @ref GRIDLOCK_OK applies the emitted summary/children; any non-zero status
/// falls back to the next lower-priority visualizer or raw backend display.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_type_visualizer_fn_t)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    const gridlock_visualizer_input_t* input,
    gridlock_visualizer_output_t* output);

/// @brief Registration descriptor for a regex-matched variable type visualizer.
///
/// Higher `priority` values take precedence when multiple visualizers match a type.
typedef struct gridlock_type_visualizer_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_type_visualizer_desc_t)`.
  uint32_t struct_size;
  /// @brief Precedence weight (higher wins on overlapping type matches).
  int32_t priority;
  /// @brief Unique visualizer identifier for updates and unregistration.
  const char* visualizer_id_utf8;
  /// @brief ECMAScript/PCRE regular expression matched against variable type strings.
  const char* type_regex_utf8;
  /// @brief Non-NULL formatting callback invoked on matching variables.
  gridlock_type_visualizer_fn_t format_fn;
  /// @brief Opaque plugin context passed to `format_fn`.
  void* plugin_ctx;
} gridlock_type_visualizer_desc_t;

/// @brief Per-rank status pill descriptor rendered on `ServerRackView` cards.
typedef struct gridlock_rank_badge_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_rank_badge_desc_t)`.
  uint32_t struct_size;
  /// @brief 0-based MPI rank index receiving the badge.
  int32_t rank;
  /// @brief Short pill text displayed on the rank card (UTF-8, required).
  const char* badge_text_utf8;
  /// @brief Optional detailed hover tooltip text (UTF-8).
  const char* tooltip_utf8;
  /// @brief Semantic color severity (@ref GridLockBadgeSeverityCode).
  GridLockBadgeSeverity severity;
  /// @brief Explicit tail alignment padding (`0`).
  uint32_t _pad0;
} gridlock_rank_badge_desc_t;

/// @brief Per-rank MPI collective alignment snapshot returned by `query_mpi_collectives`.
typedef struct gridlock_mpi_collective_info_s {
  /// @brief Caller-filled `sizeof(gridlock_mpi_collective_info_t)`.
  uint32_t struct_size;
  /// @brief 0-based MPI rank index.
  int32_t rank;
  /// @brief Non-zero when `rank` is currently blocked inside an MPI collective or wait.
  int32_t in_mpi_wait;
  /// @brief 1-based user source line invoking the collective (`0` if unknown).
  int32_t caller_line;
  /// @brief Non-zero when `rank` is participating in a mismatched collective callsite.
  int32_t mismatch;
  /// @brief MPI collective primitive name (for example, `"MPI_Allreduce"`).
  char collective_utf8[64];
  /// @brief User source file path of the collective callsite.
  char caller_file_utf8[256];
  /// @brief Enclosing user function name calling the collective.
  char caller_func_utf8[128];
} gridlock_mpi_collective_info_t;

/// @brief Classification of records returned by @ref gridlock_dbg_api_t::query_mpi_queues.
typedef enum GridLockMpiQueueKind {
  /// @brief Posted non-blocking or blocking receive awaiting a matching send.
  GRIDLOCK_MPI_QUEUE_POSTED_RECV = 0,
  /// @brief Arrived message with no matching posted receive yet.
  GRIDLOCK_MPI_QUEUE_UNEXPECTED  = 1,
  /// @brief In-flight send operation awaiting remote completion.
  GRIDLOCK_MPI_QUEUE_ACTIVE_SEND = 2,
  /// @brief Tracked `MPI_Request` handle not yet freed or waited on.
  GRIDLOCK_MPI_QUEUE_OPEN_REQ    = 3,
  /// @brief Synthesized queue anomaly diagnostic (tag mismatch, overwrite, orphan).
  GRIDLOCK_MPI_QUEUE_DIAGNOSTIC  = 4
} GridLockMpiQueueKind;

/// @brief Snapshot of a single MPI message-queue entry or diagnostic returned by `query_mpi_queues`.
typedef struct gridlock_mpi_queue_record_s {
  /// @brief Caller-filled `sizeof(gridlock_mpi_queue_record_t)`.
  uint32_t struct_size;
  /// @brief Record category (@ref GridLockMpiQueueKind).
  int32_t kind;          /* GridLockMpiQueueKind */
  /// @brief 0-based owning MPI rank.
  int32_t rank;
  /// @brief Peer MPI rank (`-1` / `MPI_ANY_SOURCE` if wildcard).
  int32_t peer;
  /// @brief Message tag (`-1` / `MPI_ANY_TAG` if wildcard).
  int32_t tag;
  /// @brief Expected tag when a tag mismatch diagnostic is detected (`-1` otherwise).
  int32_t expected_tag;
  /// @brief 1-based source line of the originating MPI callsite (`0` if unknown).
  int32_t callsite_line;
  /// @brief Non-zero when this entry has an associated queue health issue.
  uint8_t has_issue;
  /// @brief Non-zero when an `MPI_Request` handle was overwritten before completion.
  uint8_t overwritten;
  /// @brief Non-zero when an operation lacks a matching peer operation.
  uint8_t orphaned;
  /// @brief Reserved alignment padding byte (`0`).
  uint8_t reserved0;
  /// @brief Payload size in bytes.
  uint64_t bytes;
  /// @brief Target virtual address of the `MPI_Request` object (`0` if unavailable).
  uint64_t request_ptr;
  /// @brief Virtual instruction address of the callsite (`0` if unavailable).
  uint64_t callsite_pc;
  /// @brief Operation direction tag (`"send"`, `"recv"`, or `"req"`).
  char direction_utf8[16];
  /// @brief MPI primitive name (`"MPI_Isend"`, `"MPI_Irecv"`, etc.).
  char primitive_utf8[32];
  /// @brief Communicator label (for example, `"MPI_COMM_WORLD"`).
  char comm_utf8[48];
  /// @brief Human-readable operation state string.
  char status_utf8[64];
  /// @brief Resolved source file path of the callsite.
  char callsite_file_utf8[256];
  /// @brief Concise human-readable description or diagnostic summary.
  char summary_utf8[256];
} gridlock_mpi_queue_record_t;

/// @brief Read-only snapshot of an EventPoint returned by `query_event_points`.
typedef struct gridlock_event_point_record_s {
  /// @brief Caller-filled `sizeof(gridlock_event_point_record_t)`.
  uint32_t struct_size;
  /// @brief Internal `EventPointType` enumerator integer.
  int32_t type;
  /// @brief Unique monotonic EventPoint ID.
  uint64_t id;
  /// @brief Cumulative trigger count recorded across all scoped ranks.
  uint64_t hit_count;
  /// @brief Non-zero when the EventPoint is currently armed.
  int32_t enabled;
  /// @brief 1-based source line number for line/timepoint EventPoints (`0` otherwise).
  int32_t line;
  /// @brief Short display code such as `"BP-001"` or `"TP-002"`.
  char display_code_utf8[32];
  /// @brief Human-readable EventPoint category string.
  char type_utf8[32];
  /// @brief Formatted target location, symbol, or watch expression.
  char target_utf8[256];
  /// @brief Formatted MPI rank trigger scope (`"All Ranks"`, `"Rank 0"`, etc.).
  char scope_utf8[64];
  /// @brief Optional boolean condition expression (empty if unconditional).
  char condition_utf8[256];
} gridlock_event_point_record_t;

/// @brief Creation descriptor passed to @ref gridlock_dbg_api_t::add_event_point.
typedef struct gridlock_event_point_create_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_event_point_create_desc_t)`.
  uint32_t struct_size;
  /// @brief Non-zero to suspend scoped ranks when the EventPoint triggers.
  int32_t suspend;
  /// @brief EventPoint type string (`"line"`, `"symbol"`, `"watchpoint"`, `"tracepoint"`, `"timepoint"`).
  const char* type_utf8;
  /// @brief Target specification (`"file.cpp:42"`, symbol name, or watch expression).
  const char* target_utf8;
  /// @brief Optional guard condition evaluated before firing (`NULL` for unconditional).
  const char* condition_utf8;
  /// @brief Optional MPI rank scope string (`"all"`, `"0"`, `"0-3"`, `"0,2"`; `NULL` = all).
  const char* scope_utf8;
  /// @brief Optional logpoint format template string (`NULL` to disable logging).
  const char* log_template_utf8;
  /// @brief Non-zero to capture a CoW checkpoint automatically on hit.
  int32_t create_checkpoint;
  /// @brief Non-zero to record a stack trace snapshot on hit.
  int32_t capture_stack;
} gridlock_event_point_create_desc_t;

/// @brief Per-rank latency statistics embedded inside @ref gridlock_timepoint_record_t.
typedef struct gridlock_timepoint_rank_stat_t {
  /// @brief 0-based MPI rank index.
  int32_t rank;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Number of completed start->end timing samples on `rank`.
  uint64_t sample_count;
  /// @brief Most recent interval duration in milliseconds.
  double last_ms;
  /// @brief Minimum observed interval duration in milliseconds.
  double min_ms;
  /// @brief Arithmetic mean interval duration in milliseconds.
  double avg_ms;
  /// @brief Maximum observed interval duration in milliseconds.
  double max_ms;
} gridlock_timepoint_rank_stat_t;

/// @brief Maximum number of per-rank timing rows stored inline in @ref gridlock_timepoint_record_t.
#define GRIDLOCK_MAX_TIMEPOINT_RANK_STATS 64

/// @brief Aggregated cross-rank latency report returned by `query_timepoints`.
typedef struct gridlock_timepoint_record_t {
  /// @brief Caller-filled `sizeof(gridlock_timepoint_record_t)`.
  uint32_t struct_size;
  /// @brief Number of valid entries populated in `per_rank` (`<= GRIDLOCK_MAX_TIMEPOINT_RANK_STATS`).
  uint32_t rank_stat_count;
  /// @brief Owning EventPoint ID.
  uint64_t id;
  /// @brief Total completed timing samples across all ranks.
  uint64_t total_samples;
  /// @brief Global minimum duration across ranks in milliseconds.
  double min_ms;
  /// @brief Global average duration across ranks in milliseconds.
  double avg_ms;
  /// @brief Global maximum duration across ranks in milliseconds.
  double max_ms;
  /// @brief Cross-rank straggler skew percentage `((max - min) / avg) * 100`.
  double skew_pct;
  /// @brief Per-rank timing breakdowns.
  gridlock_timepoint_rank_stat_t per_rank[GRIDLOCK_MAX_TIMEPOINT_RANK_STATS];
  /// @brief Display code such as `"TP-001"`.
  char display_code_utf8[32];
  /// @brief Start anchor `file:line` or symbol specification.
  char start_target_utf8[192];
  /// @brief End anchor `file:line` or symbol specification.
  char end_target_utf8[192];
} gridlock_timepoint_record_t;

/// @brief Bitmask flags describing the active launch mode passed to @ref gridlock_launch_hook_fn_t (ABI v2.1).
typedef enum GridLockLaunchFlags {
  /// @brief Target is launched under an MPI launcher (`mpiexec` / `mpirun` / `srun`).
  GRIDLOCK_LAUNCH_FLAG_MPI      = (1u << 0),
  /// @brief Target is launched via Slurm (`sbatch` / `srun`).
  GRIDLOCK_LAUNCH_FLAG_SLURM    = (1u << 1),
  /// @brief Target is launched on a remote SSH/HPC cluster target.
  GRIDLOCK_LAUNCH_FLAG_REMOTE   = (1u << 2),
  /// @brief Target is launched without an attached debugger.
  GRIDLOCK_LAUNCH_FLAG_NO_DEBUG = (1u << 3)
} GridLockLaunchFlags;

/// @brief Transient launch mutation context passed to @ref gridlock_launch_hook_fn_t (ABI v2.1).
///
/// String pointers are borrowed for the duration of the callback; `writer_ctx` is
/// host-owned and must be forwarded unchanged to the writer callbacks below.
typedef struct gridlock_launch_mutation_ctx_s {
  /// @brief Byte size of @ref gridlock_launch_mutation_ctx_t populated by the host.
  uint32_t struct_size;
  /// @brief Active @ref GridLockLaunchFlags bitmask.
  uint32_t launch_flags;
  /// @brief Target MPI rank count (`1` for serial launches).
  int32_t rank_count;
  /// @brief Explicit alignment padding (`0`).
  uint32_t _pad0;
  /// @brief Target executable path (UTF-8, may be `NULL` or empty).
  const char* target_path_utf8;
  /// @brief Effective working directory (UTF-8, may be `NULL` or empty).
  const char* working_dir_utf8;
  /// @brief Opaque host writer handle passed to writer callbacks.
  void* writer_ctx;
  /// @brief Sets environment variable `key_utf8 = value_utf8` (`overwrite == 0` preserves existing value).
  GridLockStatus (GRIDLOCK_CALL *set_env)(
      void* writer_ctx, const char* key_utf8, const char* value_utf8, int32_t overwrite);
  /// @brief Appends `item_utf8` to path-list env var `key_utf8` (e.g. `LD_PRELOAD`) using `separator` (`':'` if `'\0'`).
  GridLockStatus (GRIDLOCK_CALL *append_path_env)(
      void* writer_ctx, const char* key_utf8, const char* item_utf8, char separator);
  /// @brief Prepends a wrapper/launcher argument token before target execution.
  GridLockStatus (GRIDLOCK_CALL *prepend_wrapper_arg)(
      void* writer_ctx, const char* arg_utf8);
  /// @brief Appends an argument token passed to the target executable.
  GridLockStatus (GRIDLOCK_CALL *append_target_arg)(
      void* writer_ctx, const char* arg_utf8);
} gridlock_launch_mutation_ctx_t;

/// @brief Callback invoked on the host prior to spawning a local, MPI, or Slurm target (ABI v2.1).
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_launch_hook_fn_t)(
    void* plugin_ctx,
    const struct gridlock_host_api_s* host,
    gridlock_launch_mutation_ctx_t* launch_ctx);

/// @brief Registration descriptor passed to @ref gridlock_dbg_api_t::register_launch_hook (ABI v2.1).
typedef struct gridlock_launch_hook_desc_s {
  /// @brief Caller-filled `sizeof(gridlock_launch_hook_desc_t)`.
  uint32_t struct_size;
  /// @brief Execution order priority (lower values execute earlier).
  int32_t priority;
  /// @brief Unique per-plugin hook identifier (UTF-8, required).
  const char* hook_id_utf8;
  /// @brief Non-NULL callback invoked during launch preparation.
  gridlock_launch_hook_fn_t on_prepare_launch;
  /// @brief Opaque plugin context passed to `on_prepare_launch`.
  void* plugin_ctx;
} gridlock_launch_hook_desc_t;

/// @brief Host vtable for debugger state queries, memory I/O, MPI telemetry, and visualizers.
///
/// @par Stop-State & Array-Query Contracts
/// Memory reads/writes and expression evaluation require the target `rank` to be stopped
/// (@ref GRIDLOCK_ERR_NOT_STOPPED otherwise). Array-query functions accept
/// `out_entries == NULL` or `max_entries == 0` to report total count in `out_count`.
typedef struct gridlock_dbg_api_s {
  /// @brief Byte size of @ref gridlock_dbg_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.0); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Writes the currently focused 0-based MPI rank into `out_rank`.
  GridLockStatus (GRIDLOCK_CALL *active_rank)(void* host_ctx, int32_t* out_rank);
  /// @brief Writes the active session's MPI rank count (`0` when idle) into `out_ranks`.
  GridLockStatus (GRIDLOCK_CALL *rank_count)(void* host_ctx, int32_t* out_ranks);
  /// @brief Copies the execution state string (`"Stopped"`, `"Running"`, `"Exited"`, etc.) for `rank`.
  GridLockStatus (GRIDLOCK_CALL *rank_state)(void* host_ctx,
                                             int32_t rank,
                                             char* out_state_utf8,
                                             size_t cap,
                                             size_t* out_len);
  /// @brief Dispatches a raw GDB/MI command asynchronously to `rank` and invokes `reply_cb`.
  GridLockStatus (GRIDLOCK_CALL *send_mi_async)(void* host_ctx,
                                                int32_t rank,
                                                const char* mi_command_utf8,
                                                gridlock_mi_reply_fn_t reply_cb,
                                                void* user_data);
  /// @brief Registers a custom variable type visualizer described by `desc`.
  GridLockStatus (GRIDLOCK_CALL *register_type_visualizer)(void* host_ctx,
                                                           const gridlock_type_visualizer_desc_t* desc);
  /// @brief Removes a previously registered type visualizer by `visualizer_id_utf8`.
  GridLockStatus (GRIDLOCK_CALL *unregister_type_visualizer)(void* host_ctx,
                                                             const char* visualizer_id_utf8);
  /// @brief Displays or updates a custom status badge on `desc->rank` in `ServerRackView`.
  GridLockStatus (GRIDLOCK_CALL *set_rank_badge)(void* host_ctx,
                                                 const gridlock_rank_badge_desc_t* desc);
  /// @brief Removes all plugin badges attached to `rank` by the calling plugin.
  GridLockStatus (GRIDLOCK_CALL *clear_rank_badge)(void* host_ctx, int32_t rank);
  /// @brief Evaluates debugger expression `expr_utf8` on stopped `rank` into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *eval_expr)(void* host_ctx,
                                            int32_t rank,
                                            const char* expr_utf8,
                                            char* out_utf8,
                                            size_t cap,
                                            size_t* out_len);
  /// @brief Reads up to `num_bytes` from virtual `address` in stopped `rank` into `out_bytes`.
  GridLockStatus (GRIDLOCK_CALL *read_memory)(void* host_ctx,
                                              int32_t rank,
                                              uint64_t address,
                                              void* out_bytes,
                                              size_t num_bytes,
                                              size_t* out_read);
  /// @brief Writes `num_bytes` from `in_bytes` to virtual `address` in stopped `rank`.
  GridLockStatus (GRIDLOCK_CALL *write_memory)(void* host_ctx,
                                               int32_t rank,
                                               uint64_t address,
                                               const void* in_bytes,
                                               size_t num_bytes,
                                               size_t* out_written);
  /// @brief Installs a line breakpoint at `file_utf8:line` (1-based) with optional `condition_utf8`.
  GridLockStatus (GRIDLOCK_CALL *set_breakpoint)(void* host_ctx,
                                                 const char* file_utf8,
                                                 int32_t line,
                                                 const char* condition_utf8,
                                                 int32_t* out_bp_id);
  /// @brief Removes a breakpoint previously created with `set_breakpoint`.
  GridLockStatus (GRIDLOCK_CALL *remove_breakpoint)(void* host_ctx, int32_t bp_id);
  /// @brief Queries static type metadata for `expr_utf8` on stopped `rank`.
  GridLockStatus (GRIDLOCK_CALL *query_type_info)(void* host_ctx,
                                                  int32_t rank,
                                                  const char* expr_utf8,
                                                  GridLockTypeInfo* out_info);
  /// @brief Resolves base pointer, count, and element size for a contiguous container `expr_utf8`.
  GridLockStatus (GRIDLOCK_CALL *resolve_contiguous_range)(void* host_ctx,
                                                           int32_t rank,
                                                           const char* expr_utf8,
                                                           GridLockContiguousRange* out_range);
  /// @brief Registers a Variables context-menu action shown for types matching `type_regex`.
  GridLockStatus (GRIDLOCK_CALL *register_variable_action)(void* host_ctx,
                                                           const char* action_id,
                                                           const char* menu_label,
                                                           const char* type_regex,
                                                           GridLockVariableActionCallback cb,
                                                           void* plugin_ctx);
  /// @brief Copies current per-rank MPI collective alignment entries into `out_entries`.
  GridLockStatus (GRIDLOCK_CALL *query_mpi_collectives)(void* host_ctx,
                                                        gridlock_mpi_collective_info_t* out_entries,
                                                        size_t max_entries,
                                                        size_t* out_count);
  /// @brief Copies MPI message-queue records filtered by `rank_filter` (`-1` = all ranks).
  GridLockStatus (GRIDLOCK_CALL *query_mpi_queues)(void* host_ctx,
                                                   int32_t rank_filter,
                                                   gridlock_mpi_queue_record_t* out_records,
                                                   size_t max_records,
                                                   size_t* out_count);
  /// @brief Copies active EventPoint snapshots into `out_records`.
  GridLockStatus (GRIDLOCK_CALL *query_event_points)(void* host_ctx,
                                                     gridlock_event_point_record_t* out_records,
                                                     size_t max_records,
                                                     size_t* out_count);
  /// @brief Registers a new EventPoint from `desc` and returns its ID in `out_id`.
  GridLockStatus (GRIDLOCK_CALL *add_event_point)(void* host_ctx,
                                                  const gridlock_event_point_create_desc_t* desc,
                                                  uint64_t* out_id);
  /// @brief Copies cross-rank Timepoint latency statistics into `out_records`.
  GridLockStatus (GRIDLOCK_CALL *query_timepoints)(void* host_ctx,
                                                   gridlock_timepoint_record_t* out_records,
                                                   size_t max_records,
                                                   size_t* out_count);
  /// @brief Registers a priority-ordered pre-launch env/args hook described by `desc` (ABI v2.1).
  GridLockStatus (GRIDLOCK_CALL *register_launch_hook)(void* host_ctx,
                                                       const gridlock_launch_hook_desc_t* desc);
  /// @brief Unregisters a previously registered launch hook by `hook_id_utf8` (ABI v2.1).
  GridLockStatus (GRIDLOCK_CALL *unregister_launch_hook)(void* host_ctx,
                                                         const char* hook_id_utf8);
  /// @brief Focuses 0-based MPI `rank` and optional `frame_level` (`< 0` keeps current frame) (ABI v2.1).
  GridLockStatus (GRIDLOCK_CALL *focus_rank)(void* host_ctx,
                                             int32_t rank,
                                             int32_t frame_level);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[9];
} gridlock_dbg_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_DBG_API_H */
