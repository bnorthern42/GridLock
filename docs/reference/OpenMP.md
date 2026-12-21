# OpenMP Reference

Comprehensive systems reference for shared-memory multi-threading and SIMD vectorization with **OpenMP 4.5 / 5.0 / 5.2** (`<omp.h>` / `use omp_lib`), covering the fork-join execution model, affinity and environment variables, parallel and worksharing directives, loop scheduling and NUMA locality, data-sharing clauses, reductions, synchronization, explicit DAG tasking, and live OMPD inspection inside GridLock.

> **Companion Reference Manuals:** [Reference Index](README.md) · [GDB](GDB.md) · [MPI](MPI.md) · [POSIX Threads](Pthreads.md) · [C++ (C++17/20/23)](CPP.md) · [C (C11/17/23)](C.md) · [Fortran (90–2018)](Fortran.md) · [x86-64 Assembly](ASM-x86_64.md) · [ARMv8-A Assembly](ASM-ARMv8.md)

---

## 1. Fork-Join Execution Model, Compiler Flags & Environment Variables

OpenMP starts execution on a single **initial thread**. Encountering `#pragma omp parallel` (C/C++) or `!$omp parallel` (Fortran) **forks** a team of $T$ threads (`0 .. T-1`, where thread `0` is the master/primary thread). At the closing brace of the parallel region, all team threads hit an **implicit barrier**, synchronize, and **join** so only thread `0` continues.

### Compilation Flags (C, C++, and Fortran)

| Compiler | OpenMP + Debug Flags | ThreadSanitizer Race Detection |
| :--- | :--- | :--- |
| **GCC (`gcc` / `g++` / `gfortran`)** | `-fopenmp -g3 -O0 -fno-omit-frame-pointer` | `-fopenmp -fsanitize=thread -g -O1` |
| **Clang (`clang` / `clang++`)** | `-fopenmp -g3 -O0 -fno-omit-frame-pointer` | `-fopenmp -fsanitize=thread -g -O1` |
| **Intel oneAPI (`icx` / `icpx` / `ifx`)** | `-qopenmp -g -O0` | `-qopenmp -fsanitize=thread -g -O1` |
| **Hybrid MPI + OpenMP** | `mpicxx -fopenmp -g3 -O0` / `mpifort -fopenmp -g -O0` | Run `OMP_NUM_THREADS=4 mpirun -np 2 ./app` |

### Essential Runtime Functions (`<omp.h>` / `omp_lib`)

| Function | Signature (C) | Purpose |
| :--- | :--- | :--- |
| `omp_get_thread_num` | `int omp_get_thread_num(void)` | Zero-based thread ID (`0 .. num_threads-1`) inside the current team (`0` in sequential code). |
| `omp_get_num_threads` | `int omp_get_num_threads(void)` | Number of threads active in the **current** parallel team (`1` outside a parallel region!). |
| `omp_get_max_threads` | `int omp_get_max_threads(void)` | Upper bound on team size that a subsequent parallel region without `num_threads()` would spawn. |
| `omp_get_num_procs` | `int omp_get_num_procs(void)` | Number of logical hardware processors available to the process. |
| `omp_set_num_threads` | `void omp_set_num_threads(int n)` | Overrides the default team size (`nthreads-var` ICV) for subsequent parallel regions. |
| `omp_in_parallel` | `int omp_in_parallel(void)` | Non-zero when called from within an active multi-threaded parallel region. |
| `omp_get_wtime` / `omp_get_wtick` | `double omp_get_wtime(void)` | Portable wall-clock timer in seconds and timer resolution in seconds. |

### OpenMP Environment Variables

| Variable | Recommended Values | Effect on Thread Placement & Execution |
| :--- | :--- | :--- |
| `OMP_NUM_THREADS` | `8` or `8,2` (nested levels) | Sets the default thread team size per process (in hybrid MPI + OpenMP, set `ranks_per_node * OMP_NUM_THREADS <= physical_cores`). |
| `OMP_PROC_BIND` | `true`, `close`, `spread`, `master` | Pins OpenMP threads to hardware places so the OS scheduler cannot migrate threads across NUMA sockets (`spread` across sockets, `close` for shared L3 cache). |
| `OMP_PLACES` | `cores`, `threads`, `sockets` | Defines the hardware granularity of each binding place (`cores` avoids SMT sibling contention on floating-point/AVX pipelines). |
| `OMP_SCHEDULE` | `"static"`, `"dynamic,16"`, `"guided,8"` | Controls loop scheduling whenever `schedule(runtime)` is specified in code. |
| `OMP_DYNAMIC` | `false` (default on most HPC runtimes) | When `true`, permits the runtime to spawn fewer threads than `OMP_NUM_THREADS` under system load. |
| `OMP_MAX_ACTIVE_LEVELS` | `1` (default) or `2+` | Controls nested parallelism depth (replaces deprecated `OMP_NESTED`). |
| `OMP_STACKSIZE` | `64M` | Per-worker thread stack size (increase when large private arrays or deep Fortran temporaries trigger `SIGSEGV`). |
| `OMP_WAIT_POLICY` | `ACTIVE` or `PASSIVE` | `ACTIVE` spins threads at barriers for lowest latency on dedicated nodes; `PASSIVE` yields CPU slices when oversubscribed. |
| `OMP_DISPLAY_ENV` | `TRUE` or `VERBOSE` | Prints all OpenMP Internal Control Variables (ICVs) and runtime library settings to `stderr` at startup. |
| `OMP_DISPLAY_AFFINITY` | `TRUE` (OpenMP 5.0+) | Prints exact OS thread -> CPU core / NUMA socket bindings when entering the first parallel region. |

---

## 2. Parallel, Worksharing & SIMD Constructs

> [!WARNING]
> **A bare `#pragma omp parallel` duplicates work; it does NOT partition a loop!** Inside `#pragma omp parallel { for (...) }`, every thread runs all $N$ loop iterations unless you attach a **worksharing** directive (`#pragma omp for` / `#pragma omp parallel for` in C/C++, `!$omp do` / `!$omp parallel do` in Fortran).

### Core Directives Summary

| C / C++ Directive | Fortran Equivalent | Implicit Barrier at Exit? | Semantics |
| :--- | :--- | :---: | :--- |
| `#pragma omp parallel [clauses]` | `!$omp parallel ... !$omp end parallel` | **Yes** | Forks a thread team; every thread executes the structured block independently. |
| `#pragma omp for [clauses]` | `!$omp do ... !$omp end do` | **Yes** (unless `nowait`) | Partitions canonical loop iterations across existing team threads. |
| `#pragma omp parallel for [clauses]` | `!$omp parallel do` | **Yes** | Combined shortcut for `parallel` + `for` when the region contains a single loop. |
| `#pragma omp sections` + `section` | `!$omp sections` / `!$omp section` | **Yes** (unless `nowait`) | Distributes independent non-iterative code blocks across team threads. |
| `#pragma omp single [copyprivate(...)]` | `!$omp single ... !$omp end single` | **Yes** (unless `nowait`) | Executed by **whichever single thread** reaches the construct first; other threads wait at the implicit exit barrier unless `nowait` is specified. |
| `#pragma omp masked [filter(tid)]` *(5.1+)* / `master` | `!$omp masked` / `!$omp master` | **No!** | Executed **only** by thread `0` (or thread `tid`). **Has NO implicit entry or exit barrier** - worker threads race straight past it! |
| - | `!$omp workshare` | **Yes** (unless `nowait`) | Fortran-only: parallelizes array syntax (`A = B + C`), `WHERE`, and `FORALL` statements. |
| `#pragma omp simd [clauses]` | `!$omp simd` | N/A (vector lanes) | Vectorizes loop iterations across single-thread SIMD lanes (`SSE`/`AVX2`/`AVX-512`/`NEON`). Useful clauses: `simdlen(8)`, `safelen(16)`, `aligned(ptr:64)`, `linear(i:1)`, `reduction(+:acc)`. |
| `#pragma omp parallel for simd` | `!$omp parallel do simd` | **Yes** | Distributes outer chunks across threads and vectorizes inner iterations across SIMD registers. |

### `collapse(n)` for Multi-Dimensional Grids

When the outermost loop count is smaller than the thread count (for example, $N_z = 8$ on a 64-core socket) or imperfectly balances across threads, `collapse(n)` flattens $n$ perfectly nested rectangular loops into a single iteration space of size $N_z \times N_y \times N_x$:

```cpp
#pragma omp parallel for collapse(2) schedule(static)
for (int j = 1; j < ny - 1; ++j) {
    for (int i = 1; i < nx - 1; ++i) {
        u_next[j * nx + i] = 0.25 * (u[j * nx + (i - 1)] + u[j * nx + (i + 1)]
                                   + u[(j - 1) * nx + i] + u[(j + 1) * nx + i]);
    }
}
```

### Side-by-Side C++23 vs. Fortran 2008 Worksharing & Memory Order

Remember that **C/C++ arrays are row-major** (`u[j][i]` - rightmost index `i` is unit-stride), whereas **Fortran arrays are column-major** (`u(i, j)` - leftmost index `i` is unit-stride). Always parallelize the **outer** non-unit-stride loop and keep the **inner** loop unit-stride for SIMD vectorization:

```fortran
! Fortran 2008: outer j loop distributed across threads, inner unit-stride i loop vectorized
real(real64) :: norm_sq
integer :: i, j
norm_sq = 0.0_real64

!$omp parallel do default(none) shared(u, u_next, nx, ny) private(i, j) &
!$omp             reduction(+:norm_sq) schedule(static)
do j = 2, ny - 1
    !$omp simd reduction(+:norm_sq)
    do i = 2, nx - 1
        u_next(i, j) = 0.25_real64 * (u(i-1, j) + u(i+1, j) + u(i, j-1) + u(i, j+1))
        norm_sq = norm_sq + (u_next(i, j) - u(i, j))**2
    end do
end do
!$omp end parallel do
```

### SIMD Vectorization Directives (`simd` & `declare simd`)

Use `#pragma omp simd` on inner unit-stride loops when pointer aliasing, math calls, or reductions inhibit automatic compiler vectorization, and verify generated `AVX2`/`AVX-512`/`NEON` instructions with GCC `-fopt-info-vec-optimized` (or Clang `-Rpass=loop-vectorize`) or in GridLock's **Disassembly** view:

```cpp
// Elemental function compiled into both scalar and SIMD vector ABI variants (xmm/ymm/zmm / v0..v7)
#pragma omp declare simd uniform(dt, kappa) notinbranch
inline double damp_flux(double u_val, double lap, double dt, double kappa) noexcept {
    return u_val + dt * kappa * lap;
}

void step_row(const double* __restrict u, double* __restrict out,
              int n, double dt, double kappa) noexcept {
    #pragma omp simd aligned(u, out : 64) simdlen(8)
    for (int i = 1; i < n - 1; ++i) {
        const double lap = u[i - 1] - 2.0 * u[i] + u[i + 1];
        out[i] = damp_flux(u[i], lap, dt, kappa);
    }
}
```

---

## 3. Loop Scheduling, NUMA First-Touch & False Sharing

### `schedule(kind[, chunk_size])` Tradeoffs

| Schedule Kind | Default `chunk_size` | Scheduling Overhead | Cache / NUMA Reuse across Steps | Best Workload Fit |
| :--- | :--- | :--- | :--- | :--- |
| `static` | $\lceil N / T \rceil$ contiguous block per thread | **Lowest** (zero atomic queue) | **Deterministic** - identical iteration-to-thread mapping across time steps when $N$ and $T$ match | Uniform stencil/dense-matrix loops and **NUMA first-touch initialization**. |
| `static, C` | Round-robin cyclic chunks of `C` | Very low | Deterministic cyclic | Triangular loops ($j = 0 \dots i$) where iteration cost grows monotonically with $i$. |
| `dynamic[, C]` | `1` (always tune `C >= 16..256`!) | Medium–High (atomic fetch-add per chunk) | Non-deterministic | Highly irregular work per item (ray tracing, adaptive mesh cells, sparse rows with extreme degree skew). |
| `guided[, C]` | Exponentially shrinking chunks down to `C` (default `1`) | Low–Medium (few large chunks early, fine chunks at tail) | Non-deterministic | Moderate load imbalance where `dynamic,1` has excessive scheduling overhead. |
| `auto` | Compiler/runtime choice | Varies | Not guaranteed | Delegating heuristic choice to compiler/runtime. |
| `runtime` | Reads `OMP_SCHEDULE` env var | Selected at launch | Depends on `OMP_SCHEDULE` | Benchmarking `static` vs. `dynamic` vs. `guided` without recompiling. |

### Two Classic Performance Pitfalls

1. **NUMA Page Placement ("First-Touch" Rule):** Linux maps virtual memory pages (`4 KiB` / `2 MiB` THP) onto the physical NUMA node of the **thread that first writes to each page** - *not* the thread calling `malloc()` or `std::vector` allocation. Beware `std::vector<double> u(N, 0.0)`: the constructor zero-fills on thread `0`, pinning the entire array to Socket 0's memory controller! Instead, allocate raw uninitialized storage (or `std::unique_ptr<double[]>`) and initialize inside a `schedule(static)` parallel loop matching your solver loop:
   ```cpp
   // Pin OMP threads to cores first: OMP_PROC_BIND=spread OMP_PLACES=cores
   auto u      = std::make_unique_for_overwrite<double[]>(nx * ny);
   auto u_next = std::make_unique_for_overwrite<double[]>(nx * ny);

   #pragma omp parallel for schedule(static)
   for (std::size_t idx = 0; idx < nx * ny; ++idx) {
       u[idx]      = 0.0; // First-touch faults page onto this thread's local NUMA socket
       u_next[idx] = 0.0;
   }
   ```
2. **Cache-Line False Sharing (`double partial_sum[num_threads]`):** Adjacent `double` elements (`8` bytes) share the same `64`-byte CPU cache line (`8` doubles per line). Concurrent writes to `partial_sum[tid]` bounce the cache line across cores under MESI/MOESI invalidations (`10x–40x` slowdown). **Fix:** Use `reduction(+:sum)` (register/stack-private per thread!), a local stack scalar flushed once at the end, or `alignas(64)` per-thread structs.

---

## 4. Data-Sharing Attributes & Reductions

### Scoping Rules & `default(none)` Discipline

* Variables declared **outside** a parallel region default to **`shared`** (except the parallel `for`/`do` loop induction variable, which is implicitly `private`).
* Variables declared **inside** the lexical block of a parallel region (or inside a called function on the stack, unless `static`) are automatically **private** to each thread's stack.
* Always specify **`default(none)`** on production `#pragma omp parallel` regions so the compiler forces explicit classification of every captured variable (`const`-qualified variables in C++17/OpenMP 4.0 vs. OpenMP 5.0 differ across GCC/Clang, so list `shared(...)` or `firstprivate(...)` explicitly).

| Clause | Initial Value on Entry | Value After Exit | Semantics |
| :--- | :--- | :--- | :--- |
| `shared(x)` | Original storage | Modified in-place | All threads reference the exact same memory address (concurrent writes require `atomic`, `critical`, or disjoint indices). |
| `private(x)` | **Uninitialized!** (default-constructed for C++ classes) | Original `x` unchanged | Allocates an independent uninitialized stack variable per thread. Reading `x` before assigning inside the region is an uninitialized-read bug! |
| `firstprivate(x)` | Copy-initialized from outer `x` | Original `x` unchanged | Allocates a private copy per thread initialized to the value `x` held immediately before the construct. |
| `lastprivate(x)` | Uninitialized (unless combined with `firstprivate`) | Value from the **sequentially last** loop iteration (or last `section`) | Copies the final iteration's private value back to the outer variable at the exit barrier. |
| `threadprivate(g)` | File-scope / `static` global | Persists across parallel regions | Gives each OpenMP thread persistent thread-local global storage (`copyin(g)` copies master's value into worker threads on region entry). |

### Built-In, Array-Section & User-Defined Reductions

```cpp
// 1. Scalar & C/C++ array-section histogram reduction (OpenMP 4.5+)
double l2_sq = 0.0;
double max_err = 0.0;
int hist[16] = {0};

#pragma omp parallel for reduction(+: l2_sq, hist[:16]) reduction(max: max_err)
for (int i = 0; i < n; ++i) {
    const double diff = std::abs(u_next[i] - u[i]);
    l2_sq  += diff * diff;
    if (diff > max_err) max_err = diff;
    hist[std::min(15, static_cast<int>(diff * 100.0))] += 1;
}

// 2. User-defined struct reduction (arg-max value + index)
struct MaxLoc { double val; int idx; };
#pragma omp declare reduction(argmax : MaxLoc : \
    omp_out = (omp_in.val > omp_out.val || (omp_in.val == omp_out.val && omp_in.idx < omp_out.idx)) ? omp_in : omp_out) \
    initializer(omp_priv = MaxLoc{-1e300, -1})
```

---

## 5. Synchronization & Explicit DAG Tasking

### Synchronization Constructs

| Construct / API | Cost & Granularity | Usage & Pitfalls |
| :--- | :--- | :--- |
| `#pragma omp barrier` | Team-wide stop | **Every thread in the current team must reach the barrier** (placing a barrier inside `if (tid == 0)` or a `single`/`master` block deadlocks immediately!). |
| `nowait` clause | Zero (removes exit barrier) | Valid on `for`/`do`, `sections`, `single`, `workshare`. Safe **only** when subsequent statements up to the next barrier do not read data written by other threads in the `nowait` construct (or both `for` loops share identical `schedule(static)` bounds on the same team). |
| `#pragma omp atomic [clause]` | **Fastest** (`lock xadd` / `cmpxchg` hardware instruction) | Clauses: `update` *(default: `x += v`)*, `read` (`v = x`), `write` (`x = v`), `capture` (`v = ++x`). Supports `seq_cst`, `acq_rel`, `release`, `acquire`, `relaxed` (OpenMP 5.0+). Applies strictly to scalar single-location updates. |
| `#pragma omp critical [(name)]` | Medium–High (global mutex!) | Unnamed `critical` blocks share **one single global lock across the entire binary**! Always name independent critical regions (`critical(log_lock)`) and keep them off hot inner loops. |
| `omp_lock_t` (`omp_init_lock`, `omp_set_lock`, `omp_test_lock`, `omp_unset_lock`, `omp_destroy_lock`) | Fine-grained per-object lock | Enables per-bucket hash table or graph-vertex locking impossible with static `critical(name)` labels. |
| `#pragma omp flush [(list)]` | Compiler + CPU memory fence | Implicit at barriers, `critical`, `ordered`, task scheduling points, and `seq_cst`/`acq_rel` atomics. Avoid hand-rolled flag-spin loops without `atomic read`/`write` + memory ordering. |

### Explicit Tasking & Data-Flow Dependencies (`task` / `depend`)

Use explicit tasks inside `#pragma omp parallel` -> `#pragma omp single` so one thread enqueues dynamic work (tree/graph traversal, recursive divide-and-conquer, tiled Cholesky/LU) while all threads in the team steal and execute ready tasks:

```cpp
// Tiled 2D wavefront solver with automatic OpenMP task-DAG dependencies (no manual barriers!)
#pragma omp parallel
{
    #pragma omp single
    {
        for (int tb = 0; tb < num_steps; ++tb) {
            for (int ty = 1; ty <= tiles_y; ++ty) {
                for (int tx = 1; tx <= tiles_x; ++tx) {
                    #pragma omp task firstprivate(tx, ty) \
                        depend(in:    tile[ty - 1][tx], tile[ty][tx - 1]) \
                        depend(inout: tile[ty][tx])
                    {
                        update_tile(tile, tx, ty);
                    }
                }
            }
        }
        // Implicit taskgroup/barrier at end of `single` (or use `#pragma omp taskwait` for direct children,
        // `#pragma omp taskgroup` for an entire recursive task subtree).
    }
}
```

* **`#pragma omp taskwait`**: Waits **only** for direct child tasks spawned by the current task (does *not* wait for grandchildren unless each child also executes `taskwait` - wrap recursive trees in **`#pragma omp taskgroup`** instead!).
* **Capture Warning inside `task`**: Scalar locals referenced inside a `task` without explicit clauses default to **`firstprivate`** (snapshot by value), whereas variables already `shared` in the enclosing `parallel` region remain **`shared`**! Ensure referenced stack variables outlive the task's completion (`taskwait` / `taskgroup` before the stack frame returns!).

### Recursive Divide-and-Conquer with `taskgroup` & `final` Cutoff

Always include a serial cutoff (`final(n <= kCutoff)` or plain `if`) on recursive task trees so leaf calls do not allocate millions of tiny OpenMP task descriptors:

```cpp
#include <algorithm>
#include <omp.h>

void parallel_mergesort_rec(double* arr, double* tmp, std::ptrdiff_t lo, std::ptrdiff_t hi) {
    constexpr std::ptrdiff_t kSerialCutoff = 4096;
    if (hi - lo <= kSerialCutoff) {
        std::sort(arr + lo, arr + hi);
        return;
    }
    const std::ptrdiff_t mid = lo + (hi - lo) / 2;

    #pragma omp task shared(arr, tmp) firstprivate(lo, mid)
    parallel_mergesort_rec(arr, tmp, lo, mid);

    #pragma omp task shared(arr, tmp) firstprivate(mid, hi)
    parallel_mergesort_rec(arr, tmp, mid, hi);

    #pragma omp taskwait // Wait for both child halves before merging
    std::merge(arr + lo, arr + mid, arr + mid, arr + hi, tmp + lo);
    std::copy(tmp + lo, tmp + hi, arr + lo);
}

void parallel_mergesort(double* arr, double* tmp, std::ptrdiff_t n) {
    #pragma omp parallel default(none) shared(arr, tmp, n)
    {
        #pragma omp single
        {
            #pragma omp taskgroup
            parallel_mergesort_rec(arr, tmp, 0, n);
        }
    }
}
```

### Common OpenMP Bug Checklist

| Bug Pattern | Root Cause | Fix |
| :--- | :--- | :--- |
| Wrong results when `OMP_NUM_THREADS > 1`, differs per run | Shared scalar temporary or missing `reduction(+:acc)` | Add `default(none)` and classify every variable (`private`, `firstprivate`, `reduction`). |
| Garbage initial value inside parallel region | Used `private(x)` expecting outer value of `x` | Replace `private(x)` with `firstprivate(x)`. |
| Deadlock inside parallel block | `#pragma omp barrier` placed inside `if (...)`, `master`/`masked`, or `single` | Move `barrier` outside conditional branches so all team threads encounter it. |
| Corrupt boundary reads between consecutive `#pragma omp for` loops | First loop marked `nowait` while second loop reads neighbor indices `i - 1` / `i + 1` | Remove `nowait` so the implicit exit barrier completes all neighbor writes first. |
| Slowdown with `OMP_NUM_THREADS = 32` vs. `4` | False sharing on adjacent array slots, unnamed global `critical`, or `schedule(dynamic, 1)` atomic contention | Accumulate into private scalars/`reduction`, name independent locks or use `omp_lock_t`, and increase chunk size (`dynamic, 64`). |

### `atomic capture` Compaction & Per-Bucket `omp_lock_t` Examples

```cpp
#include <omp.h>
#include <vector>

// 1. Lock-free parallel stream compaction using `#pragma omp atomic capture`
int compact_active_particles(const double* energy, double threshold, int n, int* out_indices) {
    int count = 0;
    #pragma omp parallel for default(none) shared(energy, threshold, n, out_indices, count)
    for (int i = 0; i < n; ++i) {
        if (energy[i] >= threshold) {
            int slot = 0;
            #pragma omp atomic capture
            slot = count++; // Atomically reserves unique output slot
            out_indices[slot] = i;
        }
    }
    return count;
}

// 2. Fine-grained striped locking with `omp_lock_t` (avoids single global `critical` bottleneck)
struct StripedAdjacencyGraph {
    std::vector<std::vector<int>> adj;
    std::vector<omp_lock_t>       locks;

    explicit StripedAdjacencyGraph(int num_vertices)
        : adj(num_vertices), locks(num_vertices) {
        for (auto& lk : locks) omp_init_lock(&lk);
    }
    ~StripedAdjacencyGraph() {
        for (auto& lk : locks) omp_destroy_lock(&lk);
    }
    void add_directed_edge(int u, int v) {
        omp_set_lock(&locks[u]);
        adj[u].push_back(v);
        omp_unset_lock(&locks[u]);
    }
};
```

---

## 6. Hybrid MPI + OpenMP & Accelerator Target Offload

### Safe `MPI_THREAD_FUNNELED` Halo Exchange Inside a Persistent OpenMP Region

Keeping a single outer `#pragma omp parallel` open across solver iterations avoids repeated fork/join thread-pool wakeups. Because `#pragma omp masked` (`master`) has **no** implicit entry or exit barrier, surround MPI communication with explicit `#pragma omp barrier` calls:

```cpp
// Requires MPI_Init_thread(..., MPI_THREAD_FUNNELED, &provided)
#pragma omp parallel default(none) shared(u, u_next, left_ghost, right_ghost, nx, ny, steps, comm, west, east, col_type)
{
    for (int step = 0; step < steps; ++step) {
        // 1. Ensure all threads finished writing boundary columns in previous step
        #pragma omp barrier

        // 2. Only the thread that called MPI_Init_thread calls MPI under MPI_THREAD_FUNNELED
        #pragma omp masked
        {
            MPI_Sendrecv(&u[1],      1, col_type, west, 10,
                         right_ghost, ny, MPI_DOUBLE, east, 10, comm, MPI_STATUS_IGNORE);
            MPI_Sendrecv(&u[nx - 2], 1, col_type, east, 11,
                         left_ghost,  ny, MPI_DOUBLE, west, 11, comm, MPI_STATUS_IGNORE);
        }

        // 3. Wait until primary thread finishes updating ghost buffers, then copy halos into u's boundary columns
        #pragma omp barrier
        #pragma omp for schedule(static)
        for (int j = 1; j < ny - 1; ++j) {
            u[j * nx + 0]      = left_ghost[j];
            u[j * nx + nx - 1] = right_ghost[j];
        }

        // 4. All threads compute next stencil state (reads received halos stored in u boundaries)
        #pragma omp for schedule(static)
        for (int j = 1; j < ny - 1; ++j) {
            for (int i = 1; i < nx - 1; ++i) {
                u_next[j * nx + i] = 0.25 * (u[j * nx + i - 1] + u[j * nx + i + 1]
                                           + u[(j - 1) * nx + i] + u[(j + 1) * nx + i]);
            }
        } // Implicit barrier at end of `#pragma omp for`

        #pragma omp single
        std::swap(u, u_next); // Implicit barrier at end of `#pragma omp single`
    }
}
```

### GPU / Accelerator Offload Quick Reference (OpenMP 4.5 / 5.x)

| Directive / Clause | Purpose |
| :--- | :--- |
| `#pragma omp target data map(to: a[0:N]) map(from: c[0:N])` | Allocates persistent device buffers across multiple kernel launches without redundant PCIe/NVLink transfers. |
| `#pragma omp target teams distribute parallel for simd` | Offloads loop across GPU thread blocks (`teams distribute`) and GPU warp/wavefront lanes (`parallel for simd`). |
| `#pragma omp target update to(buf[0:N])` / `from(buf[0:N])` | Synchronizes host <-> device array slices mid-computation (for example, before an MPI halo exchange). |
| `OMP_TARGET_OFFLOAD=MANDATORY` | Forces runtime abort instead of silent host fallback when GPU offload fails (debug with `cuda-gdb` or `rocgdb` in GridLock `Preferences -> Debugger`). |

---

## 7. Debugging OpenMP in GridLock

| Workflow / Issue | How to Inspect & Resolve in GridLock |
| :--- | :--- |
| **Inspecting Logical Regions, Teams, Threads & Barriers** | Pause execution (`Pause`) and open **MPI Diagnostics -> OpenMP Inspector** (`OpenMpInspectorWidget`, backed by `libompd.so` with automatic GDB/LLDB fallback): displays the `Parallel Region -> Team -> OMP Thread` tree alongside OS TIDs, active barrier state (`AT BARRIER` vs. `ACTIVE`), and `omp task` creation backtraces. See [OpenMP OMPD Inspector](../OpenMP-OMPD-Inspector.md). |
| **Collapsing Compiler Runtime Frames (`GOMP_parallel` / `__kmp_fork_call`)** | Check **`Hide OMP`** in the **Call Stack** dock header to collapse internal `libgomp` / `libomp` trampoline frames into a compact `[N OMP runtime frames]` summary row so your outlined solver kernel (`solver._omp_fn.0`) and `main` line up cleanly. |
| **Switching Between OpenMP Worker Threads & Isolating Single-Thread Steps** | Use the **`Thread:`** selector dropdown in **Call Stack** to inspect any worker thread's private locals in **Variables** (`i`, private accumulators, `omp_get_thread_num()`). To step a single OpenMP thread without sibling threads hitting the same breakpoint repeatedly, run `set scheduler-locking step` (or `on`) in **GDB Console** - remember to reset `set scheduler-locking off` before stepping across `#pragma omp barrier`! |
| **Diagnosing Barrier Hangs** | In **OpenMP Inspector** (or `thread apply all bt` in **GDB Console**), compare threads marked `AT BARRIER` (`GOMP_barrier` / `__kmp_barrier`) against the active thread(s) stuck in an infinite loop, deadlocked `omp_set_lock`, or divergent conditional barrier. |
| **Catching Shared-Variable Data Races** | Compile with `-fopenmp -fsanitize=thread -g -O1` to detect unsynchronized read/write pairs with exact double stack traces, or set a hardware data watchpoint (**Variables -> Add Data Watchpoint**, or `Execution Control Center` `Ctrl+Shift+B`) to trap the exact thread and instruction mutating a shared cell. |
| **Hybrid MPI + OpenMP Debugging** | Combine **Server Rack** (select MPI rank $0 \dots P-1$) with **Call Stack -> Thread** and **OpenMP Inspector** (select OpenMP thread $0 \dots T-1$ inside that rank). Try the runnable [Hybrid MPI + OpenMP Fortran Tutorial](../Tutorial-Fortran-OpenMP.md) (`tutorial/stencil_omp.f90`). |

---

## 8. Official Specifications & Reference Cards

* [OpenMP Official Specifications & Reference Guides (OpenMP ARB)](https://www.openmp.org/specifications/) - downloadable OpenMP 4.5, 5.0, 5.1, and 5.2 specifications plus printable C/C++ and Fortran API reference cards.
* [OpenMP Examples Document (OpenMP ARB)](https://www.openmp.org/wp-content/uploads/openmp-examples-5.2.pdf) - official runnable C, C++, and Fortran examples for every directive and clause.
* [GCC `libgomp` Manual](https://gcc.gnu.org/onlinedocs/libgomp/) - GNU OpenMP runtime implementation details and `GOMP_*` environment variables.
* [LLVM `libomp` OpenMP Runtime Documentation](https://openmp.llvm.org/) - Clang/LLVM OpenMP runtime, OMPD debugging library (`libompd.so`), and `KMP_*` affinity controls.

---

## Video Tutorials & Walkthroughs

* [Introduction to OpenMP: 01 Introduction - Tim Mattson (OpenMP ARB)](https://www.youtube.com/watch?v=nE-xN4Bf8XI) - official OpenMP ARB course by Tim Mattson covering fork-join parallelism, worksharing, synchronization, and tasks.
