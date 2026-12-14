/**
 * @file gridlock_pmpi_internal.h
 * @brief Internal shared helpers and process-local lock between `gridlock_pmpi.c` and `gridlock_pmpi_types.c`.
 */

#ifndef GRIDLOCK_PMPI_INTERNAL_H
#define GRIDLOCK_PMPI_INTERNAL_H

#include "core/hpc/pmpi/GridlockPmpiShm.h"

#include <mpi.h>
#include <stddef.h>
#include <stdint.h>

extern int g_gridlock_pmpi_rank;

gridlock_pmpi_rank_shm_t* gridlock_pmpi_get_shm(void);
void gridlock_pmpi_init_shm_once(void);
void gridlock_pmpi_lock(void);
void gridlock_pmpi_unlock(void);
void gridlock_pmpi_copy_cstr(char* dst, size_t cap, const char* src);
void gridlock_pmpi_format_comm_label_locked(MPI_Comm comm, char* out, size_t cap);
void gridlock_pmpi_capture_caller_info(void* ret_addr, uint64_t* out_pc, uint64_t* out_elf_off,
                                       char* out_func, size_t func_cap,
                                       char* out_mod, size_t mod_cap);
uint64_t gridlock_pmpi_compute_payload_bytes(int count, MPI_Datatype datatype);
uint32_t gridlock_pmpi_format_dtype_signature_locked(MPI_Datatype dt, char* out_sig, size_t cap);
uint32_t gridlock_pmpi_capture_preview_bytes(const void* buf, int count, MPI_Datatype datatype,
                                             uint8_t* out_buf, uint32_t out_cap);
void gridlock_pmpi_reset_comm_coll_seq_locked(uint64_t comm_handle);
void gridlock_pmpi_on_request_completed_locked(gridlock_pmpi_rank_shm_t* shm, uint64_t req_ptr);
void gridlock_pmpi_on_finalize_rma_locked(gridlock_pmpi_rank_shm_t* shm);
void gridlock_pmpi_complete_request_ptr(uint64_t req_ptr);
void gridlock_pmpi_replay_init(void);
void gridlock_pmpi_replay_finalize(void);
int gridlock_pmpi_replay_is_active(void);
void gridlock_pmpi_replay_before_recv(int* io_source, int* io_tag, int is_nonblocking);
void gridlock_pmpi_replay_after_recv(int orig_source, int orig_tag, const MPI_Status* status,
                                     int is_nonblocking);
int gridlock_pmpi_replay_test(MPI_Request* request, int* flag, MPI_Status* status);

#endif /* GRIDLOCK_PMPI_INTERNAL_H */
