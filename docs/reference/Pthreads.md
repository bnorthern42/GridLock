# POSIX Threads (Pthreads) Reference

Comprehensive systems reference for low-level shared-memory concurrency on Linux and POSIX systems with **`<pthread.h>`** (`IEEE Std 1003.1-2017 / POSIX.1`), covering thread lifecycle and attributes, mutex types and lock-order deadlock prevention, condition variables and bounded work queues, read-write locks, barriers, `pthread_once`, thread-local storage, cancellation cleanup handlers, multi-threaded signal masks, and live Pthreads debugging inside GridLock.

> **Companion Reference Manuals:** [Reference Index](README.md) · [GDB](GDB.md) · [MPI](MPI.md) · [OpenMP](OpenMP.md) · [C++ (C++17/20/23)](CPP.md) · [C (C11/17/23)](C.md) · [Fortran (90–2018)](Fortran.md) · [x86-64 Assembly](ASM-x86_64.md) · [ARMv8-A Assembly](ASM-ARMv8.md)

---

## 1. Execution Model, Compilation Flags & Linux Thread Mapping

Every POSIX thread (`pthread_t`) inside a process shares the **virtual address space** (`.text`, `.rodata`, `.data`, `.bss`, heap allocations, open file descriptors, working directory, and process-wide signal dispositions), while owning a **private stack**, **register set** (`rip`/`pc`, `rsp`/`sp`, GPRs, SIMD registers), **`errno`**, **thread-local storage (`tls`)**, and **per-thread signal mask**. On Linux (`glibc` NPTL / `musl`), each `pthread_t` maps `1:1` to a kernel schedulable task (Lightweight Process `LWP` / `TID` created via `clone(CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD)`).

### Compilation & Sanitizer Flags

> [!IMPORTANT]
> Always compile **and** link with **`-pthread`** (not bare `-lpthread`): `-pthread` defines `_REENTRANT` for preprocessor headers and links the POSIX thread runtime cleanly across GCC and Clang (since `glibc 2.34`, `libpthread` is integrated directly into `libc.so.6`, while `-pthread` remains the portable driver flag).

```bash
# Debug build with full DWARF macro & frame-pointer info
gcc   -std=c17   -D_POSIX_C_SOURCE=200809L -pthread -g3 -O0 -fno-omit-frame-pointer pool.c   -o pool
g++   -std=c++23 -pthread -g3 -O0 -fno-omit-frame-pointer pool.cpp -o pool

# ThreadSanitizer (TSan) build for data-race, lock-order-inversion, and thread-leak detection
gcc   -std=c17   -D_POSIX_C_SOURCE=200809L -pthread -fsanitize=thread -g -O1 -fno-omit-frame-pointer pool.c -o pool_tsan
```

* **Return-Value Convention:** Unlike classic UNIX syscalls that return `-1` and set global `errno`, **`pthread_*` functions return `0` on success and a positive `<errno.h>` error code (`EINVAL`, `EBUSY`, `EDEADLK`, `ETIMEDOUT`, `EAGAIN`, `ESRCH`) directly** without modifying `errno`! Pass the returned `rc` directly to `strerror(rc)`.

---

## 2. Thread Lifecycle, Attributes & Naming

### Lifecycle Primitives

| Function | Signature | Semantics & Ownership Rules |
| :--- | :--- | :--- |
| `pthread_create` | `int pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*start_routine)(void *), void *arg)` | Spawns a new thread executing `start_routine(arg)`. Pass `NULL` for default joinable attributes. |
| `pthread_join` | `int pthread_join(pthread_t thread, void **retval)` | Blocks until `thread` terminates, retrieves its `void*` return value (pass `NULL` to ignore), and **reclaims its stack/TCB**. Joining the same `pthread_t` twice or joining a detached thread is **undefined behavior**! |
| `pthread_detach` | `int pthread_detach(pthread_t thread)` | Marks `thread` so its kernel and user-space stack resources are freed automatically on exit without `pthread_join`. **Every created thread must be either joined or detached**, or its `8 MiB` virtual stack mapping leaks! |
| `pthread_exit` | `_Noreturn void pthread_exit(void *retval)` | Terminates the calling thread cleanly and runs registered `pthread_cleanup_push` handlers and `pthread_key_t` destructors. Returning `val` from `start_routine` is equivalent to `pthread_exit(val)` (whereas returning from `main()` terminates **all** threads via `exit()`!). |
| `pthread_self` | `pthread_t pthread_self(void)` | Returns the opaque `pthread_t` handle of the calling thread. |
| `pthread_equal` | `int pthread_equal(pthread_t t1, pthread_t t2)` | Returns non-zero if `t1` and `t2` refer to the same thread (`pthread_t` may be a struct or pointer; never compare with `==`!). |

### Thread Attributes (`pthread_attr_t`) & Linux Affinity/Naming

| Attribute / Helper | Usage | Purpose |
| :--- | :--- | :--- |
| `pthread_attr_init` / `destroy` | `pthread_attr_init(&attr)` ... `pthread_attr_destroy(&attr)` | Initializes/frees attribute object (safe to destroy right after `pthread_create`). |
| `pthread_attr_setstacksize` | `pthread_attr_setstacksize(&attr, 16 * 1024 * 1024)` | Overrides default thread stack size (typically `8 MiB` on x86-64 `glibc`, `128 KiB` on `musl` Alpine!). |
| `pthread_attr_setdetachstate` | `PTHREAD_CREATE_JOINABLE` *(default)* or `PTHREAD_CREATE_DETACHED` | Spawns a thread already detached so a fast-exiting thread cannot race ahead of a post-create `pthread_detach()`. |
| `pthread_setname_np` *(Linux `_GNU_SOURCE`)* | `pthread_setname_np(pthread_self(), "io_worker_0")` | Sets the 15-char thread name (`/proc/<pid>/task/<tid>/comm`), visible directly in GridLock's **Call Stack -> Thread** dropdown, `htop`, and GDB `info threads`! |
| `pthread_setaffinity_np` *(Linux `_GNU_SOURCE`)* | `CPU_ZERO(&cpuset); CPU_SET(core, &cpuset); pthread_setaffinity_np(th, sizeof(cpuset), &cpuset);` | Pins a worker thread to specific hardware CPU core(s) for deterministic cache/NUMA locality. |

### Argument-Passing Idiom (Avoiding the Loop-Index Address Race)

> [!CAUTION]
> **Never pass `&i` (the address of a loop counter) as `arg` to `pthread_create`!** By the time the new thread dereferences `*(int*)arg`, the parent loop has incremented `i` (or exited the scope, causing stack use-after-return). Give each thread its own dedicated struct element in an array that outlives `pthread_join`:

```c
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int         worker_id;
    const double *data;
    size_t      begin;
    size_t      end;
    double      partial_sum; // Written exclusively by this worker (pad/align if written in inner loop!)
} WorkerCtx;

static void *sum_slice_worker(void *raw_arg) {
    WorkerCtx *ctx = (WorkerCtx *)raw_arg;

    char name[16];
    snprintf(name, sizeof(name), "sum_worker_%d", ctx->worker_id);
    pthread_setname_np(pthread_self(), name);

    double acc = 0.0; // Accumulate in register/stack scalar to avoid cache-line false sharing!
    for (size_t i = ctx->begin; i < ctx->end; ++i) {
        acc += ctx->data[i];
    }
    ctx->partial_sum = acc;
    return ctx;
}

double parallel_sum(const double *arr, size_t n, int num_threads) {
    pthread_t *threads = calloc((size_t)num_threads, sizeof(*threads));
    WorkerCtx *ctxs    = calloc((size_t)num_threads, sizeof(*ctxs));
    const size_t chunk = (n + (size_t)num_threads - 1) / (size_t)num_threads;

    for (int t = 0; t < num_threads; ++t) {
        size_t b = (size_t)t * chunk;
        size_t e = (b + chunk < n) ? (b + chunk) : n;
        if (b > n) b = e = n;
        ctxs[t] = (WorkerCtx){.worker_id = t, .data = arr, .begin = b, .end = e, .partial_sum = 0.0};

        const int rc = pthread_create(&threads[t], NULL, sum_slice_worker, &ctxs[t]);
        if (rc != 0) {
            fprintf(stderr, "pthread_create(%d) failed: %s\n", t, strerror(rc));
            exit(EXIT_FAILURE);
        }
    }

    double total = 0.0;
    for (int t = 0; t < num_threads; ++t) {
        pthread_join(threads[t], NULL);
        total += ctxs[t].partial_sum;
    }
    free(ctxs);
    free(threads);
    return total;
}
```

---

## 3. Mutexes & Lock-Hierarchy Deadlock Prevention

### Mutex Initialization & Operations (`pthread_mutex_t`)

* **Static initializer** (for file-scope or `static` mutexes with default attributes):
  `static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;`
* **Dynamic initialization** (for heap structs or custom `pthread_mutexattr_t` types):
  `pthread_mutex_init(&m, &attr)` ... `pthread_mutex_destroy(&m)` (never `memcpy` a `pthread_mutex_t` - copying a mutex by value is undefined behavior!).

| Function | Signature | Behavior |
| :--- | :--- | :--- |
| `pthread_mutex_lock` | `(pthread_mutex_t *mutex)` | Acquires `mutex`, blocking via Linux `futex(2)` only on contention (uncontended fast path is a single user-space atomic `cmpxchg`). |
| `pthread_mutex_trylock` | `(pthread_mutex_t *mutex)` | Non-blocking acquire; returns `0` if locked or `EBUSY` immediately if already held. |
| `pthread_mutex_timedlock` | `(pthread_mutex_t *mutex, const struct timespec *abstime)` | Waits until absolute **`CLOCK_REALTIME`** deadline `abstime`; returns `ETIMEDOUT` on expiry (`pthread_mutex_clocklock` accepts `CLOCK_MONOTONIC` in POSIX.1-2024 / `glibc 2.30+`). |
| `pthread_mutex_unlock` | `(pthread_mutex_t *mutex)` | Releases `mutex` with release memory semantics. Must be called by the owning thread! |

### Mutex Type Attributes (`pthread_mutexattr_settype`)

| Type Constant | Relock by Same Thread | Unlock by Non-Owner / Unlocked | Recommended Use |
| :--- | :--- | :--- | :--- |
| `PTHREAD_MUTEX_DEFAULT` / `NORMAL` | **Self-deadlock** (or UB) | **Undefined behavior** | Production fast path once locking invariants are verified. |
| `PTHREAD_MUTEX_ERRORCHECK` | Returns **`EDEADLK`** | Returns **`EPERM`** | **Debug & testing builds** - catches self-deadlocks and foreign unlocks deterministically! |
| `PTHREAD_MUTEX_RECURSIVE` | Increments recursion count (`unlock` matching times) | Returns **`EPERM`** | Legacy re-entrant callbacks (avoid pairing with `pthread_cond_wait` - `cond_wait` only unwinds 1 lock level!). |

* **Process-Shared & Robust Mutexes** (for `mmap` / `shm_open` shared memory across MPI ranks on the same node): set `pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED)` and `pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST)` so if a peer process crashes while holding the lock, the next waiter receives **`EOWNERDEAD`** instead of hanging forever (recover state and call `pthread_mutex_consistent(&m)`).

### Lock-Hierarchy Ordering Rule (Preventing AB-BA Deadlocks)

Whenever an operation must hold two or more mutexes simultaneously (for example, transferring particles between mesh cell `A` and cell `B`), **always acquire locks in a globally consistent total order** (such as ascending struct ID or `uintptr_t` address):

```c
void transfer_between_cells(MeshCell *a, MeshCell *b, Particle p) {
    if (a == b) return;
    MeshCell *first  = ((uintptr_t)a < (uintptr_t)b) ? a : b;
    MeshCell *second = ((uintptr_t)a < (uintptr_t)b) ? b : a;

    pthread_mutex_lock(&first->lock);
    pthread_mutex_lock(&second->lock);
    // Safe critical section touching both *a and *b; AB-BA cycle is impossible!
    remove_particle(a, p.id);
    insert_particle(b, p);
    pthread_mutex_unlock(&second->lock);
    pthread_mutex_unlock(&first->lock);
}
```

---

## 4. Condition Variables & Bounded Work Queue Pattern

A **condition variable** (`pthread_cond_t`) lets threads sleep with zero CPU spin until a shared predicate protected by a companion `pthread_mutex_t` becomes true.

### Mandatory Condition-Variable Rules

1. **Always check the predicate inside a `while (!predicate)` loop, NEVER an `if`!** POSIX explicitly permits **spurious wakeups** (a thread returning from `pthread_cond_wait` even though no thread signaled, or another consumer stealing the item before the awakened thread reacquires `mutex`).
2. **Always mutate the shared predicate while holding the same `mutex`** used by `pthread_cond_wait(&cond, &mutex)`. Otherwise, a signal sent between a consumer's predicate check and its entry into `pthread_cond_wait` is **lost forever** (missed-wakeup hang).
3. **`signal` vs. `broadcast`:**
   * `pthread_cond_signal(&cond)` wakes **at least one** waiting thread (use when all waiters wait for the exact same condition and one item enables one waiter).
   * `pthread_cond_broadcast(&cond)` wakes **all** waiting threads (required when shutting down a pool, changing a state phase, or when waiters wait on distinct predicates sharing one `cond`).
4. **Monotonic Timed Waits:** By default, `pthread_cond_timedwait` uses wall-clock `CLOCK_REALTIME` (vulnerable to NTP jumps). Configure **`CLOCK_MONOTONIC`** via `pthread_condattr_setclock`:

```c
// Complete Thread-Safe Bounded Work Queue with Monotonic Timed Wait & Graceful Shutdown
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define QUEUE_CAP 64

typedef struct {
    void           *items[QUEUE_CAP];
    size_t          head;
    size_t          tail;
    size_t          count;
    bool            closed;
    pthread_mutex_t mtx;
    pthread_cond_t  not_empty;
    pthread_cond_t  not_full;
} BoundedQueue;

void bq_init(BoundedQueue *q) {
    *q = (BoundedQueue){0};
    pthread_mutex_init(&q->mtx, NULL);

    pthread_condattr_t cattr;
    pthread_condattr_init(&cattr);
    pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    pthread_cond_init(&q->not_empty, &cattr);
    pthread_cond_init(&q->not_full,  &cattr);
    pthread_condattr_destroy(&cattr);
}

bool bq_push(BoundedQueue *q, void *item) {
    pthread_mutex_lock(&q->mtx);
    while (q->count == QUEUE_CAP && !q->closed) {
        pthread_cond_wait(&q->not_full, &q->mtx);
    }
    if (q->closed) {
        pthread_mutex_unlock(&q->mtx);
        return false;
    }
    q->items[q->tail] = item;
    q->tail = (q->tail + 1) % QUEUE_CAP;
    q->count++;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->mtx);
    return true;
}

bool bq_pop(BoundedQueue *q, void **out_item) {
    pthread_mutex_lock(&q->mtx);
    while (q->count == 0 && !q->closed) {
        pthread_cond_wait(&q->not_empty, &q->mtx);
    }
    if (q->count == 0 && q->closed) {
        pthread_mutex_unlock(&q->mtx);
        return false; // Drained & closed cleanly
    }
    *out_item = q->items[q->head];
    q->head = (q->head + 1) % QUEUE_CAP;
    q->count--;
    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->mtx);
    return true;
}

void bq_close(BoundedQueue *q) {
    pthread_mutex_lock(&q->mtx);
    q->closed = true;
    pthread_cond_broadcast(&q->not_empty); // Wake ALL blocked consumers
    pthread_cond_broadcast(&q->not_full);  // Wake ALL blocked producers
    pthread_mutex_unlock(&q->mtx);
}
```

---

## 5. Read-Write Locks, Barriers, `pthread_once` & Thread-Local Storage

### Read-Write Locks (`pthread_rwlock_t`), Spinlocks & Barriers

| Primitive | Key Functions | Semantics & Caveats |
| :--- | :--- | :--- |
| **`pthread_rwlock_t`** | `pthread_rwlock_init`, `rdlock`, `tryrdlock`, `wrlock`, `trywrlock`, `unlock`, `destroy` (`PTHREAD_RWLOCK_INITIALIZER`) | Allows concurrent readers or one exclusive writer. Higher atomic book-keeping overhead than `pthread_mutex_t` - only beneficial when read critical sections are **long** and writes are rare (`< 5%`). Under default `glibc` reader-preference, continuous readers can **starve writers** unless `pthread_rwlockattr_setkind_np(&a, PTHREAD_RWLOCK_PREFER_WRITER_NONRECURSIVE_NP)` is set. |
| **`pthread_spinlock_t`** | `pthread_spin_init(&s, PTHREAD_PROCESS_PRIVATE)`, `pthread_spin_lock`, `unlock`, `destroy` | Busy-waits on CPU without `futex` sleep. **Dangerous if threads exceed physical cores**: spinning while the lock holder is preempted causes catastrophic priority/preemption convoys! Reserve strictly for sub-microsecond critical sections on pinned cores. |
| **`pthread_barrier_t`** | `pthread_barrier_init(&b, NULL, count)`, `pthread_barrier_wait(&b)`, `pthread_barrier_destroy(&b)` | Reusable $N$-thread rendezvous barrier. On each phase, `count - 1` threads receive `0` and **exactly one** thread receives **`PTHREAD_BARRIER_SERIAL_THREAD`** (ideal for swapping double buffers or printing step summaries!). |
| **`pthread_once_t`** | `static pthread_once_t flag = PTHREAD_ONCE_INIT; pthread_once(&flag, init_fn);` | Guarantees `init_fn()` runs **exactly once** across all threads before any caller proceeds (C equivalent of C++11 static local initialization / `std::call_once`). |

### Thread-Local Storage (`_Thread_local` vs. `pthread_key_t`)

| Mechanism | Syntax | Destructor on Thread Exit? | Speed & Best Fit |
| :--- | :--- | :---: | :--- |
| **C11 `_Thread_local` / C23 `thread_local`** | `_Thread_local uint64_t rng_state = 1;` | No (plain C POD) | **Fastest** (`%fs:offset` on x86-64, `tpidr_el0` on ARMv8-A - single instruction!). |
| **C++11 `thread_local`** | `thread_local ScratchBuffer tls_buf;` | **Yes** (C++ RAII destructor runs on thread exit) | **Fastest + RAII cleanup** for C++23 codebases. |
| **POSIX `pthread_key_t`** | `pthread_key_create(&key, free_fn)` + `pthread_setspecific` / `pthread_getspecific` | **Yes** (`void (*dtor)(void*)` invoked automatically if value $\neq \text{NULL}$) | Dynamic C libraries needing per-thread heap buffer cleanup on thread exit. |

### Iterative Phase Synchronization with `pthread_barrier_t` & `pthread_once`

`pthread_barrier_wait` returns **`PTHREAD_BARRIER_SERIAL_THREAD`** to exactly one participating thread at each barrier phase and `0` to all other threads, allowing pointer swaps or convergence checks without an extra mutex:

```c
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

static pthread_once_t g_tls_once = PTHREAD_ONCE_INIT;
static pthread_key_t  g_scratch_key;

static void init_scratch_key(void) {
    pthread_key_create(&g_scratch_key, free); // Automatically calls free(ptr) on thread exit!
}

typedef struct {
    double           **u_curr;
    double           **u_next;
    size_t             n;
    int                steps;
    pthread_barrier_t *bar;
} PhaseShared;

typedef struct {
    int          tid;
    int          nthreads;
    PhaseShared *shared;
} PhaseWorkerArg;

static void *jacobi_phase_worker(void *raw) {
    PhaseWorkerArg *arg = (PhaseWorkerArg *)raw;
    PhaseShared    *sh  = arg->shared;

    pthread_once(&g_tls_once, init_scratch_key);
    double *scratch = malloc(256 * sizeof(double));
    pthread_setspecific(g_scratch_key, scratch);

    const size_t inner = sh->n - 2;
    const size_t chunk = (inner + (size_t)arg->nthreads - 1) / (size_t)arg->nthreads;
    const size_t i0 = 1 + (size_t)arg->tid * chunk;
    const size_t i1 = (i0 + chunk < sh->n - 1) ? (i0 + chunk) : (sh->n - 1);

    for (int step = 0; step < sh->steps; ++step) {
        double *u = *sh->u_curr;
        double *w = *sh->u_next;
        for (size_t i = i0; i < i1; ++i) {
            w[i] = 0.5 * (u[i - 1] + u[i + 1]);
        }

        // Phase 1 barrier: wait until all threads finish writing u_next
        if (pthread_barrier_wait(sh->bar) == PTHREAD_BARRIER_SERIAL_THREAD) {
            double *tmp = *sh->u_curr;
            *sh->u_curr = *sh->u_next;
            *sh->u_next = tmp;
        }
        // Phase 2 barrier: wait until serial thread finishes swapping pointers!
        pthread_barrier_wait(sh->bar);
    }
    return NULL; // g_scratch_key destructor frees `scratch` automatically
}
```

### POSIX Semaphores (`<semaphore.h>`) vs. Mutex + Condition Variable

| Feature | `pthread_mutex_t` + `pthread_cond_t` | POSIX `sem_t` (`sem_init`, `sem_wait`, `sem_post`) |
| :--- | :--- | :--- |
| **Ownership** | Strict thread ownership (only lock holder may `unlock`) | **No owner** - Thread A can `sem_wait` and Thread B (or an ISR/signal handler!) can `sem_post`. |
| **Async-Signal-Safe?** | **No** (`pthread_cond_signal` is *not* async-signal-safe!) | **`sem_post()` IS async-signal-safe** (`man 7 signal-safety`) - safe inside a POSIX signal handler! |
| **Arbitrary Compound Predicates** | **Native** (`while (!(q->count > 0 \|\| q->closed))`) | Awkward (tracks only a single non-negative integer token count). |

---

## 6. Cancellation, Cleanup Handlers, Signals & `fork()` Hazards

### Cooperative Cancellation & Cleanup Stack

* **Never kill a thread asynchronously (`PTHREAD_CANCEL_ASYNCHRONOUS`) while it may hold mutexes or `malloc` heap locks!** Keep default **`PTHREAD_CANCEL_DEFERRED`** (cancellation occurs only at defined POSIX cancellation points such as `pthread_cond_wait`, `read`, `write`, `nanosleep`, or `pthread_testcancel()`), and push lock-release handlers whenever cancelling across a `pthread_cond_wait`:
  ```c
  static void unlock_mutex_cleanup(void *arg) {
      pthread_mutex_unlock((pthread_mutex_t *)arg);
  }

  pthread_mutex_lock(&mtx);
  pthread_cleanup_push(unlock_mutex_cleanup, &mtx);
  while (!ready) {
      pthread_cond_wait(&cond, &mtx); // Cancellation point: reacquires mtx, then runs cleanup!
  }
  pthread_cleanup_pop(/*execute=*/1); // Unlocks mtx cleanly on normal path too
  ```

### Multi-Threaded POSIX Signal Handling (`pthread_sigmask` + `sigwait`)

In POSIX, signal dispositions (`sigaction`) are **process-wide**, while signal masks (`pthread_sigmask`) are **per-thread** (inherited across `pthread_create`). An asynchronous signal (`SIGINT`, `SIGTERM`, `SIGUSR1`) sent to the process is delivered to **an arbitrary thread** that has not blocked it, interrupting blocking syscalls (`EINTR`) and restricting handlers strictly to async-signal-safe functions (`man 7 signal-safety`).

**Production Pattern:** Block asynchronous signals in `main()` **before** spawning any worker threads, and dedicate a single thread to synchronously await them via `sigwait()` (where mutexes, logging, and condition broadcasts are 100% safe!):

```c
sigset_t mask;
sigemptyset(&mask);
sigaddset(&mask, SIGINT);
sigaddset(&mask, SIGTERM);
sigaddset(&mask, SIGUSR1);
pthread_sigmask(SIG_BLOCK, &mask, NULL); // Inherited by all subsequently created threads!

// Inside dedicated signal_watcher thread:
int sig = 0;
while (sigwait(&mask, &sig) == 0) {
    if (sig == SIGINT || sig == SIGTERM) {
        bq_close(&work_queue); // Safe to lock mutexes and broadcast here!
        break;
    }
}
```
*(Never block synchronous hardware-fault signals `SIGSEGV`, `SIGBUS`, `SIGFPE`, or `SIGILL` - blocking a hardware trap causes undefined behavior!)*

### The Multi-Threaded `fork()` Hazard

Calling `fork()` inside a multi-threaded process **clones ONLY the calling thread** in the child process! Any mutex (`malloc` arena lock, `stdio` lock, `syslog` lock, or user `pthread_mutex_t`) held by another thread at the instant of `fork()` stays **permanently locked with no owner thread** in the child!
* **Fix:** Prefer **`posix_spawn()`** over `fork() + exec*()`, or only invoke async-signal-safe functions between `fork()` and `execve()`.

---

## 7. Debugging Pthreads in GridLock

| Scenario | Workflow in GridLock |
| :--- | :--- |
| **Inspecting All Threads & Switching Frames** | Pause execution (`Pause`) and use the **`Thread:`** dropdown in the **Call Stack** dock (shows LWP TID, thread name from `pthread_setname_np`, and top function). Selecting any thread updates **Call Stack**, **Variables**, **Registers**, and **SourceCodeView** immediately. In **GDB Console**, run `info threads` or `thread apply all bt`. |
| **Tracing Deadlocked Mutex Wait Chains (AB-BA)** | When threads block inside `__lll_lock_wait` / `pthread_mutex_lock`, select frame `#1` or `#2` (your caller passing `&mtx`) in **Call Stack** and expand `mtx.__data` in **Variables** (or run `print mtx.__data.__owner` in **GDB Console**): on Linux `glibc` NPTL, **`__data.__owner` stores the exact kernel LWP TID of the thread currently holding that mutex!** Match that LWP ID in `info threads` / **Call Stack -> Thread** to jump straight to the culprit holder (and repeat if it is waiting on a second mutex!). |
| **Stepping One Thread Without Sibling Interference** | By default (`scheduler-locking off`), stepping one thread resumes all threads. Run `set scheduler-locking step` (or `on`) in **GDB Console** (or configure execution policy in **Execution Control Center** `Ctrl+Shift+B`) to step a single thread deterministically - turn it `off` before stepping into `pthread_cond_wait`, `pthread_join`, or `pthread_barrier_wait`! |
| **Thread-Specific Breakpoints & Watchpoints** | In **GDB Console**, bind a breakpoint to one GDB thread (`break worker.c:88 thread 3`), or attach a hardware **Write / Access Watchpoint** (`Variables -> Add Data Watchpoint`) to catch unsynchronized writes to shared struct fields. |
| **Quieting `SIGUSR1`/`SIGPIPE` During Debugging** | Open **Debug -> Signals & Catchpoints...** (`Ctrl+Alt+S`) and uncheck **Stop** for `SIGUSR1`/`SIGUSR2`/`SIGPIPE` (or click **HPC Quiet Defaults**) so custom thread heartbeats and broken socket writes pass through without halting GDB. |
| **Detecting Data Races & Lock-Order Inversions** | Build with `-fsanitize=thread -g -O1`: TSan catches concurrent unsynchronized memory accesses **even if they do not collide on the exact cycle**, and flags potential AB-BA lock-order inversions before they ever deadlock in production! |

---

## 8. Official Standards & Man Pages

* [POSIX.1-2017 (`<pthread.h>`) Specification - The Open Group](https://pubs.opengroup.org/onlinepubs/9699919799/basedefs/pthread.h.html) - normative standard for all `pthread_*` APIs and memory-synchronization guarantees.
* [Linux `pthreads(7)` Overview Man Page](https://man7.org/linux/man-pages/man7/pthreads.7.html) - Linux NPTL implementation details, thread IDs (`gettid`), cancellation points, and signal semantics (`Press F1` or open GridLock's **Reference Manual -> Man Pages** to search `pthread_create`, `pthread_mutex_lock`, `pthread_cond_wait`, and `pthreads` offline!).
* [LLNL POSIX Threads Programming Tutorial](https://hpc-tutorials.llnl.gov/posix/) - classic systems guide with C examples and thread-safety checklists.
* [Clang / GCC ThreadSanitizer (TSan) Documentation](https://clang.llvm.org/docs/ThreadSanitizer.html) - runtime flags (`TSAN_OPTIONS`), annotations, and race report interpretation.

---

## Video Tutorials & Walkthroughs

* [Introduction to Threads (pthreads) | C Programming Tutorial (Portfolio Courses)](https://www.youtube.com/watch?v=ldJ8WGZVXZk) - creating, joining, and passing arguments/return values with `pthread.h`.
* [POSIX Threads (pthreads) Explained | C Programming](https://www.youtube.com/watch?v=S91b0lcQZd8) - practical walkthrough of thread management, mutex synchronization, and compilation flags.
