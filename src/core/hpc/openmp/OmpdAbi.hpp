/// @file OmpdAbi.hpp
/// @brief Portable OpenMP 5.0/5.1 OMPD C ABI types and dynamic `dlsym` function table (`omp-tools.h` compatible).

#pragma once

#include <cstdint>

#if defined(__has_include)
#if __has_include(<omp-tools.h>)
#include <omp-tools.h>
#define GRIDLOCK_HAS_SYSTEM_OMP_TOOLS_H 1
#endif
#endif

#ifndef GRIDLOCK_HAS_SYSTEM_OMP_TOOLS_H
extern "C" {

typedef uint64_t ompd_size_t;
typedef uint64_t ompd_wait_id_t;
typedef uint64_t ompd_addr_t;
typedef int64_t ompd_word_t;
typedef uint64_t ompd_seg_t;
typedef uint64_t ompd_device_t;
typedef uint64_t ompd_thread_id_t;
typedef uint64_t ompd_icv_id_t;

typedef enum ompd_scope_t {
    ompd_scope_global = 1,
    ompd_scope_address_space = 2,
    ompd_scope_thread = 3,
    ompd_scope_parallel = 4,
    ompd_scope_implicit_task = 5,
    ompd_scope_task = 6
} ompd_scope_t;

typedef enum ompd_rc_t {
    ompd_rc_ok = 0,
    ompd_rc_unavailable = 1,
    ompd_rc_stale_handle = 2,
    ompd_rc_bad_input = 3,
    ompd_rc_error = 4,
    ompd_rc_unsupported = 5,
    ompd_rc_needs_state_tracking = 6,
    ompd_rc_incompatible = 7,
    ompd_rc_device_read_error = 8,
    ompd_rc_device_write_error = 9,
    ompd_rc_nomem = 10,
    ompd_rc_incomplete = 11,
    ompd_rc_callback_error = 12
} ompd_rc_t;

typedef struct ompd_address_t {
    ompd_seg_t segment;
    ompd_addr_t address;
} ompd_address_t;

typedef struct ompd_frame_info_t {
    ompd_address_t frame_address;
    ompd_word_t frame_flag;
} ompd_frame_info_t;

typedef struct _ompd_aspace_handle ompd_address_space_handle_t;
typedef struct _ompd_thread_handle ompd_thread_handle_t;
typedef struct _ompd_parallel_handle ompd_parallel_handle_t;
typedef struct _ompd_task_handle ompd_task_handle_t;
typedef struct _ompd_aspace_cont ompd_address_space_context_t;
typedef struct _ompd_thread_cont ompd_thread_context_t;

typedef struct ompd_device_type_sizes_t {
    uint8_t sizeof_char;
    uint8_t sizeof_short;
    uint8_t sizeof_int;
    uint8_t sizeof_long;
    uint8_t sizeof_long_long;
    uint8_t sizeof_pointer;
} ompd_device_type_sizes_t;

typedef ompd_rc_t (*ompd_callback_memory_alloc_fn_t)(ompd_size_t nbytes, void** ptr);
typedef ompd_rc_t (*ompd_callback_memory_free_fn_t)(void* ptr);
typedef ompd_rc_t (*ompd_callback_get_thread_context_for_thread_id_fn_t)(
    ompd_address_space_context_t* address_space_context,
    ompd_thread_id_t kind,
    ompd_size_t sizeof_thread_id,
    const void* thread_id,
    ompd_thread_context_t** thread_context);
typedef ompd_rc_t (*ompd_callback_sizeof_fn_t)(
    ompd_address_space_context_t* address_space_context,
    ompd_device_type_sizes_t* sizes);
typedef ompd_rc_t (*ompd_callback_symbol_addr_fn_t)(
    ompd_address_space_context_t* address_space_context,
    ompd_thread_context_t* thread_context,
    const char* symbol_name,
    ompd_address_t* symbol_addr,
    const char* file_name);
typedef ompd_rc_t (*ompd_callback_memory_read_fn_t)(
    ompd_address_space_context_t* address_space_context,
    ompd_thread_context_t* thread_context,
    const ompd_address_t* addr,
    ompd_size_t nbytes,
    void* buffer);
typedef ompd_rc_t (*ompd_callback_memory_write_fn_t)(
    ompd_address_space_context_t* address_space_context,
    ompd_thread_context_t* thread_context,
    const ompd_address_t* addr,
    ompd_size_t nbytes,
    const void* buffer);
typedef ompd_rc_t (*ompd_callback_device_host_fn_t)(
    ompd_address_space_context_t* address_space_context,
    const void* input,
    ompd_size_t unit_size,
    ompd_size_t count,
    void* output);
typedef ompd_rc_t (*ompd_callback_print_string_fn_t)(const char* string, int category);

typedef struct ompd_callbacks_t {
    ompd_callback_memory_alloc_fn_t alloc_memory;
    ompd_callback_memory_free_fn_t free_memory;
    ompd_callback_print_string_fn_t print_string;
    ompd_callback_sizeof_fn_t sizeof_type;
    ompd_callback_symbol_addr_fn_t symbol_addr_lookup;
    ompd_callback_memory_read_fn_t read_memory;
    ompd_callback_memory_write_fn_t write_memory;
    ompd_callback_memory_read_fn_t read_string;
    ompd_callback_device_host_fn_t device_to_host;
    ompd_callback_device_host_fn_t host_to_device;
    ompd_callback_get_thread_context_for_thread_id_fn_t get_thread_context_for_thread_id;
} ompd_callbacks_t;

}  // extern "C"
#endif

namespace gridlock::core::hpc {

/// @brief Standard OpenMP 5.0 OMPD thread-ID kind constants (`ompd-types.h`).
inline constexpr ompd_thread_id_t kOmpdThreadIdPthread = 0;
inline constexpr ompd_thread_id_t kOmpdThreadIdLwp = 1;
inline constexpr ompd_icv_id_t kOmpdIcvUndefined = 0;
inline constexpr ompd_word_t kOmpdApiVersion50 = 201811;

/// @brief Function pointer table for OpenMP 5.0/5.1 OMPD handle traversal and multi-scope ICV queries.
struct OmpdFunctionTable {
    // Lifecycle & address-space handles
    ompd_rc_t (*initialize)(ompd_word_t api_version, const ompd_callbacks_t* callbacks) = nullptr;
    ompd_rc_t (*get_api_version)(ompd_word_t* version) = nullptr;
    ompd_rc_t (*finalize)(void) = nullptr;
    ompd_rc_t (*process_initialize)(ompd_address_space_context_t* context,
                                    ompd_address_space_handle_t** handle) = nullptr;
    ompd_rc_t (*rel_address_space_handle)(ompd_address_space_handle_t* handle) = nullptr;

    // Thread handles & state
    ompd_rc_t (*get_thread_handle)(ompd_address_space_handle_t* handle,
                                   ompd_thread_id_t kind,
                                   ompd_size_t sizeof_thread_id,
                                   const void* thread_id,
                                   ompd_thread_handle_t** thread_handle) = nullptr;
    ompd_rc_t (*get_thread_in_parallel)(ompd_parallel_handle_t* parallel_handle,
                                        int thread_num,
                                        ompd_thread_handle_t** thread_handle) = nullptr;
    ompd_rc_t (*rel_thread_handle)(ompd_thread_handle_t* thread_handle) = nullptr;
    ompd_rc_t (*thread_handle_compare)(ompd_thread_handle_t* thread_handle_1,
                                       ompd_thread_handle_t* thread_handle_2,
                                       int* cmp_value) = nullptr;
    ompd_rc_t (*get_thread_id)(ompd_thread_handle_t* thread_handle,
                               ompd_thread_id_t kind,
                               ompd_size_t sizeof_thread_id,
                               void* thread_id) = nullptr;
    ompd_rc_t (*get_state)(ompd_thread_handle_t* thread_handle,
                           ompd_word_t* state,
                           ompd_wait_id_t* wait_id) = nullptr;

    // Parallel region & enclosing parallel chain handles
    ompd_rc_t (*get_curr_parallel_handle)(ompd_thread_handle_t* thread_handle,
                                          ompd_parallel_handle_t** parallel_handle) = nullptr;
    ompd_rc_t (*get_enclosing_parallel_handle)(ompd_parallel_handle_t* parallel_handle,
                                               ompd_parallel_handle_t** enclosing_parallel_handle) = nullptr;
    ompd_rc_t (*get_task_parallel_handle)(ompd_task_handle_t* task_handle,
                                          ompd_parallel_handle_t** task_parallel_handle) = nullptr;
    ompd_rc_t (*rel_parallel_handle)(ompd_parallel_handle_t* parallel_handle) = nullptr;
    ompd_rc_t (*parallel_handle_compare)(ompd_parallel_handle_t* parallel_handle_1,
                                         ompd_parallel_handle_t* parallel_handle_2,
                                         int* cmp_value) = nullptr;

    // Task & generating/scheduling task handles
    ompd_rc_t (*get_curr_task_handle)(ompd_thread_handle_t* thread_handle,
                                      ompd_task_handle_t** task_handle) = nullptr;
    ompd_rc_t (*get_generating_task_handle)(ompd_task_handle_t* task_handle,
                                            ompd_task_handle_t** generating_task_handle) = nullptr;
    ompd_rc_t (*get_scheduling_task_handle)(ompd_task_handle_t* task_handle,
                                            ompd_task_handle_t** scheduling_task_handle) = nullptr;
    ompd_rc_t (*get_task_in_parallel)(ompd_parallel_handle_t* parallel_handle,
                                      int thread_num,
                                      ompd_task_handle_t** task_handle) = nullptr;
    ompd_rc_t (*rel_task_handle)(ompd_task_handle_t* task_handle) = nullptr;
    ompd_rc_t (*task_handle_compare)(ompd_task_handle_t* task_handle_1,
                                     ompd_task_handle_t* task_handle_2,
                                     int* cmp_value) = nullptr;
    ompd_rc_t (*get_task_function)(ompd_task_handle_t* task_handle,
                                   ompd_address_t* entry_point) = nullptr;
    ompd_rc_t (*get_task_frame)(ompd_task_handle_t* task_handle,
                                ompd_frame_info_t* exit_frame,
                                ompd_frame_info_t* enter_frame) = nullptr;

    // Multi-scope ICV enumeration & retrieval
    ompd_rc_t (*enumerate_icvs)(ompd_address_space_handle_t* handle,
                                ompd_icv_id_t current,
                                ompd_icv_id_t* next_id,
                                const char** next_icv_name,
                                ompd_scope_t* next_scope,
                                int* more) = nullptr;
    ompd_rc_t (*get_icv_from_scope)(void* handle,
                                    ompd_scope_t scope,
                                    ompd_icv_id_t icv_id,
                                    ompd_word_t* icv_value) = nullptr;
    ompd_rc_t (*get_icv_string_from_scope)(void* handle,
                                           ompd_scope_t scope,
                                           ompd_icv_id_t icv_id,
                                           const char** icv_string) = nullptr;

    /// @brief Returns true when core handle-traversal entry points are populated.
    bool hasCoreTraversalSymbols() const noexcept {
        return process_initialize && rel_address_space_handle &&
               get_thread_handle && rel_thread_handle &&
               get_curr_parallel_handle && get_enclosing_parallel_handle && rel_parallel_handle &&
               get_curr_task_handle && rel_task_handle;
    }

    /// @brief Returns true when ICV enumeration and retrieval symbols are populated.
    bool hasIcvQuerySymbols() const noexcept {
        return enumerate_icvs && (get_icv_from_scope || get_icv_string_from_scope);
    }

    /// @brief Populates function pointers from a `dlopen` shared-object handle.
    void resolveFromDlHandle(void* dlHandle);
};

}  // namespace gridlock::core::hpc
