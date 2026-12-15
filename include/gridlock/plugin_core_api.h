/**
 * @file plugin_core_api.h
 * @brief GridLock Plugin ABI v2.0 core host services, status codes, and version macros.
 *
 * Pure C99 ABI header with zero C++ or GUI framework dependencies.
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

/// @brief Packs 16-bit major and minor version numbers into a single `uint32_t`.
#define GRIDLOCK_MAKE_API_VERSION(major, minor) \
  ((((uint32_t)(major)) << 16u) | (((uint32_t)(minor)) & 0xFFFFu))
/// @brief Extracts the major version field from a packed ABI version integer.
#define GRIDLOCK_API_VERSION_MAJOR(ver) (((uint32_t)(ver)) >> 16u)
/// @brief Extracts the minor version field from a packed ABI version integer.
#define GRIDLOCK_API_VERSION_MINOR(ver) (((uint32_t)(ver)) & 0xFFFFu)

/// @brief Signed 32-bit status code returned by ABI v2.0 host calls and plugin hooks.
///
/// Zero (@ref GRIDLOCK_OK) denotes success; negative values are @ref GridLockStatusCode.
typedef int32_t GridLockStatus;

/// @brief Canonical status codes shared across all GridLock plugin ABI sub-tables.
///
/// @par Buffer-Sizing Convention
/// Functions writing UTF-8 output into caller-supplied buffers return
/// @ref GRIDLOCK_ERR_BUFFER_TOO_SMALL and write the required byte count (excluding the
/// trailing NUL terminator) to `out_len` when `cap` is insufficient.
enum GridLockStatusCode {
  /// @brief Operation succeeded.
  GRIDLOCK_OK = 0,
  /// @brief One or more arguments were `NULL`, out of range, or failed validation.
  GRIDLOCK_ERR_INVALID_ARG = -1,
  /// @brief Caller `struct_size` or `api_version` is incompatible with the host ABI.
  GRIDLOCK_ERR_ABI_MISMATCH = -2,
  /// @brief Output buffer capacity `cap` could not hold the result plus NUL terminator.
  GRIDLOCK_ERR_BUFFER_TOO_SMALL = -3,
  /// @brief Target rank must be suspended before executing the requested query or write.
  GRIDLOCK_ERR_NOT_STOPPED = -4,
  /// @brief Supplied MPI rank index is negative or outside `[0, rank_count)`.
  GRIDLOCK_ERR_INVALID_RANK = -5,
  /// @brief Debugger expression evaluation failed or returned an unparseable error.
  GRIDLOCK_ERR_EVAL_FAILED = -6,
  /// @brief Reading or writing target process memory failed.
  GRIDLOCK_ERR_MEMORY_READ_FAILED = -7,
  /// @brief Active backend or host build does not support the requested operation.
  GRIDLOCK_ERR_UNSUPPORTED = -8,
  /// @brief Operation timed out before the debugger backend replied.
  GRIDLOCK_ERR_TIMEOUT = -9,
  /// @brief Operation was cancelled by the user or aborted during plugin unload.
  GRIDLOCK_ERR_CANCELLED = -10,
  /// @brief Referenced buffer, symbol, hook, command, or panel ID does not exist.
  GRIDLOCK_ERR_NOT_FOUND = -11,
  /// @brief Action blocked because the active workspace is untrusted or restricted.
  GRIDLOCK_ERR_PERMISSION_DENIED = -12,
  /// @brief Mutation rejected because the target buffer or object is read-only.
  GRIDLOCK_ERR_READ_ONLY = -13
};

/// @brief Signed 32-bit severity passed to @ref gridlock_core_api_t::log_message.
typedef int32_t GridLockLogLevel;

/// @brief Severity levels for plugin log output routed to the host diagnostics log.
enum GridLockLogLevelCode {
  /// @brief High-volume diagnostic trace output.
  GRIDLOCK_LOG_TRACE = 0,
  /// @brief Developer debugging details.
  GRIDLOCK_LOG_DEBUG = 1,
  /// @brief Normal informational messages.
  GRIDLOCK_LOG_INFO = 2,
  /// @brief Recoverable anomalies or degraded behavior.
  GRIDLOCK_LOG_WARN = 3,
  /// @brief Non-fatal plugin errors requiring user or author attention.
  GRIDLOCK_LOG_ERROR = 4
};

/// @brief Callback signature scheduled via @ref gridlock_core_api_t::defer_fn.
///
/// Always executes on the host GUI thread and is cancelled automatically if the plugin
/// unloads before `delay_ms` elapses.
///
/// @param[in] user_data Opaque pointer passed to `defer_fn`.
typedef void (GRIDLOCK_CALL *gridlock_deferred_fn_t)(void* user_data);

/// @brief Core host utility vtable providing allocator, logging, paths, trust, and timers.
///
/// @par Calling Contract
/// Every function requires `host_ctx` from @ref gridlock_host_api_t. Path getters write
/// NUL-terminated UTF-8 into `out_utf8` and report the required byte length in `out_len`;
/// `defer_fn` rejects `delay_ms > INT32_MAX` with @ref GRIDLOCK_ERR_INVALID_ARG.
typedef struct gridlock_core_api_s {
  /// @brief Byte size of @ref gridlock_core_api_t populated by the host.
  uint32_t struct_size;
  /// @brief Reserved bitmask (`0` in ABI v2.0); ensures 8-byte alignment for function pointers.
  uint32_t reserved_flags;
  /// @brief Allocates `num_bytes` from the host heap; release via `free_bytes`.
  void* (GRIDLOCK_CALL *alloc_bytes)(void* host_ctx, size_t num_bytes);
  /// @brief Frees a buffer previously returned by `alloc_bytes` (`NULL` is a no-op).
  void (GRIDLOCK_CALL *free_bytes)(void* host_ctx, void* ptr);
  /// @brief Appends a UTF-8 log message tagged with the calling plugin ID and `level`.
  GridLockStatus (GRIDLOCK_CALL *log_message)(void* host_ctx,
                                              GridLockLogLevel level,
                                              const char* utf8_msg);
  /// @brief Copies the active GridLock configuration directory path into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *get_config_dir)(void* host_ctx,
                                                 char* out_utf8,
                                                 size_t cap,
                                                 size_t* out_len);
  /// @brief Copies the writable plugin data directory path into `out_utf8`.
  GridLockStatus (GRIDLOCK_CALL *get_data_dir)(void* host_ctx,
                                               char* out_utf8,
                                               size_t cap,
                                               size_t* out_len);
  /// @brief Copies the active workspace root path into `out_utf8` (empty if none open).
  GridLockStatus (GRIDLOCK_CALL *get_workspace_root)(void* host_ctx,
                                                     char* out_utf8,
                                                     size_t cap,
                                                     size_t* out_len);
  /// @brief Sets `*out_trusted` to true only when the workspace passed SHA-256 trust verification.
  GridLockStatus (GRIDLOCK_CALL *is_workspace_trusted)(void* host_ctx,
                                                       bool* out_trusted);
  /// @brief Schedules `fn(user_data)` once on the GUI thread after `delay_ms` milliseconds.
  GridLockStatus (GRIDLOCK_CALL *defer_fn)(void* host_ctx,
                                           uint32_t delay_ms,
                                           gridlock_deferred_fn_t fn,
                                           void* user_data);
  /// @brief Zero-initialized trailing reserved slots for ABI v2.x forward compatibility.
  void* _reserved[12];
} gridlock_core_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_CORE_API_H */
