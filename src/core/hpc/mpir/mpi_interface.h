/// @file mpi_interface.h
/// @brief Standard MPIR / `mqs_` MPI debugger queue-inspection C ABI (`libompi_dbg_msgq.so`, `libtvmpich.so`).
/// @par ABI Compatibility
/// Defines the portable Etnus/TotalView/GDB MPIR message-queue binary interface structures,
/// callback tables, and DLL entrypoints so GridLock can `dlopen` vendor MPI debugger libraries
/// and bridge `mqs_fetch_data` directly to GDB/MI `-data-read-memory-bytes`. Binary layout must
/// remain ABI-compatible with vendor MPIR libraries (`MQS_INTERFACE_COMPATIBILITY == 2`).

#ifndef GRIDLOCK_MPIR_MPI_INTERFACE_H
#define GRIDLOCK_MPIR_MPI_INTERFACE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief MPIR message-queue interface compatibility level and return codes.
#define MQS_INTERFACE_COMPATIBILITY 2
#define MQS_OK 0
#define MQS_NO_MORE_OPS 1
#define MQS_END_OF_LIST 1
#define MQS_FIRST_USER_CODE 100

/// @brief Target-process virtual address type passed across the `mqs_` ABI.
typedef uint64_t mqs_taddr_t;
/// @brief Target-process signed word integer type passed across the `mqs_` ABI.
typedef int64_t mqs_tword_t;

/// @brief Opaque debugger-owned handle representing a loaded executable/library image.
typedef struct mqs_image_t mqs_image;
/// @brief Opaque debugger-owned handle representing a single paused MPI rank process.
typedef struct mqs_process_t mqs_process;
/// @brief Opaque debugger-owned handle representing a target DWARF/C type descriptor.
typedef struct mqs_type_t mqs_type;
/// @brief Opaque DLL-owned per-image state stored via `mqs_put_image_info_fp`.
typedef struct mqs_image_info_t mqs_image_info;
/// @brief Opaque DLL-owned per-process state stored via `mqs_put_process_info_fp`.
typedef struct mqs_process_info_t mqs_process_info;

/// @brief Queue bucket selector passed to `mqs_setup_operation_iterator_ft`.
typedef enum {
  mqs_pending_receives = 0,
  mqs_unexpected_messages = 1,
  mqs_pending_sends = 2
} mqs_op_class;

/// @brief Completion status reported in `mqs_pending_operation::status`.
typedef enum {
  mqs_st_pending = 0,
  mqs_st_matched = 1,
  mqs_st_complete = 2
} mqs_status;

/// @brief Target-architecture primitive byte widths queried by the MPIR DLL.
typedef struct {
  int short_size;
  int int_size;
  int long_size;
  int long_long_size;
  int pointer_size;
} mqs_target_type_sizes;

/// @brief Descriptor for a single MPI communicator enumerated by the MPIR DLL.
typedef struct {
  mqs_taddr_t unique_id;
  mqs_tword_t size;
  mqs_tword_t local_rank;
  char name[64];
} mqs_communicator;

/// @brief Descriptor for a single pending receive, unexpected message, or pending send yielded by `mqs_next_operation_ft`.
typedef struct {
  int status;
  mqs_tword_t desired_local_rank;
  mqs_tword_t desired_global_rank;
  int tag_wild;
  mqs_tword_t desired_tag;
  mqs_tword_t desired_length;
  int system_buffer;
  mqs_taddr_t buffer;
  mqs_tword_t actual_local_rank;
  mqs_tword_t actual_global_rank;
  mqs_tword_t actual_tag;
  mqs_tword_t actual_length;
  char extra_text[5][64];
} mqs_pending_operation;

/// @brief Debugger-provided memory, logging, and handle-storage callback prototypes.
typedef void* (*mqs_malloc_ft)(size_t bytes);
typedef void (*mqs_free_ft)(void* ptr);
typedef void (*mqs_dprints_ft)(const char* msg);
typedef char* (*mqs_errorstring_ft)(int errcode);
typedef void (*mqs_put_image_info_ft)(mqs_image* image, mqs_image_info* info);
typedef mqs_image_info* (*mqs_get_image_info_ft)(mqs_image* image);
typedef void (*mqs_put_process_info_ft)(mqs_process* process, mqs_process_info* info);
typedef mqs_process_info* (*mqs_get_process_info_ft)(mqs_process* process);

/// @brief Dispatch table of host debugger basic callbacks registered once per DLL load.
typedef struct {
  mqs_malloc_ft mqs_malloc_fp;
  mqs_free_ft mqs_free_fp;
  mqs_dprints_ft mqs_dprints_fp;
  mqs_errorstring_ft mqs_errorstring_fp;
  mqs_put_image_info_ft mqs_put_image_info_fp;
  mqs_get_image_info_ft mqs_get_image_info_fp;
  mqs_put_process_info_ft mqs_put_process_info_fp;
  mqs_get_process_info_ft mqs_get_process_info_fp;
} mqs_basic_callbacks;

/// @brief Debugger-provided symbol and type-layout lookup callback prototypes.
typedef void (*mqs_get_type_sizes_ft)(mqs_process* process, mqs_target_type_sizes* sizes);
typedef int (*mqs_find_function_ft)(mqs_image* image, char* name, int force, mqs_taddr_t* addr);
typedef int (*mqs_find_symbol_ft)(mqs_image* image, char* name, mqs_taddr_t* addr);
typedef mqs_type* (*mqs_find_type_ft)(mqs_image* image, char* name, int lang);
typedef int (*mqs_field_offset_ft)(mqs_type* type, char* field_name);
typedef int (*mqs_sizeof_ft)(mqs_type* type);

/// @brief Dispatch table of image-level symbol and DWARF type callbacks supplied to `mqs_setup_image_ft`.
typedef struct {
  mqs_get_type_sizes_ft mqs_get_type_sizes_fp;
  mqs_find_function_ft mqs_find_function_fp;
  mqs_find_symbol_ft mqs_find_symbol_fp;
  mqs_find_type_ft mqs_find_type_fp;
  mqs_field_offset_ft mqs_field_offset_fp;
  mqs_sizeof_ft mqs_sizeof_fp;
} mqs_image_callbacks;

/// @brief Debugger-provided per-process memory fetch and byte-order callback prototypes bridged to GDB/MI `-data-read-memory-bytes`.
typedef int (*mqs_get_global_rank_ft)(mqs_process* process);
typedef mqs_image* (*mqs_get_image_ft)(mqs_process* process);
typedef int (*mqs_fetch_data_ft)(mqs_process* process, mqs_taddr_t addr, int asize, void* data);
typedef void (*mqs_target_to_host_ft)(mqs_process* process, const void* in_data, void* out_data,
                                      int asize);

/// @brief Dispatch table of per-rank memory-read callbacks supplied to `mqs_setup_process_ft`.
typedef struct {
  mqs_get_global_rank_ft mqs_get_global_rank_fp;
  mqs_get_image_ft mqs_get_image_fp;
  mqs_fetch_data_ft mqs_fetch_data_fp;
  mqs_target_to_host_ft mqs_target_to_host_fp;
} mqs_process_callbacks;

/// @brief Vendor MPIR DLL entrypoint prototypes exported by `libompi_dbg_msgq.so` and `libtvmpich.so`.
typedef int (*mqs_version_compatibility_ft)(void);
typedef char* (*mqs_version_string_ft)(void);
typedef int (*mqs_setup_basic_callbacks_ft)(const mqs_basic_callbacks* cb);
typedef int (*mqs_setup_image_ft)(mqs_image* image, const mqs_image_callbacks* cb);
typedef int (*mqs_image_has_queues_ft)(mqs_image* image, char** message);
typedef int (*mqs_setup_process_ft)(mqs_process* process, const mqs_process_callbacks* cb);
typedef int (*mqs_process_has_queues_ft)(mqs_process* process, char** message);
typedef int (*mqs_update_communicator_list_ft)(mqs_process* process);
typedef int (*mqs_setup_communicator_iterator_ft)(mqs_process* process);
typedef int (*mqs_get_communicator_ft)(mqs_process* process, mqs_communicator* comm);
typedef int (*mqs_next_communicator_ft)(mqs_process* process);
typedef int (*mqs_setup_operation_iterator_ft)(mqs_process* process, int op_class);
typedef int (*mqs_next_operation_ft)(mqs_process* process, mqs_pending_operation* op);
typedef void (*mqs_destroy_process_info_ft)(mqs_process_info* info);
typedef void (*mqs_destroy_image_info_ft)(mqs_image_info* info);

/// @brief Resolved function-pointer table populated from a `dlopen`-ed vendor MPIR debug library by `MpirMessageQueueAdapter`.
typedef struct {
  mqs_version_compatibility_ft version_compatibility;
  mqs_version_string_ft version_string;
  mqs_setup_basic_callbacks_ft setup_basic_callbacks;
  mqs_setup_image_ft setup_image;
  mqs_image_has_queues_ft image_has_queues;
  mqs_setup_process_ft setup_process;
  mqs_process_has_queues_ft process_has_queues;
  mqs_update_communicator_list_ft update_communicator_list;
  mqs_setup_communicator_iterator_ft setup_communicator_iterator;
  mqs_get_communicator_ft get_communicator;
  mqs_next_communicator_ft next_communicator;
  mqs_setup_operation_iterator_ft setup_operation_iterator;
  mqs_next_operation_ft next_operation;
  mqs_destroy_process_info_ft destroy_process_info;
  mqs_destroy_image_info_ft destroy_image_info;
} mqs_basic_entrypoints;

#ifdef __cplusplus
}
#endif

#endif  // GRIDLOCK_MPIR_MPI_INTERFACE_H
