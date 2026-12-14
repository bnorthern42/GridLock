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
#define GRIDLOCK_PMPI_SHM_MAGIC       0x474C5051u /* "GLPQ" */
/// @brief Wire-format schema version checked by `MpiQueueAnalyzer` and `MpiCommunicatorRegistry` before reading.
#define GRIDLOCK_PMPI_SHM_VERSION     2u
/// @brief Fixed slot table capacity per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_SLOTS       256u
/// @brief Maximum tracked live MPI communicators per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_COMMS       32u
/// @brief Single-host maximum `MPI_COMM_WORLD` rank capacity tracked in sub-communicator translation tables.
#define GRIDLOCK_PMPI_MAX_WORLD_RANKS 256u
/// @brief Maximum Cartesian grid dimensions stored for 1D/2D/3D topology overlays.
#define GRIDLOCK_PMPI_MAX_CART_DIMS   3u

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

/// @brief Intercepted MPI communicator creation category stored in `gridlock_pmpi_comm_entry_t::op_kind`.
typedef enum GridlockPmpiCommOp {
  GRIDLOCK_PMPI_COMM_WORLD      = 0,
  GRIDLOCK_PMPI_COMM_SPLIT      = 1,
  GRIDLOCK_PMPI_COMM_SPLIT_TYPE = 2,
  GRIDLOCK_PMPI_COMM_CREATE     = 3,
  GRIDLOCK_PMPI_COMM_CREATE_GRP = 4,
  GRIDLOCK_PMPI_COMM_DUP        = 5,
  GRIDLOCK_PMPI_COMM_CART       = 6
} GridlockPmpiCommOp;

/// @brief Fixed-size record describing one live MPI communicator and its `MPI_COMM_WORLD` rank mapping + Cartesian metadata.
typedef struct gridlock_pmpi_comm_entry_t {
  /// @brief `1` while live, `0` when empty or released via `MPI_Comm_free`.
  uint32_t active;
  /// @brief Creation primitive (`GridlockPmpiCommOp`).
  uint32_t op_kind;
  /// @brief Rank-local opaque `MPI_Comm` handle encoded as `uint64_t`.
  uint64_t comm_handle;
  /// @brief Parent communicator handle encoded as `uint64_t` (`0` for `MPI_COMM_WORLD`).
  uint64_t parent_handle;
  /// @brief Calling rank's local zero-based rank inside this communicator.
  int32_t  local_rank;
  /// @brief Number of member ranks in this communicator (clamped to `GRIDLOCK_PMPI_MAX_WORLD_RANKS`).
  int32_t  comm_size;
  /// @brief Split color or `split_type` argument (`-1` when not applicable).
  int32_t  color;
  /// @brief Split key argument (`0` when not applicable).
  int32_t  key;
  /// @brief Cartesian topology dimensionality (`0` for non-Cartesian, `1..3` for `MPI_Cart_create`).
  int32_t  cart_ndims;
  /// @brief Cartesian dimension extents (`dims[0..cart_ndims-1]`).
  int32_t  cart_dims[GRIDLOCK_PMPI_MAX_CART_DIMS];
  /// @brief Cartesian axis periodicity flags (`periods[0..cart_ndims-1]`).
  int32_t  cart_periods[GRIDLOCK_PMPI_MAX_CART_DIMS];
  /// @brief Calling rank's Cartesian coordinates (`coords[0..cart_ndims-1]`).
  int32_t  cart_coords[GRIDLOCK_PMPI_MAX_CART_DIMS];
  /// @brief Explicit padding maintaining 8-byte alignment.
  int32_t  reserved0;
  /// @brief Mapping from sub-communicator rank `i` (`0..comm_size-1`) to `MPI_COMM_WORLD` rank (`0..255`).
  int32_t  world_ranks[GRIDLOCK_PMPI_MAX_WORLD_RANKS];
  /// @brief Null-terminated display label for this communicator.
  char     label_utf8[48];
} gridlock_pmpi_comm_entry_t;

/// @brief Per-rank POSIX shared-memory header, request table, and communicator registry mapped at `/dev/shm/<prefix>_r<rank>`.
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
  /// @brief High-water populated communicator count (`<= GRIDLOCK_PMPI_MAX_COMMS`).
  uint32_t comm_count;   /* High-water communicator slot index <= GRIDLOCK_PMPI_MAX_COMMS */
  /// @brief Fixed-capacity table of tracked MPI operations and requests.
  gridlock_pmpi_slot_t entries[GRIDLOCK_PMPI_MAX_SLOTS];
  /// @brief Fixed-capacity table of tracked live MPI communicators and Cartesian topologies.
  gridlock_pmpi_comm_entry_t comms[GRIDLOCK_PMPI_MAX_COMMS];
} gridlock_pmpi_rank_shm_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PMPI_SHM_H */
