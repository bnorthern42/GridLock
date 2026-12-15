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

#if defined(__cplusplus)
#define GRIDLOCK_SHM_ALIGNAS(n) alignas(n)
#define GRIDLOCK_SHM_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define GRIDLOCK_SHM_ALIGNAS(n) _Alignas(n)
#define GRIDLOCK_SHM_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
#define GRIDLOCK_SHM_ALIGNAS(n) __attribute__((aligned(n)))
#define GRIDLOCK_SHM_STATIC_ASSERT(cond, msg) typedef char gridlock_static_assert_line_##__LINE__[(cond) ? 1 : -1]
#endif

/// @brief ASCII magic `"GLPQ"` validating a GridLock PMPI shared-memory segment.
#define GRIDLOCK_PMPI_SHM_MAGIC       0x474C5051u /* "GLPQ" */
/// @brief Wire-format schema version checked by `MpiQueueAnalyzer`, `MpiCommunicatorRegistry`, `MpiDatatypeRegistry`, and `MpiRmaTracker`.
#define GRIDLOCK_PMPI_SHM_VERSION     5u
/// @brief Fixed slot table capacity per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_SLOTS       256u
/// @brief Maximum tracked live MPI communicators per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_COMMS       32u
/// @brief Maximum tracked derived MPI datatypes per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_DTYPES      32u
/// @brief Maximum tracked collective calls per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_COLLECTIVES 32u
/// @brief Maximum tracked MPI-3 RMA windows per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_WINDOWS     16u
/// @brief Maximum tracked MPI-3 RMA operations per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_RMA_OPS     64u
/// @brief Maximum tracked persistent & MPI-4 partitioned requests per rank shared-memory segment.
#define GRIDLOCK_PMPI_MAX_PERSIST_REQ 32u
/// @brief Maximum leading payload bytes captured per point-to-point message for element decoding.
#define GRIDLOCK_PMPI_PREVIEW_BYTES   64u
/// @brief Maximum struct/indexed field entries stored per derived datatype record.
#define GRIDLOCK_PMPI_MAX_TYPE_FIELDS 8u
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
  /// @brief Opaque `MPI_Datatype` handle encoded as `uint64_t`.
  uint64_t datatype_handle;
  /// @brief Element count argument passed to `MPI_Send`/`MPI_Recv`/`MPI_Isend`/`MPI_Irecv`.
  int32_t  elem_count;
  /// @brief Valid leading payload preview byte length (`<= GRIDLOCK_PMPI_PREVIEW_BYTES`).
  uint32_t preview_len;
  /// @brief Canonical flattened datatype signature (e.g. `"f64"`, `"i32"`, `"struct{i32,f64}"`).
  char     datatype_sig_utf8[48];
  /// @brief Leading payload bytes captured from the message buffer for element decoding.
  uint8_t  preview_bytes[GRIDLOCK_PMPI_PREVIEW_BYTES];
} gridlock_pmpi_slot_t;

/// @brief Derived `MPI_Datatype` constructor category.
typedef enum GridlockPmpiDtypeKind {
  GRIDLOCK_PMPI_DTYPE_PREDEFINED = 0,
  GRIDLOCK_PMPI_DTYPE_CONTIGUOUS = 1,
  GRIDLOCK_PMPI_DTYPE_VECTOR     = 2,
  GRIDLOCK_PMPI_DTYPE_INDEXED    = 3,
  GRIDLOCK_PMPI_DTYPE_STRUCT     = 4,
  GRIDLOCK_PMPI_DTYPE_SUBARRAY   = 5
} GridlockPmpiDtypeKind;

/// @brief Primitive scalar tag used for binary payload decoding of leading message elements.
typedef enum GridlockPmpiScalarKind {
  GRIDLOCK_PMPI_SCALAR_UNKNOWN = 0,
  GRIDLOCK_PMPI_SCALAR_I8      = 1,
  GRIDLOCK_PMPI_SCALAR_U8      = 2,
  GRIDLOCK_PMPI_SCALAR_I16     = 3,
  GRIDLOCK_PMPI_SCALAR_U16     = 4,
  GRIDLOCK_PMPI_SCALAR_I32     = 5,
  GRIDLOCK_PMPI_SCALAR_U32     = 6,
  GRIDLOCK_PMPI_SCALAR_I64     = 7,
  GRIDLOCK_PMPI_SCALAR_U64     = 8,
  GRIDLOCK_PMPI_SCALAR_F32     = 9,
  GRIDLOCK_PMPI_SCALAR_F64     = 10
} GridlockPmpiScalarKind;

/// @brief Fixed-size record describing one derived `MPI_Datatype` registered via PMPI.
typedef struct gridlock_pmpi_dtype_entry_t {
  uint32_t active;
  uint32_t kind;        /* GridlockPmpiDtypeKind */
  uint32_t committed;
  uint32_t base_scalar; /* GridlockPmpiScalarKind */
  uint64_t dtype_handle;
  uint64_t type_size;
  uint64_t extent;
  int32_t  elem_count;
  uint32_t field_count;
  uint64_t field_offsets[GRIDLOCK_PMPI_MAX_TYPE_FIELDS];
  uint32_t field_scalars[GRIDLOCK_PMPI_MAX_TYPE_FIELDS];
  int32_t  field_counts[GRIDLOCK_PMPI_MAX_TYPE_FIELDS];
  char     sig_utf8[48];
  char     name_utf8[48];
} gridlock_pmpi_dtype_entry_t;

/// @brief Fixed-size record describing one intercepted blocking or non-blocking MPI collective call.
typedef struct gridlock_pmpi_coll_entry_t {
  uint32_t active;
  uint32_t is_nonblocking;
  uint32_t seq_order;        /* Monotonic per-rank collective order */
  uint32_t in_place_flags;   /* Bit 0: MPI_IN_PLACE used; Bit 1: sendbuf==recvbuf aliasing; Bit 2: invalid IN_PLACE */
  int32_t  rank;
  int32_t  root;             /* Root rank for rooted collectives, -1 otherwise */
  int32_t  elem_count;
  int32_t  reserved0;
  uint64_t request_ptr;      /* Non-zero for MPI_Ibcast / MPI_Iallreduce */
  uint64_t enter_ns;         /* CLOCK_MONOTONIC timestamp for skew/late-rank detection */
  uint64_t caller_pc;
  uint64_t elf_offset;
  char     primitive_utf8[32];
  char     comm_utf8[32];
  char     op_utf8[24];
  char     dtype_sig_utf8[48];
  char     func_utf8[64];
  char     module_utf8[192];
} gridlock_pmpi_coll_entry_t;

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
  /// @brief Mapping from sub-communicator rank `i` (`0..comm_size-1`) to `MPI_COMM_WORLD` rank (`0..255`).
  int32_t  world_ranks[GRIDLOCK_PMPI_MAX_WORLD_RANKS];
  /// @brief Null-terminated display label for this communicator.
  char     label_utf8[48];
} gridlock_pmpi_comm_entry_t;

/// @brief Intercepted MPI-3 RMA window creation category.
typedef enum GridlockPmpiWinCreateKind {
  GRIDLOCK_PMPI_WIN_CREATE          = 1,
  GRIDLOCK_PMPI_WIN_ALLOCATE        = 2,
  GRIDLOCK_PMPI_WIN_ALLOCATE_SHARED = 3
} GridlockPmpiWinCreateKind;

/// @brief Active MPI-3 RMA synchronization epoch category on a window.
typedef enum GridlockPmpiRmaEpochKind {
  GRIDLOCK_PMPI_RMA_EPOCH_NONE          = 0,
  GRIDLOCK_PMPI_RMA_EPOCH_FENCE         = 1,
  GRIDLOCK_PMPI_RMA_EPOCH_PSCW_ACCESS   = 2,
  GRIDLOCK_PMPI_RMA_EPOCH_PSCW_EXPOSURE = 3,
  GRIDLOCK_PMPI_RMA_EPOCH_LOCK          = 4,
  GRIDLOCK_PMPI_RMA_EPOCH_LOCK_ALL      = 5
} GridlockPmpiRmaEpochKind;

/// @brief Intercepted MPI-3 RMA data-transfer operation category.
typedef enum GridlockPmpiRmaOpKind {
  GRIDLOCK_PMPI_RMA_OP_PUT              = 1,
  GRIDLOCK_PMPI_RMA_OP_GET              = 2,
  GRIDLOCK_PMPI_RMA_OP_ACCUMULATE       = 3,
  GRIDLOCK_PMPI_RMA_OP_COMPARE_AND_SWAP = 4
} GridlockPmpiRmaOpKind;

/// @brief Bitmask flags for `gridlock_pmpi_win_entry_t::flags`.
enum GridlockPmpiWinFlags {
  GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH       = 1u << 0,
  GRIDLOCK_PMPI_WIN_FLAG_EXPOSURE_EPOCH     = 1u << 1,
  GRIDLOCK_PMPI_WIN_FLAG_LOCK_EXCLUSIVE     = 1u << 2,
  GRIDLOCK_PMPI_WIN_FLAG_UNFLUSHED_OPS      = 1u << 3,
  GRIDLOCK_PMPI_WIN_FLAG_FREED_IN_EPOCH     = 1u << 4,
  GRIDLOCK_PMPI_WIN_FLAG_LEAKED_AT_FINALIZE = 1u << 5
};

/// @brief Bitmask flags for `gridlock_pmpi_rma_op_t::flags`.
enum GridlockPmpiRmaOpFlags {
  GRIDLOCK_PMPI_RMA_OP_FLAG_OUT_OF_EPOCH = 1u << 0,
  GRIDLOCK_PMPI_RMA_OP_FLAG_FLUSHED      = 1u << 1
};

/// @brief Fixed-size record describing one MPI-3 RMA window and its current epoch state.
typedef struct gridlock_pmpi_win_entry_t {
  uint32_t active;           /* 0 = empty, 1 = live, 2 = freed */
  uint32_t create_kind;      /* GridlockPmpiWinCreateKind */
  uint32_t epoch_kind;       /* GridlockPmpiRmaEpochKind */
  uint32_t flags;            /* GridlockPmpiWinFlags */
  uint32_t epoch_seq;        /* Monotonic per-window epoch counter */
  int32_t  lock_target_rank; /* Target rank for MPI_Win_lock, -1 otherwise */
  uint64_t win_handle;
  uint64_t base_addr;
  uint64_t size_bytes;
  int32_t  disp_unit;
  int32_t  unflushed_count;
  char     comm_utf8[32];
  char     label_utf8[48];
} gridlock_pmpi_win_entry_t;

/// @brief Fixed-size record describing one intercepted MPI-3 RMA operation (`Put`/`Get`/`Accumulate`/`CAS`).
typedef struct gridlock_pmpi_rma_op_t {
  uint32_t active;
  uint32_t op_kind;       /* GridlockPmpiRmaOpKind */
  uint32_t epoch_kind;    /* GridlockPmpiRmaEpochKind active on origin at call time */
  uint32_t epoch_seq;     /* Window epoch_seq at call time */
  uint32_t flags;         /* GridlockPmpiRmaOpFlags */
  int32_t  origin_rank;
  int32_t  target_rank;
  int32_t  reserved0;
  uint64_t win_handle;
  uint64_t target_disp_bytes;
  uint64_t bytes;
  uint64_t timestamp_ns;
  uint64_t caller_pc;
  uint64_t elf_offset;
  char     win_label_utf8[48];
  char     func_utf8[64];
  char     module_utf8[192];
} gridlock_pmpi_rma_op_t;

/// @brief Category of a tracked persistent or MPI-4 partitioned request.
typedef enum GridlockPmpiPersistKind {
  GRIDLOCK_PMPI_PERSIST_SEND  = 1,
  GRIDLOCK_PMPI_PERSIST_RECV  = 2,
  GRIDLOCK_PMPI_PERSIST_PSEND = 3,
  GRIDLOCK_PMPI_PERSIST_PRECV = 4
} GridlockPmpiPersistKind;

/// @brief Lifecycle state of a tracked persistent or MPI-4 partitioned request.
typedef enum GridlockPmpiPersistState {
  GRIDLOCK_PMPI_PERSIST_STATE_EMPTY    = 0,
  GRIDLOCK_PMPI_PERSIST_STATE_INACTIVE = 1,
  GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE   = 2,
  GRIDLOCK_PMPI_PERSIST_STATE_FREED    = 3
} GridlockPmpiPersistState;

/// @brief Bitmask flags for `gridlock_pmpi_persist_req_t::flags`.
enum GridlockPmpiPersistFlags {
  GRIDLOCK_PMPI_PERSIST_FLAG_DOUBLE_START     = 1u << 0,
  GRIDLOCK_PMPI_PERSIST_FLAG_UNFREED_FINALIZE = 1u << 1,
  GRIDLOCK_PMPI_PERSIST_FLAG_PREADY_RANGE     = 1u << 2,
  GRIDLOCK_PMPI_PERSIST_FLAG_PREADY_DUP       = 1u << 3,
  GRIDLOCK_PMPI_PERSIST_FLAG_FREED_ACTIVE     = 1u << 4
};

/// @brief Fixed-size record describing one persistent (`MPI_Send_init`/`Recv_init`) or MPI-4 partitioned (`MPI_Psend_init`/`Precv_init`) request.
typedef struct gridlock_pmpi_persist_req_t {
  uint32_t state;       /* GridlockPmpiPersistState */
  uint32_t kind;        /* GridlockPmpiPersistKind */
  uint32_t flags;       /* GridlockPmpiPersistFlags */
  uint32_t start_count;
  int32_t  rank;
  int32_t  peer;
  int32_t  tag;
  int32_t  partitions;     /* 0 for classic persistent, >= 1 for MPI-4 partitioned */
  int32_t  pready_count;
  int32_t  parrived_count;
  uint64_t request_ptr;
  uint64_t bytes;
  uint64_t pready_mask;    /* Tracks partitions 0..63 marked ready in active cycle */
  uint64_t caller_pc;
  uint64_t elf_offset;
  char     comm_utf8[32];
  char     func_utf8[64];
  char     module_utf8[192];
} gridlock_pmpi_persist_req_t;

/// @brief Per-rank POSIX shared-memory header, request table, communicator registry, and RMA/persistent tables mapped at `/dev/shm/<prefix>_r<rank>`.
/// @par Cache-Line Isolation (v5)
/// The header occupies three dedicated 64-byte cache lines so the hot atomic seqlock counter (`seq`)
/// never false-shares with read-mostly rank identity (CL 0) or mutable high-water counters (CL 2).
typedef struct gridlock_pmpi_rank_shm_t {
  /* Cache Line 0 (@0..63): read-mostly rank identity */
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
  /// @brief Explicit padding filling Cache Line 0 to 64 bytes.
  uint32_t _pad_cl0[10];

  /* Cache Line 1 (@64..127): hot atomic seqlock generation counter */
  /// @brief Seqlock generation counter incremented before and after writes (even = consistent snapshot).
  GRIDLOCK_SHM_ALIGNAS(64) uint32_t seq; /* Incremented on updates (even = stable) */
  /// @brief Explicit padding filling Cache Line 1 to 64 bytes.
  uint32_t _pad_cl1[15];

  /* Cache Line 2 (@128..191): mutable finalize flag and high-water table counts */
  /// @brief Non-zero once this rank has entered `MPI_Finalize`.
  GRIDLOCK_SHM_ALIGNAS(64) uint32_t in_finalize;
  /// @brief High-water populated slot count (`<= GRIDLOCK_PMPI_MAX_SLOTS`).
  uint32_t slot_count;   /* High-water slot index <= GRIDLOCK_PMPI_MAX_SLOTS */
  /// @brief High-water populated communicator count (`<= GRIDLOCK_PMPI_MAX_COMMS`).
  uint32_t comm_count;   /* High-water communicator slot index <= GRIDLOCK_PMPI_MAX_COMMS */
  /// @brief High-water populated derived datatype count (`<= GRIDLOCK_PMPI_MAX_DTYPES`).
  uint32_t dtype_count;
  /// @brief High-water populated collective call count (`<= GRIDLOCK_PMPI_MAX_COLLECTIVES`).
  uint32_t coll_count;
  /// @brief High-water populated MPI-3 RMA window count (`<= GRIDLOCK_PMPI_MAX_WINDOWS`).
  uint32_t win_count;
  /// @brief High-water populated MPI-3 RMA operation count (`<= GRIDLOCK_PMPI_MAX_RMA_OPS`).
  uint32_t rma_op_count;
  /// @brief High-water populated persistent/partitioned request count (`<= GRIDLOCK_PMPI_MAX_PERSIST_REQ`).
  uint32_t persist_req_count;
  /// @brief Explicit padding filling Cache Line 2 to 64 bytes.
  uint32_t _pad_cl2[8];

  /* Fixed-capacity tables starting at @192 (3 x 64 B) */
  /// @brief Fixed-capacity table of tracked MPI operations and requests.
  gridlock_pmpi_slot_t entries[GRIDLOCK_PMPI_MAX_SLOTS];
  /// @brief Fixed-capacity table of tracked live MPI communicators and Cartesian topologies.
  gridlock_pmpi_comm_entry_t comms[GRIDLOCK_PMPI_MAX_COMMS];
  /// @brief Fixed-capacity table of tracked derived `MPI_Datatype` definitions.
  gridlock_pmpi_dtype_entry_t dtypes[GRIDLOCK_PMPI_MAX_DTYPES];
  /// @brief Fixed-capacity table of tracked collective calls for semantic & skew validation.
  gridlock_pmpi_coll_entry_t collectives[GRIDLOCK_PMPI_MAX_COLLECTIVES];
  /// @brief Fixed-capacity table of tracked MPI-3 RMA windows and epoch states.
  gridlock_pmpi_win_entry_t windows[GRIDLOCK_PMPI_MAX_WINDOWS];
  /// @brief Fixed-capacity table of tracked MPI-3 RMA operations.
  gridlock_pmpi_rma_op_t rma_ops[GRIDLOCK_PMPI_MAX_RMA_OPS];
  /// @brief Fixed-capacity table of tracked persistent & MPI-4 partitioned requests.
  gridlock_pmpi_persist_req_t persist_reqs[GRIDLOCK_PMPI_MAX_PERSIST_REQ];
} gridlock_pmpi_rank_shm_t;

#if defined(__LP64__)
GRIDLOCK_SHM_STATIC_ASSERT(sizeof(gridlock_pmpi_slot_t) == 472u, "gridlock_pmpi_slot_t LP64 layout");
GRIDLOCK_SHM_STATIC_ASSERT(sizeof(gridlock_pmpi_dtype_entry_t) == 272u, "gridlock_pmpi_dtype_entry_t LP64 layout");
GRIDLOCK_SHM_STATIC_ASSERT(sizeof(gridlock_pmpi_coll_entry_t) == 456u, "gridlock_pmpi_coll_entry_t LP64 layout");
GRIDLOCK_SHM_STATIC_ASSERT(sizeof(gridlock_pmpi_comm_entry_t) == 1152u, "gridlock_pmpi_comm_entry_t LP64 layout");
GRIDLOCK_SHM_STATIC_ASSERT(offsetof(gridlock_pmpi_comm_entry_t, world_ranks) == 80u, "comm_entry world_ranks offset");
GRIDLOCK_SHM_STATIC_ASSERT(sizeof(gridlock_pmpi_win_entry_t) == 136u, "gridlock_pmpi_win_entry_t LP64 layout");
GRIDLOCK_SHM_STATIC_ASSERT(sizeof(gridlock_pmpi_rma_op_t) == 384u, "gridlock_pmpi_rma_op_t LP64 layout");
GRIDLOCK_SHM_STATIC_ASSERT(sizeof(gridlock_pmpi_persist_req_t) == 368u, "gridlock_pmpi_persist_req_t LP64 layout");
GRIDLOCK_SHM_STATIC_ASSERT(offsetof(gridlock_pmpi_rank_shm_t, seq) == 64u, "rank_shm seq CL1 offset");
GRIDLOCK_SHM_STATIC_ASSERT(offsetof(gridlock_pmpi_rank_shm_t, in_finalize) == 128u, "rank_shm counters CL2 offset");
GRIDLOCK_SHM_STATIC_ASSERT(offsetof(gridlock_pmpi_rank_shm_t, entries) == 192u, "rank_shm entries offset");
GRIDLOCK_SHM_STATIC_ASSERT(sizeof(gridlock_pmpi_rank_shm_t) == 219712u, "gridlock_pmpi_rank_shm_t LP64 layout");
#endif

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PMPI_SHM_H */
