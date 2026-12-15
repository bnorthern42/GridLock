/// @file GridlockPmpiReplay.h
/// @brief Pure-C99 binary trace format for deterministic MPI wildcard message record & replay
///        (`.gridlock/mpi_replay_rank_<r>.bin`), shared between `libgridlock_pmpi.so` and `MpiDeterministicReplay`.

#ifndef GRIDLOCK_PMPI_REPLAY_H
#define GRIDLOCK_PMPI_REPLAY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief ASCII magic `"RPLY"` validating a GridLock MPI deterministic replay trace file.
#define GRIDLOCK_MPI_REPLAY_MAGIC   0x52504C59u /* "RPLY" */
/// @brief Binary replay trace schema version.
#define GRIDLOCK_MPI_REPLAY_VERSION 1u
/// @brief Maximum events loaded/recorded per rank in single-host replay traces.
#define GRIDLOCK_MPI_REPLAY_MAX_EVENTS 65536u

/// @brief Intercepted non-deterministic MPI operation category stored in replay traces.
typedef enum GridlockMpiReplayOpKind {
  GRIDLOCK_MPI_REPLAY_OP_RECV     = 1,
  GRIDLOCK_MPI_REPLAY_OP_IRECV    = 2,
  GRIDLOCK_MPI_REPLAY_OP_TEST     = 3,
  GRIDLOCK_MPI_REPLAY_OP_WAITANY  = 4,
  GRIDLOCK_MPI_REPLAY_OP_WAITSOME = 5
} GridlockMpiReplayOpKind;

/// @brief Bitmask flags for `gridlock_mpi_replay_event_t::flags`.
enum GridlockMpiReplayEventFlags {
  GRIDLOCK_MPI_REPLAY_FLAG_ANY_SOURCE     = 1u << 0,
  GRIDLOCK_MPI_REPLAY_FLAG_ANY_TAG        = 1u << 1,
  GRIDLOCK_MPI_REPLAY_FLAG_TEST_COMPLETED = 1u << 2
};

/// @brief Fixed 24-byte header at offset 0 of `.gridlock/mpi_replay_rank_<r>.bin`.
typedef struct gridlock_mpi_replay_header_t {
  uint32_t magic;
  uint32_t version;
  int32_t  rank;
  int32_t  world_size;
  uint32_t event_count;
  uint32_t reserved0;
} gridlock_mpi_replay_header_t;

/// @brief Fixed 32-byte record describing one resolved wildcard or completion outcome.
typedef struct gridlock_mpi_replay_event_t {
  uint32_t seq;
  uint32_t op_kind;         /* GridlockMpiReplayOpKind */
  int32_t  source_rank;     /* Resolved MPI_SOURCE, or -1 */
  int32_t  tag;             /* Resolved MPI_TAG, or -1 */
  int32_t  completed_index; /* Waitany/Waitsome index, Test flag (0/1), or -1 */
  int32_t  batch_count;     /* Waitsome outcount, 1 for single-event ops */
  uint32_t flags;           /* GridlockMpiReplayEventFlags */
  uint32_t reserved0;
} gridlock_mpi_replay_event_t;

#if defined(__LP64__)
#if defined(__cplusplus)
static_assert(sizeof(gridlock_mpi_replay_header_t) == 24u, "gridlock_mpi_replay_header_t LP64 layout");
static_assert(sizeof(gridlock_mpi_replay_event_t) == 32u, "gridlock_mpi_replay_event_t LP64 layout");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(gridlock_mpi_replay_header_t) == 24u, "gridlock_mpi_replay_header_t LP64 layout");
_Static_assert(sizeof(gridlock_mpi_replay_event_t) == 32u, "gridlock_mpi_replay_event_t LP64 layout");
#endif
#endif

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PMPI_REPLAY_H */
