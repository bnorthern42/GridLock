# MPI (Message Passing Interface) Reference

Comprehensive systems reference for distributed-memory programming with **MPI-3.1 / MPI-4.0** (`<mpi.h>` / `use mpi_f08`), covering rank lifecycle, communicators and Cartesian topologies, blocking and non-blocking point-to-point messaging, collective communication, derived datatypes, one-sided RMA windows, and multi-rank fault diagnosis inside GridLock.

> **Companion Reference Manuals:** [Reference Index](README.md) · [GDB](GDB.md) · [OpenMP](OpenMP.md) · [POSIX Threads](Pthreads.md) · [C++ (C++17/20/23)](CPP.md) · [C (C11/17/23)](C.md) · [Fortran (90–2018)](Fortran.md) · [x86-64 Assembly](ASM-x86_64.md) · [ARMv8-A Assembly](ASM-ARMv8.md)

---

## 1. Execution Model, Lifecycle & Thread Support Levels

An MPI job launches $P$ independent OS processes (**ranks**, numbered $0 \dots P-1$ within `MPI_COMM_WORLD`), each owning a private virtual address space. Every rank executes the same binary (SPMD) or distinct binaries (MPMD) under `mpirun`, `mpiexec`, or `srun`.

### Compilation & Launch Commands

```bash
# C / C++ / Fortran debug builds (preserve DWARF frame and local variable info)
mpicc   -g3 -O0 -fno-omit-frame-pointer solver.c   -o solver
mpicxx  -g3 -O0 -fno-omit-frame-pointer -std=c++23 solver.cpp -o solver
mpifort -g  -O0 -fcheck=bounds,do,mem   solver.f90 -o solver

# Launch 8 ranks locally (OpenMPI / MPICH) or under Slurm PMIx
mpirun -np 8 ./solver --nx 512 --steps 100
srun   -n  8 --mpi=pmix ./solver --nx 512 --steps 100
```

### Initialization, Identity, Timing & Shutdown API

| Function | Signature (C) | Semantics & Rules |
| :--- | :--- | :--- |
| `MPI_Init` | `int MPI_Init(int *argc, char ***argv)` | Initializes single-threaded MPI (`MPI_THREAD_SINGLE`). Must precede almost all MPI calls (except `MPI_Initialized`, `MPI_Finalized`, `MPI_Get_version`). |
| `MPI_Init_thread` | `int MPI_Init_thread(int *argc, char ***argv, int required, int *provided)` | Initializes hybrid MPI + OpenMP/Pthreads execution and writes the granted level to `*provided`. Always assert `provided >= required`. |
| `MPI_Query_thread` | `int MPI_Query_thread(int *provided)` | Queries the active thread support level granted at initialization. |
| `MPI_Comm_rank` | `int MPI_Comm_rank(MPI_Comm comm, int *rank)` | Writes the calling process's zero-based rank ($0 \dots \text{size}-1$) within `comm`. |
| `MPI_Comm_size` | `int MPI_Comm_size(MPI_Comm comm, int *size)` | Writes the total number of ranks participating in `comm`. |
| `MPI_Get_processor_name` | `int MPI_Get_processor_name(char *name, int *resultlen)` | Returns the physical node hostname (`MPI_MAX_PROCESSOR_NAME` buffer). |
| `MPI_Wtime` / `MPI_Wtick` | `double MPI_Wtime(void)` / `double MPI_Wtick(void)` | Monotonic wall-clock timestamp in seconds on the local node and clock resolution in seconds. |
| `MPI_Finalize` | `int MPI_Finalize(void)` | Collective teardown across all connected ranks. All pending non-blocking `MPI_Request` handles must be completed or cancelled beforehand. |
| `MPI_Abort` | `int MPI_Abort(MPI_Comm comm, int errorcode)` | Emergency non-collective termination of all processes in `comm` (prefer over `exit()`/`abort()`, which leave peer ranks hung). |

### Hybrid Thread Support Levels (`MPI_Init_thread`)

| Level Constant | Rank Ordering | Constraint on Host Threads (OpenMP / Pthreads) |
| :--- | :--- | :--- |
| `MPI_THREAD_SINGLE` | `0` | Only one thread exists in the process. |
| `MPI_THREAD_FUNNELED` | `1` | Process may be multi-threaded, but **only the main thread** (the thread that called `MPI_Init_thread`) makes MPI calls (`#pragma omp master` / `masked`). |
| `MPI_THREAD_SERIALIZED` | `2` | Any thread may make MPI calls, but **only one thread at a time** (serialize via `#pragma omp single` or `pthread_mutex_t`). |
| `MPI_THREAD_MULTIPLE` | `3` | Multiple threads may call MPI concurrently without user locks (incurs internal MPI lock/queue overhead; isolate threads via per-thread communicators or distinct tags). |

```cpp
#include <mpi.h>
#include <cstdio>

int main(int argc, char** argv) {
    int provided = 0;
    MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);
    if (provided < MPI_THREAD_FUNNELED) {
        std::fprintf(stderr, "MPI library lacks MPI_THREAD_FUNNELED support\n");
        MPI_Abort(MPI_COMM_WORLD, 1);
    }

    int rank = 0, world_size = 1;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &world_size);

    const double t0 = MPI_Wtime();
    // ... distributed computation ...
    const double elapsed = MPI_Wtime() - t0;

    if (rank == 0) {
        std::printf("Completed across %d ranks in %.6f s\n", world_size, elapsed);
    }
    MPI_Finalize();
    return 0;
}
```

---

## 2. Communicators, Groups & Cartesian Topologies

A **communicator** (`MPI_Comm`) pairs an ordered process group (`MPI_Group`) with an isolated communication context ID so library messages never collide with application tags.

### Core Communicator & Topology Primitives

| Function | Signature / Parameters | Typical Use Case |
| :--- | :--- | :--- |
| `MPI_COMM_WORLD` | Predefined handle | All ranks spawned together at startup. |
| `MPI_COMM_SELF` | Predefined handle | Single-rank communicator containing only the caller. |
| `MPI_Comm_dup` | `(MPI_Comm comm, MPI_Comm *newcomm)` | Clones `comm` with a fresh message context so third-party libraries cannot collide with user point-to-point tags. |
| `MPI_Comm_split` | `(MPI_Comm comm, int color, int key, MPI_Comm *newcomm)` | Partitions `comm` into disjoint sub-communicators by `color` (`MPI_UNDEFINED` excludes caller; returns `MPI_COMM_NULL`), ordered by `key`. |
| `MPI_Comm_split_type` | `(comm, MPI_COMM_TYPE_SHARED, key, info, &node_comm)` | Creates one intra-node communicator per physical shared-memory host (used with `MPI_Win_allocate_shared` or GPU device assignment). |
| `MPI_Dims_create` | `(int nnodes, int ndims, int dims[])` | Balances `nnodes` into a near-cubic $D$-dimensional grid (entries preset to `> 0` are preserved; `0` entries are factored). |
| `MPI_Cart_create` | `(comm_old, ndims, dims, periods, reorder, &comm_cart)` | Builds a $D$-dimensional periodic or non-periodic Cartesian topology communicator. |
| `MPI_Cart_coords` | `(MPI_Comm comm, int rank, int maxdims, int coords[])` | Converts a 1D rank ID in `comm_cart` into $(i, j, k)$ grid coordinates. |
| `MPI_Cart_shift` | `(MPI_Comm comm, int direction, int disp, int *rank_source, int *rank_dest)` | Computes neighbor ranks along axis `direction`; returns `MPI_PROC_NULL` at non-periodic domain boundaries. |
| `MPI_Comm_free` | `(MPI_Comm *comm)` | Marks communicator for deallocation once pending operations complete and sets `*comm = MPI_COMM_NULL`. |

### 2D Periodic/Bounded Cartesian Grid Setup

```cpp
int dims[2] = {0, 0};
MPI_Dims_create(world_size, 2, dims);
int periods[2] = {0, 1}; // non-periodic in Y (rows), periodic in X (cols)

MPI_Comm cart_comm = MPI_COMM_NULL;
MPI_Cart_create(MPI_COMM_WORLD, 2, dims, periods, /*reorder=*/1, &cart_comm);

int north = MPI_PROC_NULL, south = MPI_PROC_NULL;
int west  = MPI_PROC_NULL, east  = MPI_PROC_NULL;
MPI_Cart_shift(cart_comm, /*direction=*/0, /*disp=*/1, &north, &south);
MPI_Cart_shift(cart_comm, /*direction=*/1, /*disp=*/1, &west,  &east);
// Passing MPI_PROC_NULL to MPI_Send / MPI_Recv / MPI_Isend / MPI_Irecv is a safe no-op.
```

---

## 3. Point-to-Point Communication (Blocking & Non-Blocking)

Point-to-point messages match strictly on the 4-tuple **`(Communicator, Source Rank, Destination Rank, Tag)`**.

### Send Modes & Completion Semantics

| Mode | Blocking Call | Non-Blocking Call | When the Send Operation Completes |
| :--- | :--- | :--- | :--- |
| **Standard** | `MPI_Send` | `MPI_Isend` | **Implementation-dependent:** small payloads ("eager" protocol, typically $< 4\text{–}64\text{ KiB}$) copy into an internal buffer and return immediately; larger payloads ("rendezvous" protocol) **block until a matching receive is posted**. Never assume `MPI_Send` returns without a posted receive! |
| **Synchronous** | `MPI_Ssend` | `MPI_Issend` | Always performs a handshake: completes only after the matching receive has started. Useful for exposing latent eager-buffer deadlocks during testing. |
| **Buffered** | `MPI_Bsend` | `MPI_Ibsend` | Copies into user-attached buffer space (`MPI_Buffer_attach`); fails with `MPI_ERR_BUFFER` if insufficient space remains. |
| **Ready** | `MPI_Rsend` | `MPI_Irsend` | Caller guarantees the matching receive is **already posted** before the send executes; undefined behavior otherwise. |
| **Combined** | `MPI_Sendrecv` | - | Issues a send and a receive simultaneously (`MPI_Sendrecv_replace` reuses a single buffer), eliminating circular ring/shift deadlocks. |

### Blocking Receive, Probing & Wildcards

| Primitive / Constant | Signature / Usage | Notes |
| :--- | :--- | :--- |
| `MPI_Recv` | `(void *buf, int count, MPI_Datatype type, int source, int tag, MPI_Comm comm, MPI_Status *status)` | Blocks until a matching message of $\le \text{count}$ elements arrives (`MPI_ERR_TRUNCATE` if incoming payload exceeds `count`). |
| `MPI_Status` | `status.MPI_SOURCE`, `status.MPI_TAG`, `status.MPI_ERROR` | Inspects actual sender and tag when wildcards are used; pass `MPI_STATUS_IGNORE` when envelope metadata is unneeded. |
| `MPI_Get_count` | `(const MPI_Status *status, MPI_Datatype datatype, int *count)` | Extracts the exact received element count from `status`. |
| `MPI_Probe` / `MPI_Iprobe` | `(int source, int tag, MPI_Comm comm, [int *flag,] MPI_Status *status)` | Inspects an incoming message's size/source/tag **before** allocating the receive buffer (`MPI_Mprobe`/`MPI_Mrecv` guarantees thread-safe matched probing under `MPI_THREAD_MULTIPLE`). |
| `MPI_ANY_SOURCE` / `MPI_ANY_TAG` | Wildcard integers | Valid in receives and probes only (never in sends). Can introduce non-determinism across runs if message processing order matters. |
| `MPI_PROC_NULL` | Dummy rank constant | Send/receive completes immediately as a no-op; status reports `MPI_SOURCE = MPI_PROC_NULL`, `MPI_TAG = MPI_ANY_TAG`, count `= 0`. |

### Non-Blocking Lifecycle (`MPI_Isend` / `MPI_Irecv` / `MPI_Waitall`)

> [!IMPORTANT]
> **Buffer Ownership Invariant:** From the moment `MPI_Isend(buf, ...)` or `MPI_Irecv(buf, ...)` is called until `MPI_Wait*` or a successful `MPI_Test*` (`*flag != 0`) resets the `MPI_Request` to `MPI_REQUEST_NULL`, **you must not modify a send buffer and must not read or write a receive buffer**. Overwriting an active `MPI_Request` variable without waiting leaks internal MPI request handles!

| Completion Call | Signature | Behavior |
| :--- | :--- | :--- |
| `MPI_Wait` | `(MPI_Request *request, MPI_Status *status)` | Blocks until `*request` completes and sets `*request = MPI_REQUEST_NULL`. |
| `MPI_Waitall` | `(int count, MPI_Request array_of_requests[], MPI_Status array_of_statuses[])` | Blocks until all `count` requests finish (`MPI_STATUSES_IGNORE` skips status array). |
| `MPI_Waitany` | `(int count, MPI_Request reqs[], int *index, MPI_Status *status)` | Blocks until at least one active request completes and writes its index to `*index` (`MPI_UNDEFINED` if all are `MPI_REQUEST_NULL`). |
| `MPI_Test` / `MPI_Testall` | `(..., int *flag, ...)` | Non-blocking poll; sets `*flag = 1` and resets request(s) to `MPI_REQUEST_NULL` only if complete, while advancing the MPI progress engine. |

### Deadlock-Free 1D Halo Exchange Pattern

```cpp
// Post non-blocking receives FIRST so payloads go straight into user memory (zero unexpected-queue copy)
MPI_Request reqs[4] = {MPI_REQUEST_NULL, MPI_REQUEST_NULL, MPI_REQUEST_NULL, MPI_REQUEST_NULL};
constexpr int kTagLeftToRight = 100;
constexpr int kTagRightToLeft = 101;

MPI_Irecv(left_ghost.data(),  halo_len, MPI_DOUBLE, west, kTagLeftToRight, cart_comm, &reqs[0]);
MPI_Irecv(right_ghost.data(), halo_len, MPI_DOUBLE, east, kTagRightToLeft, cart_comm, &reqs[1]);

MPI_Isend(right_interior.data(), halo_len, MPI_DOUBLE, east, kTagLeftToRight, cart_comm, &reqs[2]);
MPI_Isend(left_interior.data(),  halo_len, MPI_DOUBLE, west, kTagRightToLeft, cart_comm, &reqs[3]);

// Overlap independent interior stencil work while NIC transfers boundary halos
compute_interior_cells(u_curr, u_next);

// Complete all 4 transfers before touching ghost cells
MPI_Waitall(4, reqs, MPI_STATUSES_IGNORE);
compute_boundary_cells(u_curr, u_next, left_ghost, right_ghost);
```

---

## 4. Collectives, Reductions & Derived Datatypes

Every rank in `comm` **must invoke collectives in the exact same sequence** with matching `(count, datatype, root, op)` parameters. Notice that collectives do **not** take a message tag.

### Collective Operations Matrix

| Collective | Pattern | Key Signature & `MPI_IN_PLACE` Rules |
| :--- | :--- | :--- |
| `MPI_Barrier(comm)` | $N \leftrightarrow N$ sync | Blocks caller until all ranks in `comm` enter the barrier. |
| `MPI_Bcast(buf, count, type, root, comm)` | $1 \to N$ | `root` broadcasts `buf` to all ranks (`buf` is send buffer on `root` and receive buffer everywhere else). |
| `MPI_Scatter(sbuf, scnt, stype, rbuf, rcnt, rtype, root, comm)` | $1 \to N$ split | `root` sends the $r$-th contiguous chunk of `scnt` items to rank $r$. On `root`, pass `rbuf = MPI_IN_PLACE` to skip copying root's own slice. (`MPI_Scatterv` allows per-rank `sendcounts[]` and `displs[]`.) |
| `MPI_Gather(sbuf, scnt, stype, rbuf, rcnt, rtype, root, comm)` | $N \to 1$ concat | `root` collects `scnt` items from each rank (`rbuf` allocated only on `root` with $P \times \text{rcnt}$ elements; `sbuf = MPI_IN_PLACE` on `root`). (`MPI_Gatherv` for variable counts.) |
| `MPI_Allgather(...)` | $N \to N$ concat | Every rank receives the concatenated array (`sbuf = MPI_IN_PLACE` reuses each rank's slot inside `rbuf`). |
| `MPI_Alltoall(...)` | $N \leftrightarrow N$ transpose | Rank $i$'s $j$-th block is delivered to rank $j$'s $i$-th receive block (distributed matrix/FFT transpose). |
| `MPI_Reduce(sbuf, rbuf, cnt, type, op, root, comm)` | $N \to 1$ fold | Combines `sbuf` across all ranks using `op` into `rbuf` on `root`. For in-place reduction on `root` only: pass **`sbuf = MPI_IN_PLACE`** and put root's input data in **`rbuf`**. |
| `MPI_Allreduce(sbuf, rbuf, cnt, type, op, comm)` | $N \to N$ fold | Combines and distributes reduced values to all ranks. Pass `sbuf = MPI_IN_PLACE` on **all** ranks with input data already in `rbuf`. |
| `MPI_Scan` / `MPI_Exscan` | Prefix fold | Inclusive (`MPI_Scan`: rank $r$ gets $0 \dots r$) or exclusive (`MPI_Exscan`: rank $r > 0$ gets $0 \dots r-1$; `rbuf` undefined on rank `0`). |
| `MPI_Ibcast`, `MPI_Iallreduce`, `MPI_Ibarrier` | Non-blocking | Returns an `MPI_Request` immediately; must still be posted in identical order across all ranks in `comm`. |

### Built-In Reduction Operators (`MPI_Op`)

| Category | Predefined `MPI_Op` Handles |
| :--- | :--- |
| Arithmetic | `MPI_SUM`, `MPI_PROD` |
| Extrema | `MPI_MAX`, `MPI_MIN` |
| Extrema + Rank Index | `MPI_MAXLOC`, `MPI_MINLOC` (use pair datatypes: `MPI_DOUBLE_INT`, `MPI_FLOAT_INT`, `MPI_2INT`, `MPI_LONG_INT`) |
| Logical & Bitwise | `MPI_LAND`, `MPI_LOR`, `MPI_LXOR`, `MPI_BAND`, `MPI_BOR`, `MPI_BXOR` |

### Sub-Communicator Split, `MPI_IN_PLACE` Reduction & `MPI_Gatherv` Example

```cpp
#include <mpi.h>
#include <numeric>
#include <vector>

void collect_variable_diagnostics(MPI_Comm world) {
    int world_rank = 0, world_size = 1;
    MPI_Comm_rank(world, &world_rank);
    MPI_Comm_size(world, &world_size);

    // 1. Split world into even/odd row communicators
    const int color = world_rank % 2;
    MPI_Comm sub_comm = MPI_COMM_NULL;
    MPI_Comm_split(world, color, /*key=*/world_rank, &sub_comm);

    // 2. In-place Allreduce across sub-communicator (every rank passes MPI_IN_PLACE as sendbuf)
    double local_energy[2] = {1.5 * (world_rank + 1), 0.25 * world_rank};
    MPI_Allreduce(MPI_IN_PLACE, local_energy, 2, MPI_DOUBLE, MPI_SUM, sub_comm);

    // 3. Variable-length Gatherv onto world rank 0
    std::vector<int> local_samples(world_rank + 1, world_rank * 10);
    const int local_count = static_cast<int>(local_samples.size());

    std::vector<int> recv_counts;
    std::vector<int> displs;
    std::vector<int> all_samples;
    if (world_rank == 0) {
        recv_counts.resize(world_size, 0);
    }
    MPI_Gather(&local_count, 1, MPI_INT,
               world_rank == 0 ? recv_counts.data() : nullptr, 1, MPI_INT,
               /*root=*/0, world);

    if (world_rank == 0) {
        displs.resize(world_size, 0);
        for (int r = 1; r < world_size; ++r) {
            displs[r] = displs[r - 1] + recv_counts[r - 1];
        }
        const int total = displs.back() + recv_counts.back();
        all_samples.resize(total);
    }

    MPI_Gatherv(local_samples.data(), local_count, MPI_INT,
                world_rank == 0 ? all_samples.data() : nullptr,
                world_rank == 0 ? recv_counts.data() : nullptr,
                world_rank == 0 ? displs.data() : nullptr,
                MPI_INT, /*root=*/0, world);

    MPI_Comm_free(&sub_comm);
}
```

### Built-In & Derived `MPI_Datatype` Reference

| C / C++ Type | `MPI_Datatype` | Fortran (`mpi_f08`) Type | `MPI_Datatype` |
| :--- | :--- | :--- | :--- |
| `char` / `uint8_t` / raw bytes | `MPI_CHAR` / `MPI_UINT8_T` / `MPI_BYTE` | `character(len=1)` | `MPI_CHARACTER` |
| `int32_t` / `int` | `MPI_INT32_T` / `MPI_INT` | `integer(int32)` | `MPI_INTEGER4` / `MPI_INTEGER` |
| `int64_t` / `uint64_t` | `MPI_INT64_T` / `MPI_UINT64_T` | `integer(int64)` | `MPI_INTEGER8` |
| `size_t` / `MPI_Count` | `MPI_UNSIGNED_LONG` (64-bit LP64) / `MPI_COUNT` | `integer(MPI_ADDRESS_KIND)` | `MPI_AINT` |
| `float` / `double` | `MPI_FLOAT` / `MPI_DOUBLE` | `real(real32)` / `real(real64)` | `MPI_REAL4` / `MPI_DOUBLE_PRECISION` |
| `std::complex<double>` (`C _Complex`) | `MPI_C_DOUBLE_COMPLEX` / `MPI_CXX_DOUBLE_COMPLEX` | `complex(real64)` | `MPI_DOUBLE_COMPLEX` |

#### Derived Struct & Strided Vector Datatypes

* **`MPI_Type_contiguous(count, oldtype, &newtype)`**: Contiguous fixed-size block.
* **`MPI_Type_vector(count, blocklength, stride, oldtype, &newtype)`**: Non-contiguous column or strided slice (`count` blocks of `blocklength` elements separated by `stride` elements) - enables zero-copy column halo exchanges in row-major C/C++ 2D arrays!
* **`MPI_Type_create_struct(count, blocklens, displs, types, &resized_type)`**: Always wrap structs used in arrays with **`MPI_Type_create_resized(raw_type, 0, sizeof(MyStruct), &final_type)`** so trailing compiler alignment padding is preserved across array elements, and call **`MPI_Type_commit(&final_type)`** before messaging:

```cpp
#include <cstddef>

struct Particle {
    int64_t id;
    double  pos[3];
    float   charge;
}; // Compiler adds 4 bytes of trailing padding so sizeof(Particle) == 40!

MPI_Datatype make_particle_type() {
    const int blocklens[3] = {1, 3, 1};
    const MPI_Aint displs[3] = {
        static_cast<MPI_Aint>(offsetof(Particle, id)),
        static_cast<MPI_Aint>(offsetof(Particle, pos)),
        static_cast<MPI_Aint>(offsetof(Particle, charge))
    };
    const MPI_Datatype types[3] = {MPI_INT64_T, MPI_DOUBLE, MPI_FLOAT};

    MPI_Datatype raw = MPI_DATATYPE_NULL, resized = MPI_DATATYPE_NULL;
    MPI_Type_create_struct(3, blocklens, displs, types, &raw);
    MPI_Type_create_resized(raw, 0, sizeof(Particle), &resized);
    MPI_Type_free(&raw);
    MPI_Type_commit(&resized);
    return resized;
}
```

---

## 5. One-Sided RMA (Remote Memory Access)

One-sided RMA decouples data movement (`MPI_Put`, `MPI_Get`, `MPI_Accumulate`) from synchronization by exposing a region of memory as an **`MPI_Win`** window.

| Phase | Active-Target RMA (Both Sides Synchronize) | Passive-Target RMA (Target Rank Uninvolved) |
| :--- | :--- | :--- |
| **Window Creation** | `MPI_Win_allocate(size, disp_unit, MPI_INFO_NULL, comm, &baseptr, &win)` (collective; allocates symmetric pinned memory) or `MPI_Win_create(existing_buf, ...)` | Same (`MPI_Win_allocate` or `MPI_Win_allocate_shared` for zero-copy intra-node pointers via `MPI_Win_shared_query`) |
| **Open Epoch** | `MPI_Win_fence(0, win)` (collective across window) or PSCW (`MPI_Win_post` / `MPI_Win_start`) | `MPI_Win_lock(MPI_LOCK_EXCLUSIVE \| MPI_LOCK_SHARED, target_rank, 0, win)` or `MPI_Win_lock_all(0, win)` |
| **Data Access** | `MPI_Put(...)`, `MPI_Get(...)`, `MPI_Accumulate(..., MPI_SUM, win)` | `MPI_Put`, `MPI_Get`, `MPI_Accumulate`, `MPI_Fetch_and_op`, `MPI_Compare_and_swap` |
| **Complete / Close** | `MPI_Win_fence(0, win)` completes all issued RMA operations | `MPI_Win_flush(target, win)` completes remotely without closing epoch; `MPI_Win_unlock(target, win)` / `MPI_Win_unlock_all(win)` closes epoch |
| **Teardown** | `MPI_Win_free(&win)` (collective) | `MPI_Win_free(&win)` (collective) |

### Passive-Target RMA Atomic Work Stealing & Shared-Memory Windows

```cpp
#include <mpi.h>
#include <cstdint>

// Distributed dynamic work counter hosted on Rank 0 via passive-target RMA
void dynamic_rma_work_loop(MPI_Comm comm, int total_tasks) {
    int rank = 0;
    MPI_Comm_rank(comm, &rank);

    int64_t* win_base = nullptr;
    MPI_Win win = MPI_WIN_NULL;
    const MPI_Aint bytes = (rank == 0) ? static_cast<MPI_Aint>(sizeof(int64_t)) : 0;
    MPI_Win_allocate(bytes, sizeof(int64_t), MPI_INFO_NULL, comm, &win_base, &win);

    if (rank == 0) {
        *win_base = 0;
    }
    MPI_Barrier(comm); // Ensure counter initialization is visible before lock_all

    MPI_Win_lock_all(0, win);
    while (true) {
        const int64_t one = 1;
        int64_t ticket = 0;
        MPI_Fetch_and_op(&one, &ticket, MPI_INT64_T, /*target_rank=*/0,
                         /*target_disp=*/0, MPI_SUM, win);
        MPI_Win_flush(/*target_rank=*/0, win); // Complete remote atomic fetch-add immediately
        if (ticket >= total_tasks) {
            break;
        }
        // Process work item `ticket`...
    }
    MPI_Win_unlock_all(win);
    MPI_Win_free(&win);
}
```

* **Zero-Copy Intra-Node Shared Memory (`MPI_Win_allocate_shared`):** Combine `MPI_Comm_split_type(world, MPI_COMM_TYPE_SHARED, 0, MPI_INFO_NULL, &node_comm)` with `MPI_Win_allocate_shared(...)` and `MPI_Win_shared_query(node_win, peer_rank, &sz, &disp, &peer_ptr)` to read/write neighbor arrays on the same physical server via load/store instructions (`MPI_Win_sync` + `MPI_Barrier(node_comm)`), avoiding duplicate lookup tables per rank.

---

## 6. MPI-IO Parallel File I/O & Error Handling

### Collective MPI-IO (`MPI_File_*`)

Never funnel multi-gigabyte checkpoints through Rank 0 over `MPI_Gather`! Use collective **`MPI_File_write_at_all`** / **`MPI_File_read_at_all`** so the MPI-IO ROMIO/OMPIO layer aggregates writes across Lustre/GPFS striping servers (OSTs):

| Function | Signature / Role |
| :--- | :--- |
| `MPI_File_open` | `(comm, path, MPI_MODE_CREATE \| MPI_MODE_WRONLY, MPI_INFO_NULL, &fh)` - collective open across `comm`. |
| `MPI_File_set_view` | `(fh, disp, etype, filetype, "native", MPI_INFO_NULL)` - maps each rank's non-contiguous subarray (`MPI_Type_create_subarray`) onto the global file layout. |
| `MPI_File_write_at_all` | `(fh, offset, buf, count, datatype, &status)` - collective explicit-offset write (enables two-phase collective buffering). |
| `MPI_File_read_at_all` | `(fh, offset, buf, count, datatype, &status)` - collective explicit-offset read. |
| `MPI_File_close` | `(&fh)` - flushes metadata and closes the shared file handle collectively. |

### Error Handlers & Human-Readable Diagnostics

By default, MPI sets **`MPI_ERRORS_ARE_FATAL`** on `MPI_COMM_WORLD`, aborting the job immediately on failure. When writing fault-inspectable wrappers or testing MPI-IO paths, switch a communicator or file handle to **`MPI_ERRORS_RETURN`** and decode failures via `MPI_Error_string`:

```cpp
MPI_Comm_set_errhandler(comm, MPI_ERRORS_RETURN);
const int rc = MPI_Send(buf, count, MPI_DOUBLE, dest, tag, comm);
if (rc != MPI_SUCCESS) {
    char err_str[MPI_MAX_ERROR_STRING] = {};
    int err_len = 0;
    MPI_Error_string(rc, err_str, &err_len);
    std::fprintf(stderr, "[Rank %d] MPI_Send failed (%d): %.*s\n", rank, rc, err_len, err_str);
    MPI_Abort(comm, rc);
}
```

---

## 7. OpenMPI & MPICH Runtime Placement & Transport Cheat Sheet

| Goal | OpenMPI (`mpirun`) | MPICH / Intel MPI (`mpiexec`) |
| :--- | :--- | :--- |
| **Bind 1 rank per physical core** | `mpirun -np 8 --map-by core --bind-to core ./app` | `mpiexec -n 8 -bind-to core -map-by core ./app` |
| **Hybrid: 2 ranks/socket, 8 OMP threads/rank** | `OMP_NUM_THREADS=8 mpirun -np 4 --map-by ppr:2:socket:PE=8 --bind-to core ./app` | `OMP_NUM_THREADS=8 mpiexec -n 4 -ppn 4 -bind-to core:8 ./app` |
| **Print rank -> CPU affinity table** | `mpirun --report-bindings ...` | `HYDRA_TOPO_DEBUG=1` or `I_MPI_DEBUG=4` |
| **Allow oversubscription on laptop** | `mpirun -np 16 --oversubscribe ./app` | Supported automatically by Hydra |
| **Force shared-memory + TCP (bypass RDMA)** | `mpirun --mca pml ob1 --mca btl self,vader,tcp ./app` (or `UCX_TLS=self,sm,tcp`) | `MPIR_CVAR_CH4_NETMOD=ofi FI_PROVIDER=tcp,shm_rxm` |

---

## 8. Diagnosing MPI Bugs in GridLock

| Failure Mode | Symptom in MPI Application | How to Diagnose & Fix in GridLock |
| :--- | :--- | :--- |
| **Circular `MPI_Send` Deadlock** | Passes at $N = 100$ (eager buffer), hangs at $N = 50{,}000$ (rendezvous threshold). | Pause (`Pause` toolbar button) and open **MPI Diagnostics -> Deadlock Analyzer** (`Alt+5`): inspects the Wait-For Graph cycle (`Rank 0 -> Rank 1 -> ... -> Rank 0` inside `MPI_Send`) and highlights the exact user source line (`tutorial/deadlock_ring.cpp`). Replace paired blocking `MPI_Send`/`MPI_Recv` with `MPI_Isend` + `MPI_Irecv` + `MPI_Waitall` or `MPI_Sendrecv`. |
| **Collective Mismatch (`[MPI WAIT]`)** | Rank subset takes an `if (rank == 0)` branch calling `MPI_Bcast` while workers call `MPI_Reduce` or `MPI_Barrier`. | Open **MPI Diagnostics -> Collective Alignment**: GridLock unwinds internal OpenMPI/UCX/MPICH progress loops back to user solver callsites and displays a 4-column matrix (`Caller Location, MPI Collective, Rank Set, Status = MISMATCH`). See `tutorial/collective_mismatch.cpp`. |
| **Tag / Source Mismatch Stall** | One rank blocks in `MPI_Recv(tag=200)` while sender posted `MPI_Send(tag=100)` and entered `MPI_Finalize`. | Open **MPI Diagnostics -> Message Queues (`MPIR` / `mqs_`)**: compare **Unexpected Messages** (`tag=100` queued on receiver) against **Posted Receives** (`expected_tag=200`). Clicking any row jumps to the callsite or buffer address in **Memory View**. See `tutorial/tag_mismatch_stall.cpp`. |
| **Orphaned / Overwritten `MPI_Request`** | Memory growth or sporadic corruption when reusing an `MPI_Request` slot without `MPI_Wait`. | Enable the **`LD_PRELOAD` PMPI Queue Sidecar** (`libgridlock_pmpi.so`) in Launch Configurations: tracks live `MPI_Isend`/`MPI_Irecv` handles in POSIX shared memory and flags overwritten or unawaited requests before `MPI_Finalize`. |
| **Silent Numerical / Ghost-Cell Drift** | Boundary sign flip or missing halo wait introduces `NaN` or divergent residuals on interior vs. boundary ranks. | Add solver norms or halo cells to **Watch (`DifferentialGrid`)** to highlight outlier/divergent rank cells automatically, inspect multi-rank curves in **Array & Field Plotter** (`Ctrl+Alt+G`), or isolate straggler stacks in **Call Stack -> Merged** (`STAT`-style Merged Parallel Stack Tree). |
| **Single-Rank Stepping Across Collectives** | Stepping only `Rank 0` over `MPI_Allreduce` hangs because `Ranks 1..P-1` remain paused in GDB. | Switch the toolbar **Execution Scope** combo (`All Ranks` vs. `Rank N` / `Stopped`), or let GridLock's collective-resume guard warn before single-rank stepping into an active collective. |

> [!TIP]
> **Attaching to Live MPI & Slurm Jobs:** Press **`Ctrl+Alt+P`** (`Debug -> Attach to Process...`) to discover running local `mpirun` / `srun` rank trees via `/proc` (prefer launching under the debugger; if attach returns `EPERM`, ask your administrator which Yama `ptrace` policy is permitted), or configure multi-node `gdbserver` / SSH targets in [`remote.toml`](../Remote-TOML-Guide.md).

### EventPoints, Rank-Scoped Breakpoints & Lua `gl.mpi` Automation

1. **Rank-Filtered Gutter Breakpoints:** Right-click any editor gutter line -> set **`Condition`** (e.g., `iter == 50 && residual > 1e-3`) or restrict **Rank Scope** to `Rank 0`, `Workers (1..N-1)`, or custom ranges (`2,4-7`) so unaffected ranks do not flood stop events.
2. **MPI EventPoints (`Ctrl+Shift+B`):** Open **Debug -> Execution Control Center...** -> **Create Event Point** -> select **MPI Event** (`Point-to-Point Send`, `Point-to-Point Recv`, `Collective Entry`, `Barrier`, `Wait/Test`, or `MPI_Finalize`) and attach non-stopping **Log message** or **Capture stack** action pipelines.
3. **Lua Scripting (`gl.mpi` / `gl.dbg`):** Query live collective alignment groups (`gl.mpi.collectives()`), active message queues (`gl.mpi.queues()`), or evaluate expressions across ranks (`gl.dbg.eval("residual_norm", rank)`) from `~/.config/gridlock/init.lua` or custom plugins.

---

## 9. Official Standards & Reference Links

* [MPI Forum Official Standards (MPI-3.1, MPI-4.0, MPI-4.1 PDFs)](https://www.mpi-forum.org/docs/) - authoritative language-independent and C/Fortran specification.
* [Open MPI Documentation & Man Pages](https://docs.open-mpi.org/) - MCA tuning parameters, `mpirun` affinity flags (`--map-by`, `--bind-to`), and UCX/OFI transports.
* [MPICH User's Guide & API Man Pages](https://www.mpich.org/documentation/guides/) - Hydra process manager (`mpiexec.hydra`), CH4 netmods, and `MPIR` debugger interface.
* [LLNL HPC MPI Tutorial](https://hpc-tutorials.llnl.gov/mpi/) - concise Lawrence Livermore National Laboratory reference with C and Fortran examples.

---

## Video Tutorials & Walkthroughs

* [Introduction to MPI - Part I (SHARCNET HPC)](https://www.youtube.com/watch?v=RoQJNx5npF4) - distributed-memory fundamentals, point-to-point messaging, and communicators.
* [Introduction to Message Passing Interface (MPI) Lecture](https://www.youtube.com/watch?v=ekz3AGb4ebY) - rank execution model and collective communication walkthrough.
