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

#define GRIDLOCK_MAKE_API_VERSION(major, minor) \
  ((((uint32_t)(major)) << 16u) | (((uint32_t)(minor)) & 0xFFFFu))
#define GRIDLOCK_API_VERSION_MAJOR(ver) (((uint32_t)(ver)) >> 16u)
#define GRIDLOCK_API_VERSION_MINOR(ver) (((uint32_t)(ver)) & 0xFFFFu)

typedef int32_t GridLockStatus;

enum GridLockStatusCode {
  GRIDLOCK_OK = 0,
  GRIDLOCK_ERR_INVALID_ARG = -1,
  GRIDLOCK_ERR_ABI_MISMATCH = -2,
  GRIDLOCK_ERR_BUFFER_TOO_SMALL = -3,
  GRIDLOCK_ERR_NOT_STOPPED = -4,
  GRIDLOCK_ERR_INVALID_RANK = -5,
  GRIDLOCK_ERR_EVAL_FAILED = -6,
  GRIDLOCK_ERR_MEMORY_READ_FAILED = -7,
  GRIDLOCK_ERR_UNSUPPORTED = -8,
  GRIDLOCK_ERR_TIMEOUT = -9,
  GRIDLOCK_ERR_CANCELLED = -10,
  GRIDLOCK_ERR_NOT_FOUND = -11,
  GRIDLOCK_ERR_PERMISSION_DENIED = -12,
  GRIDLOCK_ERR_READ_ONLY = -13
};

typedef int32_t GridLockLogLevel;

enum GridLockLogLevelCode {
  GRIDLOCK_LOG_TRACE = 0,
  GRIDLOCK_LOG_DEBUG = 1,
  GRIDLOCK_LOG_INFO = 2,
  GRIDLOCK_LOG_WARN = 3,
  GRIDLOCK_LOG_ERROR = 4
};

typedef void (GRIDLOCK_CALL *gridlock_deferred_fn_t)(void* user_data);

typedef struct gridlock_core_api_s {
  uint32_t struct_size;
  void* (GRIDLOCK_CALL *alloc_bytes)(void* host_ctx, size_t num_bytes);
  void (GRIDLOCK_CALL *free_bytes)(void* host_ctx, void* ptr);
  GridLockStatus (GRIDLOCK_CALL *log_message)(void* host_ctx,
                                              GridLockLogLevel level,
                                              const char* utf8_msg);
  GridLockStatus (GRIDLOCK_CALL *get_config_dir)(void* host_ctx,
                                                 char* out_utf8,
                                                 size_t cap,
                                                 size_t* out_len);
  GridLockStatus (GRIDLOCK_CALL *get_data_dir)(void* host_ctx,
                                               char* out_utf8,
                                               size_t cap,
                                               size_t* out_len);
  GridLockStatus (GRIDLOCK_CALL *get_workspace_root)(void* host_ctx,
                                                     char* out_utf8,
                                                     size_t cap,
                                                     size_t* out_len);
  GridLockStatus (GRIDLOCK_CALL *is_workspace_trusted)(void* host_ctx,
                                                       bool* out_trusted);
  GridLockStatus (GRIDLOCK_CALL *defer_fn)(void* host_ctx,
                                           uint32_t delay_ms,
                                           gridlock_deferred_fn_t fn,
                                           void* user_data);
} gridlock_core_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_CORE_API_H */
