/**
 * @file GridlockPmpiShm.h
 * @brief Pure-C99 POSIX shared-memory wire layout between `libgridlock_pmpi.so` and `MpiQueueAnalyzer`.
 */

#ifndef GRIDLOCK_PMPI_SHM_H
#define GRIDLOCK_PMPI_SHM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GRIDLOCK_PMPI_SHM_MAGIC   0x474C5051u /* "GLPQ" */
#define GRIDLOCK_PMPI_SHM_VERSION 1u
#define GRIDLOCK_PMPI_MAX_SLOTS   256u

typedef enum GridlockPmpiSlotState {
  GRIDLOCK_PMPI_SLOT_EMPTY             = 0,
  GRIDLOCK_PMPI_SLOT_ACTIVE            = 1,
  GRIDLOCK_PMPI_SLOT_COMPLETED         = 2,
  GRIDLOCK_PMPI_SLOT_OVERWRITTEN       = 3,
  GRIDLOCK_PMPI_SLOT_ORPHANED_FINALIZE = 4
} GridlockPmpiSlotState;

typedef enum GridlockPmpiOpKind {
  GRIDLOCK_PMPI_OP_ISEND = 1,
  GRIDLOCK_PMPI_OP_IRECV = 2,
  GRIDLOCK_PMPI_OP_SEND  = 3,
  GRIDLOCK_PMPI_OP_RECV  = 4
} GridlockPmpiOpKind;

typedef struct gridlock_pmpi_slot_t {
  uint32_t state;        /* GridlockPmpiSlotState */
  uint32_t op_kind;      /* GridlockPmpiOpKind */
  int32_t  rank;         /* Local rank */
  int32_t  peer;         /* Dest for SEND/ISEND, Source for RECV/IRECV */
  int32_t  tag;          /* MPI message tag */
  int32_t  reserved0;
  uint64_t bytes;        /* count * sizeof(datatype) */
  uint64_t request_ptr;  /* Address of MPI_Request variable (0 for blocking Send/Recv) */
  uint64_t caller_pc;    /* Runtime return address - 1 */
  uint64_t elf_offset;   /* Caller offset relative to dli_fbase (PIE-safe VMA) */
  char     comm_utf8[32];
  char     func_utf8[64];
  char     module_utf8[192];
} gridlock_pmpi_slot_t;

typedef struct gridlock_pmpi_rank_shm_t {
  uint32_t magic;
  uint32_t version;
  int32_t  host_pid;
  int32_t  rank_pid;
  int32_t  rank;
  int32_t  world_size;
  uint32_t in_finalize;
  uint32_t seq;          /* Incremented on updates (even = stable) */
  uint32_t slot_count;   /* High-water slot index <= GRIDLOCK_PMPI_MAX_SLOTS */
  uint32_t reserved1;
  gridlock_pmpi_slot_t entries[GRIDLOCK_PMPI_MAX_SLOTS];
} gridlock_pmpi_rank_shm_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PMPI_SHM_H */
