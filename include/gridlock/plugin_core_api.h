/*
 * plugin_core_api.h - GridLock Plugin ABI v2.0 Core Host Services
 *
 * Pure C99 ABI header: zero C++ or GUI framework dependencies.
 */

#ifndef GRIDLOCK_PLUGIN_CORE_API_H
#define GRIDLOCK_PLUGIN_CORE_API_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef GRIDLOCK_CALL
#if defined(_WIN32)
#define GRIDLOCK_CALL __cdecl
#else
#define GRIDLOCK_CALL
#endif
#endif

#ifndef GRIDLOCK_PLUGIN_EXPORT
#if defined(_WIN32) && !defined(GRIDLOCK_BUILDING_HOST)
#define GRIDLOCK_PLUGIN_EXPORT __declspec(dllexport)
#elif !defined(_WIN32) && (defined(__GNUC__) || defined(__clang__))
#define GRIDLOCK_PLUGIN_EXPORT __attribute__((visibility("default")))
#else
#define GRIDLOCK_PLUGIN_EXPORT
#endif
#endif

// Packs 16-bit major and minor version numbers into a single `uint32_t`.
#define GRIDLOCK_MAKE_API_VERSION(major, minor) \
  ((((uint32_t)(major)) << 16u) | (((uint32_t)(minor)) & 0xFFFFu))
// Extracts the major version field from a packed ABI version integer.
#define GRIDLOCK_API_VERSION_MAJOR(ver) (((uint32_t)(ver)) >> 16u)
// Extracts the minor version field from a packed ABI version integer.
#define GRIDLOCK_API_VERSION_MINOR(ver) (((uint32_t)(ver)) & 0xFFFFu)

// Signed 32-bit status code returned by ABI v2.0 host calls and plugin hooks.
// Zero (`GRIDLOCK_OK`) denotes success; negative values are `GridLockStatusCode`.
typedef int32_t GridLockStatus;

// Canonical status codes shared across all GridLock plugin ABI sub-tables.
// Functions writing UTF-8 output into caller-supplied buffers return
// `GRIDLOCK_ERR_BUFFER_TOO_SMALL` and set `out_len` to the required byte count
// (excluding the trailing NUL) when `cap` is insufficient.
enum GridLockStatusCode {
  // Operation succeeded.
  GRIDLOCK_OK = 0,
  // One or more arguments were NULL, out of range, or failed validation.
  GRIDLOCK_ERR_INVALID_ARG = -1,
  // Caller `struct_size` or `api_version` is incompatible with the host ABI.
  GRIDLOCK_ERR_ABI_MISMATCH = -2,
  // Output buffer capacity `cap` could not hold the result plus NUL terminator.
  GRIDLOCK_ERR_BUFFER_TOO_SMALL = -3,
  // Target rank must be suspended before executing the requested query or write.
  GRIDLOCK_ERR_NOT_STOPPED = -4,
  // Supplied MPI rank index is negative or outside `[0, rank_count)`.
  GRIDLOCK_ERR_INVALID_RANK = -5,
  // Debugger expression evaluation failed or returned an unparseable error.
  GRIDLOCK_ERR_EVAL_FAILED = -6,
  // Reading or writing target process memory failed.
  GRIDLOCK_ERR_MEMORY_READ_FAILED = -7,
  // Active backend or host build does not support the requested operation.
  GRIDLOCK_ERR_UNSUPPORTED = -8,
  // Operation timed out before the debugger backend replied.
  GRIDLOCK_ERR_TIMEOUT = -9,
  // Operation was cancelled by the user or aborted during plugin unload.
  GRIDLOCK_ERR_CANCELLED = -10,
  // Referenced buffer, symbol, hook, command, or panel ID does not exist.
  GRIDLOCK_ERR_NOT_FOUND = -11,
  // Action blocked because the active workspace is untrusted or restricted.
  GRIDLOCK_ERR_PERMISSION_DENIED = -12,
  // Mutation rejected because the target buffer or object is read-only.
  GRIDLOCK_ERR_READ_ONLY = -13
};

// Signed 32-bit severity passed to `gridlock_core_api_t::log_message`.
typedef int32_t GridLockLogLevel;

// Severity levels for plugin log output routed to the host diagnostics log.
enum GridLockLogLevelCode {
  // High-volume diagnostic trace output.
  GRIDLOCK_LOG_TRACE = 0,
  // Developer debugging details.
  GRIDLOCK_LOG_DEBUG = 1,
  // Normal informational messages.
  GRIDLOCK_LOG_INFO = 2,
  // Recoverable anomalies or degraded behavior.
  GRIDLOCK_LOG_WARN = 3,
  // Non-fatal plugin errors requiring user or author attention.
  GRIDLOCK_LOG_ERROR = 4
};

// Callback signature scheduled via `gridlock_core_api_t::defer_fn`.
// Always executes on the host GUI thread; cancelled automatically if the plugin
// unloads before `delay_ms` elapses.
typedef void (GRIDLOCK_CALL *gridlock_deferred_fn_t)(void* user_data);

// Core host utility vtable providing allocator, logging, paths, trust, and timers.
// Every function requires `host_ctx` from `gridlock_host_api_t`. Path getters
// write NUL-terminated UTF-8 into `out_utf8` and report required byte length in
// `out_len`; `defer_fn` rejects `delay_ms > INT32_MAX` with `GRIDLOCK_ERR_INVALID_ARG`.
typedef struct gridlock_core_api_s {
  // Byte size of `gridlock_core_api_t` populated by the host.
  uint32_t struct_size;
  // Allocates `num_bytes` from the host heap; release via `free_bytes`.
  void* (GRIDLOCK_CALL *alloc_bytes)(void* host_ctx, size_t num_bytes);
  // Frees a buffer previously returned by `alloc_bytes` (NULL is a no-op).
  void (GRIDLOCK_CALL *free_bytes)(void* host_ctx, void* ptr);
  // Appends a UTF-8 log message tagged with the calling plugin ID and `level`.
  GridLockStatus (GRIDLOCK_CALL *log_message)(void* host_ctx,
                                              GridLockLogLevel level,
                                              const char* utf8_msg);
  // Copies the active GridLock configuration directory path into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *get_config_dir)(void* host_ctx,
                                                 char* out_utf8,
                                                 size_t cap,
                                                 size_t* out_len);
  // Copies the writable plugin data directory path into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *get_data_dir)(void* host_ctx,
                                               char* out_utf8,
                                               size_t cap,
                                               size_t* out_len);
  // Copies the active workspace root path into `out_utf8` (empty if none open).
  GridLockStatus (GRIDLOCK_CALL *get_workspace_root)(void* host_ctx,
                                                     char* out_utf8,
                                                     size_t cap,
                                                     size_t* out_len);
  // Sets `*out_trusted` to true only when the workspace passed SHA-256 trust verification.
  GridLockStatus (GRIDLOCK_CALL *is_workspace_trusted)(void* host_ctx,
                                                       bool* out_trusted);
  // Schedules `fn(user_data)` once on the GUI thread after `delay_ms` milliseconds.
  GridLockStatus (GRIDLOCK_CALL *defer_fn)(void* host_ctx,
                                           uint32_t delay_ms,
                                           gridlock_deferred_fn_t fn,
                                           void* user_data);
} gridlock_core_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_CORE_API_H */
