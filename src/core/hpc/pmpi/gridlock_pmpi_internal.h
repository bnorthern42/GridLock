/**
 * @file gridlock_pmpi_internal.h
 * @brief Internal shared helpers between `gridlock_pmpi.c` and `gridlock_pmpi_types.c`.
 */

#ifndef GRIDLOCK_PMPI_INTERNAL_H
#define GRIDLOCK_PMPI_INTERNAL_H

#include "core/hpc/pmpi/GridlockPmpiShm.h"

#include <mpi.h>
#include <stddef.h>
#include <stdint.h>

extern gridlock_pmpi_rank_shm_t* g_gridlock_pmpi_shm;
extern int g_gridlock_pmpi_rank;

void gridlock_pmpi_init_shm_once(void);
void gridlock_pmpi_copy_cstr(char* dst, size_t cap, const char* src);
void gridlock_pmpi_format_comm_label(MPI_Comm comm, char* out, size_t cap);
void gridlock_pmpi_capture_caller_info(void* ret_addr, uint64_t* out_pc, uint64_t* out_elf_off,
                                       char* out_func, size_t func_cap,
                                       char* out_mod, size_t mod_cap);
uint64_t gridlock_pmpi_compute_payload_bytes(int count, MPI_Datatype datatype);
uint32_t gridlock_pmpi_format_dtype_signature(MPI_Datatype dt, char* out_sig, size_t cap);
uint32_t gridlock_pmpi_compute_preview_copy_len(const void* buf, int count, MPI_Datatype datatype);

#endif /* GRIDLOCK_PMPI_INTERNAL_H */
