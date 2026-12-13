/// @file GridlockPmpiShm.h
/// @brief Pure-C99 POSIX shared-memory wire layout shared between the `LD_PRELOAD` `libgridlock_pmpi.so` interposer and GridLock's `MpiQueueAnalyzer`.
/// @par Seqlock Protocol & ABI Invariant
/// Each MPI rank maps `/dev/shm/<prefix>_r<rank>` to one `gridlock_pmpi_rank_shm_t` page. Writers
/// use a seqlock-style counter (`seq`: odd while mutating, even when consistent) so
/// `MpiQueueAnalyzer` can snapshot live MPI point-to-point queues and `MPI_Request` tables without
/// stopping the target rank. Binary layout is shared across separate C and C++ binaries and must
/// remain POD and unchanged for a given `GRIDLOCK_PMPI_SHM_VERSION`.

#ifndef GRIDLOCK_PMPI_SHM_H
#define GRIDLOCK_PMPI_SHM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief ASCII magic `"GLPQ"` validating a GridLock PMPI shared-memory segment.
#define GRIDLOCK_PMPI_SHM_MAGIC   0x474C5051u /* "GLPQ" */
/// @brief Wire-format schema version checked by `MpiQueueAnalyzer` before reading.
#define GRIDLOCK_PMPI_SHM_VERSION 1u
/// @brief Fixed slot table capacity per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_SLOTS   256u

/// @brief Lifecycle state of a tracked PMPI point-to-point or request slot.
typedef enum GridlockPmpiSlotState {
  GRIDLOCK_PMPI_SLOT_EMPTY             = 0,
  GRIDLOCK_PMPI_SLOT_ACTIVE            = 1,
  GRIDLOCK_PMPI_SLOT_COMPLETED         = 2,
  GRIDLOCK_PMPI_SLOT_OVERWRITTEN       = 3,
  GRIDLOCK_PMPI_SLOT_ORPHANED_FINALIZE = 4
} GridlockPmpiSlotState;

/// @brief Intercepted MPI point-to-point operation kind stored in `op_kind`.
typedef enum GridlockPmpiOpKind {
  GRIDLOCK_PMPI_OP_ISEND = 1,
  GRIDLOCK_PMPI_OP_IRECV = 2,
  GRIDLOCK_PMPI_OP_SEND  = 3,
  GRIDLOCK_PMPI_OP_RECV  = 4
} GridlockPmpiOpKind;

/// @brief Fixed-size record describing one intercepted MPI send, receive, or non-blocking `MPI_Request` inside a rank's shared-memory table.
typedef struct gridlock_pmpi_slot_t {
  /// @brief Lifecycle state (`GridlockPmpiSlotState`).
  uint32_t state;        /* GridlockPmpiSlotState */
  /// @brief Operation category (`GridlockPmpiOpKind`).
  uint32_t op_kind;      /* GridlockPmpiOpKind */
  /// @brief Local zero-based MPI rank owning this slot.
  int32_t  rank;         /* Local rank */
  /// @brief Partner rank (destination for send, source for receive; `< 0` for wildcard).
  int32_t  peer;         /* Dest for SEND/ISEND, Source for RECV/IRECV */
  /// @brief MPI message tag (`< 0` for `MPI_ANY_TAG`).
  int32_t  tag;          /* MPI message tag */
  /// @brief Reserved explicit padding keeping 8-byte alignment for `bytes`.
  int32_t  reserved0;
  /// @brief Payload byte length (`count * sizeof(datatype)`).
  uint64_t bytes;        /* count * sizeof(datatype) */
  /// @brief Target virtual address of the `MPI_Request` object (`0` for blocking calls).
  uint64_t request_ptr;  /* Address of MPI_Request variable (0 for blocking Send/Recv) */
  /// @brief Runtime return address (`__builtin_return_address(0) - 1`).
  uint64_t caller_pc;    /* Runtime return address - 1 */
  /// @brief PIE-safe caller offset relative to `dladdr`'s `dli_fbase` for DWARF lookup.
  uint64_t elf_offset;   /* Caller offset relative to dli_fbase (PIE-safe VMA) */
  /// @brief Null-terminated communicator name.
  char     comm_utf8[32];
  /// @brief Null-terminated caller symbol name resolved via `dladdr`, if available.
  char     func_utf8[64];
  /// @brief Null-terminated ELF binary or shared-object path containing `caller_pc`.
  char     module_utf8[192];
} gridlock_pmpi_slot_t;

/// @brief Per-rank POSIX shared-memory header and slot table mapped at `/dev/shm/<prefix>_r<rank>`.
typedef struct gridlock_pmpi_rank_shm_t {
  /// @brief Must equal `GRIDLOCK_PMPI_SHM_MAGIC`.
  uint32_t magic;
  /// @brief Must equal `GRIDLOCK_PMPI_SHM_VERSION`.
  uint32_t version;
  /// @brief PID of the GridLock host process that owns the session prefix.
  int32_t  host_pid;
  /// @brief OS PID of the instrumented MPI rank writing this segment.
  int32_t  rank_pid;
  /// @brief Zero-based `MPI_COMM_WORLD` rank index.
  int32_t  rank;
  /// @brief Total `MPI_COMM_WORLD` communicator size.
  int32_t  world_size;
  /// @brief Non-zero once this rank has entered `MPI_Finalize`.
  uint32_t in_finalize;
  /// @brief Seqlock generation counter incremented before and after writes (even = consistent snapshot).
  uint32_t seq;          /* Incremented on updates (even = stable) */
  /// @brief High-water populated slot count (`<= GRIDLOCK_PMPI_MAX_SLOTS`).
  uint32_t slot_count;   /* High-water slot index <= GRIDLOCK_PMPI_MAX_SLOTS */
  /// @brief Reserved explicit padding keeping 8-byte alignment for `entries`.
  uint32_t reserved1;
  /// @brief Fixed-capacity table of tracked MPI operations and requests.
  gridlock_pmpi_slot_t entries[GRIDLOCK_PMPI_MAX_SLOTS];
} gridlock_pmpi_rank_shm_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PMPI_SHM_H */
