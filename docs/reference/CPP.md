# C++ (C++17 / C++20 / C++23) Systems Reference

Authoritative engineering reference for modern **ISO C++17, C++20, and C++23** systems and HPC development, covering translation units and the One Definition Rule (ODR), value categories and move semantics, RAII ownership and non-owning views, templates and C++20 `concepts`, STL container complexity and iterator invalidation, C++11–C++20 memory-model atomics, undefined behavior hazards, and C++ binary debugging inside GridLock.

> **Companion Reference Manuals:** [Reference Index](README.md) · [C (C11/17/23)](C.md) · [Fortran (90–2018)](Fortran.md) · [GDB](GDB.md) · [MPI](MPI.md) · [OpenMP](OpenMP.md) · [POSIX Threads](Pthreads.md) · [x86-64 Assembly](ASM-x86_64.md) · [ARMv8-A Assembly](ASM-ARMv8.md)

---

## 1. Compilation Model, Translation Units, Modules & Linkage

Each `.cpp` source file-after `#include` expansion and conditional preprocessing-forms an independent **translation unit (TU)** compiled into an ELF relocatable object (`.o`), which the linker (`ld`, `lld`, `mold`) resolves against archives (`.a`) and shared objects (`.so`).

### Recommended Compiler & Diagnostic Flags (GCC / Clang)

```bash
# Interactive debugging build (full DWARF v5 + macro definitions, zero reordering)
g++ -std=c++23 -g3 -O0 -fno-omit-frame-pointer \
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow \
    solver.cpp -o solver

# Debug-friendly optimized + Sanitizer build (catches OOB, UAF, signed overflow, alignment UB)
clang++ -std=c++23 -Og -g -fno-omit-frame-pointer \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    solver.cpp -o solver_asan

# Production HPC build with debug symbols retained for GridLock / perf / STAT unwinding
g++ -std=c++23 -O3 -g -fno-omit-frame-pointer -march=x86-64-v3 -DNDEBUG \
    solver.cpp -o solver_rel
```

### Headers vs. C++20 Named Modules

| Mechanism | Syntax | Build & ODR Characteristics |
| :--- | :--- | :--- |
| **Traditional Header** | `#pragma once` + `#include "mesh.hpp"` | Textually re-parsed in every including TU; macro leakage across headers; templates/inlines emitted as weak COMDAT symbols (`.gnu.linkonce` / `STB_WEAK`) deduplicated at link time. |
| **C++20 Module Interface** | `export module mesh;` / `export class Grid { ... };` | Compiled once into a Binary Module Interface (`.gcm` / `.pcm`) + `.o`; macros inside the module never leak to importers; non-`export` entities have **module linkage** invisible outside the module. |
| **C++20 Module Import** | `import mesh;` / `import std;` (C++23) | Order-independent AST import unaffected by caller `#define` state. |
| **Global Module Fragment** | `module;` (before `export module M;`) | Isolates legacy C/POSIX `#include <mpi.h>` headers before the module declaration. |

### Storage Duration, Linkage & the One Definition Rule (ODR)

Every entity across an entire program must satisfy the **ODR**: non-inline functions and variables with external linkage must have **exactly one** definition across all TUs, while `inline` functions/variables, class definitions, and templates may appear in multiple TUs only if every token sequence and lookup meaning is identical (violating this-e.g., mismatched `-D` flags altering struct fields across TUs-is **ill-formed, no diagnostic required**).

| Specifier / Construct | Linkage | Storage Duration & Semantics |
| :--- | :--- | :--- |
| `static` (namespace scope) or `namespace { ... }` | **Internal** (`STB_LOCAL`) | Private to the enclosing TU; prevents symbol collisions across `.o` files. Prefer unnamed namespaces in C++ for types and helpers. |
| `static` (block / local scope) | None | **Static storage duration** initialized once on first dynamic pass; C++11 guarantees thread-safe initialization (`__cxa_guard_acquire`). |
| `thread_local` | Internal / External | **Thread storage duration** (`.tdata` / `.tbss`); distinct instance per OS thread (`FS:offset` on x86-64, `TPIDR_EL0` on AArch64). |
| `inline` (function or C++17 variable) | **External** (weak COMDAT) | Permits identical definitions across every including header TU; linker collapses duplicates into a single address. `constexpr` functions and `static constexpr` class data members (C++17+) are implicitly `inline`. |
| `extern "C"` | **External C ABI** | Disables Itanium C++ name mangling (`_Z...`) so C, Fortran (`bind(c)`), `dlsym`, and frozen C99 plugin vtables resolve the bare symbol name. Cannot overload functions inside `extern "C"`. |

---

## 2. Value Categories, Move Semantics & Object Lifetimes

Every C++17+ expression has a **type** (never a reference type) and belongs to one of three primary **value categories** partitioned by **identity** (has a stable memory address / glvalue) and **movability** (resources can be pilfered / rvalue):

```text
            expression
            /        \
       glvalue      rvalue
        /    \      /    \
    lvalue    xvalue    prvalue
```

| Category | Identity? | Movable? | Canonical Examples & Overload Binding |
| :--- | :---: | :---: | :--- |
| **`lvalue`** | Yes | No | Named variables (`x`, `*ptr`, `arr[i]`), string literals (`"mpi"`), functions returning `T&`, **even a named `T&&` parameter inside a function body**. Binds to `T&` and `const T&`. |
| **`xvalue`** (eXpiring) | Yes | Yes | `std::move(x)`, `static_cast<T&&>(x)`, functions returning `T&&`, member access ` Temporary().field`. Binds to `T&&` and `const T&`. |
| **`prvalue`** (pure rvalue) | No (until materialized) | Yes | Literals (`42`, `3.14`, `true`), `T{args...}`, lambdas, functions returning non-reference `T`. C++17 **guaranteed copy elision** constructs a `prvalue` directly in its target storage without moving or copying. |

### `std::move`, `std::forward`, Reference Collapsing & the Rule of 0 / 5

* **`std::move(x)` does not move anything at runtime**-it is strictly `static_cast<std::remove_reference_t<T>&&>(x)`, converting an `lvalue` into an `xvalue` so overload resolution selects a move constructor or move-assignment operator. A moved-from STL object remains in a **valid but unspecified** state (safe to destroy or reassign; unsafe to assume prior contents except where specified, such as `std::unique_ptr` becoming `nullptr`).
* **`std::forward<T>(arg)`** performs a conditional cast to `T&&` inside forwarding-reference templates (`template <class T> void f(T&& arg)`), preserving `lvalue` arguments (`T = U&` collapses `U& && -> U&`) and forwarding `rvalue` arguments (`T = U` yields `U&&`).
* **Never write `return std::move(local);`** when returning a local automatic variable of the return type by value: it inhibits Named Return Value Optimization (**NRVO**). Plain `return local;` automatically performs NRVO or an implicit move in C++17/20/23.

```cpp
#include <cstddef>
#include <utility>

// Rule of 0 (preferred): compose std::vector / std::unique_ptr / std::string and write zero special members.
// Rule of 5 (low-level resource wrapper): define or =delete all 5 special members together, mark moves noexcept
// so std::vector reallocation moves elements instead of falling back to strong-exception-guarantee copies.
class AlignedScratchBuffer {
public:
    explicit AlignedScratchBuffer(std::size_t count)
        : count_(count),
          data_(count ? static_cast<double*>(::operator new[](count * sizeof(double), std::align_val_t{64}))
                      : nullptr) {}

    ~AlignedScratchBuffer() { reset(); }

    AlignedScratchBuffer(const AlignedScratchBuffer&) = delete;
    AlignedScratchBuffer& operator=(const AlignedScratchBuffer&) = delete;

    AlignedScratchBuffer(AlignedScratchBuffer&& other) noexcept
        : count_(std::exchange(other.count_, 0)),
          data_(std::exchange(other.data_, nullptr)) {}

    AlignedScratchBuffer& operator=(AlignedScratchBuffer&& other) noexcept {
        if (this != &other) {
            reset();
            count_ = std::exchange(other.count_, 0);
            data_  = std::exchange(other.data_, nullptr);
        }
        return *this;
    }

    [[nodiscard]] double* data() noexcept { return data_; }
    [[nodiscard]] std::size_t size() const noexcept { return count_; }

private:
    void reset() noexcept {
        if (data_) ::operator delete[](data_, std::align_val_t{64});
        data_ = nullptr;
        count_ = 0;
    }
    std::size_t count_{0};
    double* data_{nullptr};
};
```

---

## 3. RAII Ownership vs. Non-Owning Views (`span`, `string_view`)

Separate **resource ownership** (who allocates and destroys memory) from **borrowing/observation** (passing contiguous slices or nullable pointers into algorithms without forcing caller container choices):

| Type (`Header`) | Ownership & Overhead | When to Use & Lifetime Invariant |
| :--- | :--- | :--- |
| `std::unique_ptr<T, D>` (`<memory>`) | **Exclusive owner** (`sizeof == sizeof(T*)` with stateless deleter) | Default heap/handle owner (`std::make_unique<T>(...)`). Custom deleter `D` wraps `fclose`, `MPI_Comm_free`, or `munmap`. |
| `std::shared_ptr<T>` (`<memory>`) | **Shared atomic ref-count** (`2 * sizeof(void*)` + control block) | Only when lifetime is genuinely shared across non-hierarchical owners (async tasks, graph nodes). Prefer `std::make_shared<T>(...)` (single allocation for object + control block). Control-block ref-count increments/decrements are atomic, **not** mutations to `*ptr` itself. |
| `std::weak_ptr<T>` (`<memory>`) | **Non-owning observer** of `shared_ptr` control block | Breaks reference cycles and implements caches; call `if (auto sp = wp.lock()) { ... }` before dereferencing. |
| `T&` / `const T&` | **Non-owning non-null** borrow | Single required object parameter whose lifetime outlives the call. |
| `T*` / `const T*` | **Non-owning nullable** borrow | Optional single object when ownership never transfers (`nullptr` valid). |
| `std::span<T, Extent>` (`<span>`, C++20) | **Non-owning `{T*, size_t}`** (`16 B` dynamic, `8 B` static extent) | Replaces `(T* ptr, size_t n)` and `const std::vector<T>&` parameters; accepts `std::vector`, `std::array`, C arrays, or sub-slices (`s.subspan(offset, count)`). |
| `std::string_view` (`<string_view>`, C++17) | **Non-owning `{const char*, size_t}`** (**not guaranteed NUL-terminated!**) | Read-only string slicing/parsing with zero heap copies. **Never** pass `sv.data()` to C APIs expecting `'\0'` (`fopen`, `printf("%s")`), and **never** return a `string_view` or `span` bound to a function-local buffer or temporary `std::string`. |

### Lifetime Trap Checklist for Views & Lambdas

```cpp
// BUG 1 - Dangling string_view into destroyed temporary std::string:
std::string_view bad = std::string{"rank_"} + "0"; // temporary destroyed at semicolon!

// FIX - Keep owning std::string alive across the view's entire scope:
const std::string owner = std::string{"rank_"} + "0";
std::string_view ok = owner;

// BUG 2 - Async/deferred lambda capturing stack locals by reference [&]:
auto make_bad_callback(int rank_id) {
    return [&rank_id]() { return rank_id; }; // DANGLING reference after return!
}

// FIX - Capture values explicitly [rank_id] (or move-init [buf = std::move(v)]):
auto make_safe_callback(int rank_id) {
    return [rank_id]() noexcept { return rank_id; };
}
```

---

## 4. Templates, `constexpr` / `consteval`, Concepts & Algebraic Vocabulary Types

### Compile-Time Evaluation Specifiers (C++17 / C++20 / C++23)

| Keyword | Standard | Guarantee & Typical Use |
| :--- | :---: | :--- |
| `constexpr` | C++11–23 | Function *can* run at compile time when given constant expressions (and at runtime otherwise); `constexpr` variables *must* be initialized at compile time. C++20/23 allow `std::vector`/`std::string` transient allocations and `if consteval` inside `constexpr`. |
| `if constexpr (Cond)` | C++17 | Discards the untaken branch at template instantiation time without requiring expressions in the discarded branch to type-check for `T`. |
| `consteval` | C++20 | **Immediate function**: every call *must* produce a compile-time constant (ideal for format-string validators, compile-time hashes, and ABI layout checks). |
| `constinit` | C++20 | Asserts static/thread-duration variable undergoes **constant initialization** at load time (eliminates the *Static Initialization Order Fiasco*), while allowing runtime mutation afterward. |

### C++20 `concepts` & `requires` Clauses

Concepts replace unreadable SFINAE (`std::enable_if_t`) errors with first-class predicates checked directly at call sites:

```cpp
#include <concepts>
#include <ranges>
#include <span>

template <typename T>
concept RealScalar = std::floating_point<T>;

template <RealScalar T>
[[nodiscard]] constexpr T l2_dot(std::span<const T> a, std::span<const T> b) noexcept
    requires (sizeof(T) >= 4)
{
    const std::size_t n = a.size() < b.size() ? a.size() : b.size();
    T acc = T{0};
    for (std::size_t i = 0; i < n; ++i) {
        acc += a[i] * b[i];
    }
    return acc;
}
```

### Vocabulary Sum & Error-Handling Types (`optional`, `variant`, `expected`)

Prefer explicit value-semantic sum types over sentinel `-1` return codes, out-parameters, or hot-path exceptions:

```cpp
#include <cstdint>
#include <expected>   // C++23
#include <optional>   // C++17
#include <string>
#include <variant>    // C++17

enum class ParseErrc : std::uint8_t { EmptyInput, InvalidHex, Overflow };

[[nodiscard]] std::expected<std::uint64_t, ParseErrc> parse_hex_addr(std::string_view text) noexcept;

// Structured bindings (C++17) unpack pairs, tuples, arrays, and public structs cleanly:
struct RankSample { int rank; double elapsed_ms; };

void inspect(const RankSample& sample, const std::optional<double>& threshold) {
    const auto& [r, dt] = sample; // binds references without copying fields
    if (threshold && dt > *threshold) {
        // outlier detected on rank r
    }
}

// Exhaustive std::variant dispatch with overloaded lambda visitor:
template <class... Ts>
struct Overloaded : Ts... { using Ts::operator()...; };

using DebugPayload = std::variant<std::int64_t, double, std::string>;

std::string format_payload(const DebugPayload& v) {
    return std::visit(Overloaded{
        [](std::int64_t i)         { return std::to_string(i); },
        [](double d)               { return std::to_string(d); },
        [](const std::string& str) { return str; }
    }, v);
}
```

---

## 5. Standard Library Containers, Complexity & Iterator Invalidation

Cache locality dominates modern CPU throughput: **`std::vector<T>`** (and `std::array<T, N>` for fixed compile-time sizes) should be the default container unless a specific pointer-stability or asymptotic invariant dictates otherwise.

| Container | Memory Layout | Random Access | Insert/Erase Back | Lookup by Key | Iterator & Reference Invalidation Rules |
| :--- | :--- | :---: | :---: | :---: | :--- |
| `std::array<T, N>` | Contiguous stack/inline (`N * sizeof(T)`) | $O(1)$ | N/A (fixed `N`) | $O(N)$ (`O(\log N)` sorted) | Never invalidated for the lifetime of the `array` (except `swap` values). |
| `std::vector<T>` | Single contiguous heap array (`3 * 8 = 24 B` header) | $O(1)$ | Amortized $O(1)$ | $O(N)$ (`O(\log N)` sorted) | **`push_back` / `emplace_back` / `insert`:** invalidates **all** pointers, references, and iterators if `size() == capacity()` triggers reallocation (use `reserve(n)` upfront!); otherwise invalidates from insertion point to `end()`. **`erase`:** invalidates from erased element to `end()`. |
| `std::deque<T>` | Segmented fixed-size blocks | $O(1)$ | $O(1)$ front & back | $O(N)$ | `push_front` / `push_back` invalidates **all iterators**, **but references and pointers to existing elements remain valid**! Mid-insert/erase invalidates everything. |
| `std::map<K, V>` / `std::set<K>` | Red-black balanced binary tree (node-per-elem) | N/A | $O(\log N)$ | $O(\log N)$ | **Node-stable:** `insert` / `emplace` invalidates **nothing**; `erase` invalidates **only** iterators/references to the erased node. |
| `std::unordered_map<K, V>` | Chained hash buckets + node allocations | N/A | Avg $O(1)$, worst $O(N)$ | Avg $O(1)$, worst $O(N)$ | If `insert` / `rehash` exceeds `max_load_factor()`, **all iterators** are invalidated, **but references and pointers to elements remain valid**! `erase` invalidates only the erased element. |

> [!WARNING]
> **Classic `std::vector` Self-Invalidation Bug:** Never hold `auto& elem = vec[0];` across `vec.push_back(...)` unless `vec.size() < vec.capacity()` is guaranteed, and never write `vec.push_back(vec[i]);` by reference without checking reallocation behavior (while `std::vector::push_back` handles self-aliasing carefully, any pre-stored `T*` or iterator into `vec` becomes a dangling use-after-free on growth-caught immediately by `-fsanitize=address` or `_GLIBCXX_DEBUG`).

### C++20 `std::ranges`, C++23 `std::mdspan` & `std::format` / `std::print`

Modern C++20/23 replaces raw iterator-pair boilerplate, manual 2D/3D index arithmetic (`i * ny * nz + j * nz + k`), and stateful `<iomanip>` streams with zero-overhead composable views and type-safe formatting:

```cpp
#include <algorithm>
#include <cstddef>
#include <format>
#include <mdspan>     // C++23 non-owning multidimensional array view
#include <print>      // C++23 direct formatted output
#include <ranges>
#include <vector>

// 1. C++20 Ranges & Lazy View Pipelines (zero intermediate vector allocations):
double max_active_residual(const std::vector<double>& residuals) {
    auto positive = residuals
        | std::views::filter([](double r) { return r > 0.0; })
        | std::views::transform([](double r) { return r * r; });

    auto it = std::ranges::max_element(positive);
    return (it != std::ranges::end(positive)) ? *it : 0.0;
}

// 2. C++23 std::mdspan (non-owning 2D/3D view over contiguous buffers; use separate output buffer for Jacobi!):
void jacobi_step_2d(const double* raw_u, double* raw_u_next, const double* raw_rhs, std::size_t ny, std::size_t nx) {
    using Grid2D      = std::mdspan<double, std::dextents<std::size_t, 2>, std::layout_right>;
    using ConstGrid2D = std::mdspan<const double, std::dextents<std::size_t, 2>, std::layout_right>;

    ConstGrid2D u(raw_u, ny, nx);
    Grid2D u_next(raw_u_next, ny, nx);
    ConstGrid2D rhs(raw_rhs, ny, nx);

    for (std::size_t i = 1; i + 1 < u.extent(0); ++i) {
        for (std::size_t j = 1; j + 1 < u.extent(1); ++j) {
            u_next[i, j] = 0.25 * (u[i - 1, j] + u[i + 1, j] + u[i, j - 1] + u[i, j + 1] - rhs[i, j]);
        }
    }
}

// 3. C++20 std::format / C++23 std::println (compile-time format-string type checking, no locale lock contention):
void log_step(int rank, int step, double l2_norm) {
    std::println("[Rank {:03d}] step={:6d}  residual={:.6e}", rank, step, l2_norm);
}
```

| Standard Algorithm / View (`Header`) | Complexity | Notes & HPC Best Practices |
| :--- | :---: | :--- |
| `std::ranges::sort(v, comp, proj)` (`<algorithm>`) | $O(N \log N)$ | Introsort; supports member projections (`std::ranges::sort(ranks, {}, &RankSample::elapsed_ms)`). |
| `std::ranges::lower_bound(v, key)` (`<algorithm>`) | $O(\log N)$ | Binary search over sorted contiguous `vector`/`span`-often faster than `std::map` up to $10^4$ keys. |
| `std::erase_if(container, pred)` (C++20) | $O(N)$ | Replaces error-prone `v.erase(std::remove_if(...), v.end())` uniformly across `vector`, `map`, `unordered_map`. |
| `std::exclusive_scan` / `std::transform_reduce` (`<numeric>`) | $O(N)$ | Prefix-sum CSR row offsets and fused map-reduce (parallelizable via `std::execution::par_unseq`). |

---

## 6. Concurrency Primitives & the C++ Memory Model

Any concurrent access to the same non-atomic scalar/memory location by two or more threads where at least one access is a write-and the accesses are not ordered by *happens-before*-is a **data race** and constitutes **Undefined Behavior**.

### Threads, Scoped Locks & Condition Variables

* Prefer **`std::jthread`** (`<thread>`, C++20) over `std::thread`: `std::jthread` automatically requests cooperative cancellation via `std::stop_token` and calls `join()` in its destructor (whereas destroying a `joinable()` `std::thread` immediately calls `std::terminate()`).
* Prefer **`std::scoped_lock lock(mtx_a, mtx_b);`** (`<mutex>`, C++17) whenever acquiring one or more mutexes: it uses deadlock-avoidance locking across multiple mutexes automatically.
* **Always wait on a `std::condition_variable` with a predicate** (`cv.wait(ulock, [&]{ return ready; });`) to guard against **spurious wakeups** and lost-wakeup races.

```cpp
#include <condition_variable>
#include <mutex>
#include <optional>
#include <queue>
#include <stop_token>
#include <thread>

template <typename T>
class BoundedWorkQueue {
public:
    void push(T item) {
        {
            std::scoped_lock lk(mtx_);
            queue_.push(std::move(item));
        } // unlock BEFORE notify_one() to avoid waking waiter immediately onto a locked mutex
        cv_.notify_one();
    }

    std::optional<T> pop(std::stop_token stoken) {
        std::unique_lock lk(mtx_);
        if (!cv_.wait(lk, stoken, [this] { return !queue_.empty(); })) {
            return std::nullopt; // stop requested and queue empty
        }
        T item = std::move(queue_.front());
        queue_.pop();
        return item;
    }

private:
    std::mutex mtx_;
    std::condition_variable_any cv_;
    std::queue<T> queue_;
};
```

### `std::atomic<T>` Memory Orderings & False Sharing (`64`-Byte Cache Lines)

| Memory Order | Hardware Barrier Cost (`x86-64` vs. `ARMv8-A`) | Synchronization Semantics |
| :--- | :--- | :--- |
| `memory_order_relaxed` | Plain `mov` / `ldr`/`str` (atomic RMW uses `lock` / `ldadd`) | Atomicity and per-variable modification order **only**; **zero** cross-variable ordering (safe for independent telemetry counters, unsafe for publishing pointers/buffers). |
| `memory_order_release` (store) + `memory_order_acquire` (load) | Free on `x86-64` TSO (`mov`); `stlr` / `ldar` on `ARMv8-A` | A `release` store *synchronizes-with* an `acquire` load that observes the stored value: **all prior writes** (including non-atomic payload buffers) before `store(release)` become visible after `load(acquire)`. |
| `memory_order_acq_rel` | `lock cmpxchg` / `ldaxr`+`stlxr` or `casal` | Combined acquire + release on Read-Modify-Write (`fetch_add`, `compare_exchange_weak`). |
| `memory_order_seq_cst` (default) | `xchg` / `mov`+`mfence` on `x86-64`; `stlr`/`ldar` on `ARMv8-A` | Acquire-release **plus** a single global total order observed identically by all threads. |

* **`compare_exchange_weak` vs. `strong`:** Inside a CAS retry loop, prefer `compare_exchange_weak(expected, desired, ...)` so LL/SC architectures (`ARMv8-A` `ldxr`/`stxr`, `RISC-V` `lr`/`sc`) avoid nested hidden retry loops; note that on failure, `expected` is **overwritten** with the observed value.
* **Prevent False Sharing:** Pad independent per-thread hot counters/queues with `alignas(64)` (or `std::hardware_destructive_interference_size`) so adjacent threads do not ping-pong the same 64-byte L1 cache line under MESI/MOESI invalidations.

### C++20 Lightweight Synchronization Primitives (`<latch>`, `<barrier>`, `<semaphore>`)

| Primitive (`Header`) | Reusability | Underlying Linux Mechanism & Use Case |
| :--- | :--- | :--- |
| `std::latch` (`<latch>`) | Single-use countdown | Atomic counter + `futex` wait (`arrive_and_wait()`, `count_down()`). Ideal for one-shot worker thread startup gates. |
| `std::barrier<CompletionFn>` (`<barrier>`) | Reusable multi-phase | Phase-flipping barrier (`arrive_and_wait()`, `arrive_and_drop()`). Runs `CompletionFn` on one thread per phase before releasing workers (ideal for iterative Jacobi/time-step loops). |
| `std::counting_semaphore<Max>` / `std::binary_semaphore` (`<semaphore>`) | Reusable token pool | `acquire()` / `try_acquire_for()` / `release()`. Unlike `std::mutex`, a semaphore acquired on Thread A **may be released by Thread B** (async I/O and bounded producer/consumer pools). |
| `std::atomic<T>::wait(old)` / `notify_one()` (C++20) | Reusable futex wait | Kernel `futex` sleep directly on an `atomic<T>` without allocating a `std::mutex` + `std::condition_variable`. |

### `noexcept` & `extern "C"` Exception Firewalls Across C / Fortran / Plugin ABIs

Propagating a C++ exception across an `extern "C"`, C99 plugin vtable, MPI callback, or Fortran `bind(c)` boundary causes **immediate Undefined Behavior** (or `std::terminate()` when marked `noexcept`). Always wrap ABI entrypoints in an explicit exception firewall:

```cpp
#include <exception>

extern "C" int gridlock_plugin_step_hook(int rank_id, double* out_metric) noexcept {
    if (!out_metric) return -1;
    try {
        *out_metric = compute_rank_metric(rank_id);
        return 0;
    } catch (const std::bad_alloc&) {
        return -2;
    } catch (const std::exception&) {
        return -3;
    } catch (...) {
        return -4;
    }
}
```

---

## 7. Undefined Behavior (UB) Checklist & Sanitizer Matrix

Compilers optimize aggressively under the assumption that UB **never occurs**-meaning a signed integer overflow or null-dereference check placed *after* a dereference can cause the optimizer to delete entire safety branches!

| UB Category | Common C++ Bug Pattern | Compiler / Sanitizer Flag to Detect Immediately |
| :--- | :--- | :--- |
| **Signed Integer Overflow** | `int idx = a + b;` or `1 << 31` overflowing 32-bit `int` (`unsigned` wraps mod $2^N$; `signed` overflow is UB). | `-fsanitize=signed-integer-overflow,shift` (`UBSan`) |
| **Out-of-Bounds / Heap UAF** | `vec[vec.size()]`, reading freed `unique_ptr::get()`, returning pointer/ref to local stack frame. | `-fsanitize=address` (`ASan`) + `-D_GLIBCXX_ASSERTIONS` (bounds-checks `operator[]` and `std::span` cheaply!) |
| **Strict Aliasing Violation** | Type-punning `float f` via `*reinterpret_cast<uint32_t*>(&f)` or union inactive-member read in C++ (unlike C99). **Fix:** use **`std::bit_cast<uint32_t>(f)`** (C++20, compiles to zero-cost register move) or `std::memcpy`. | `-fstrict-aliasing -Wstrict-aliasing=2` + `-fsanitize=undefined` |
| **Uninitialized Scalar Read** | `int rank;` or class member missing `{0}` default member initializer read before assignment. | `-Wall -Wuninitialized` + `-fsanitize=memory` (`MSan`, Clang) or `valgrind --track-origins=yes` |
| **Data Race / Lock Order Inversion** | Concurrent unsynchronized writes to `std::map` or `shared_ptr` instance (as opposed to distinct `shared_ptr` copies), or `mtxA -> mtxB` vs. `mtxB -> mtxA`. | `-fsanitize=thread` (`TSan`: `-g -O1 -fsanitize=thread`) |
| **Lifetime / Virtual Dispatch in Ctor/Dtor** | Calling virtual methods inside base constructor/destructor (dispatches to base, not derived) or missing `virtual ~Base() = default;` when `delete basePtr;`. | `-Wnon-virtual-dtor -Wsuggest-override` + `-fsanitize=vptr` |

---

## 8. Debugging C++ Applications in GridLock

### `-O0 -g3` vs. `-Og -g` vs. `-O2/-O3 -g` Tradeoffs

* **`-O0 -g3`:** Every local variable occupies a dedicated stack slot (`[rbp - offset]`), inlining is disabled, and `#define` macros are recorded in `.debug_macro` (`info macro` / `print MACRO_NAME` works inside GridLock's **GDB Console** and **Expression Evaluator**).
* **`-Og -g`:** Enables register allocation and dead-code elimination that do not scramble single-stepping-recommended when `-O0` makes an MPI/OpenMP stencil solver 10x too slow to reach iteration 5,000.
* **`-O2 / -O3 -g -fno-omit-frame-pointer`:** Variables may report `<optimized out>` once their live range ends, and inlined template calls collapse into caller basic blocks (though DWARF `.debug_info` inline subroutines still synthesize logical frames in GridLock's **Call Stack**). Switch to **`SPLIT (SOURCE + CFG/ASM)`** mode and open **Registers** (`RDI`, `RSI`, `RDX`, `XMM0`/`YMM0`/`ZMM0`) to inspect live values directly in hardware registers.

### GridLock C++ Inspection Workflows

1. **STL Pretty-Printing & Cross-Rank Comparison (`Variables` / `Watch`):**
   * GridLock loads GDB's libstdc++ / libc++ Python pretty-printers automatically, expanding `std::vector<double>`, `std::string`, `std::map`, `std::optional`, `std::variant`, and `std::unique_ptr` cleanly in the **Variables** tree.
   * Right-click any C++ variable or member (e.g., `solver.residual_norm` or `mesh.cells[0].pressure`) -> **Add to Watch (`DifferentialGrid`)** to compare its value across all $P$ MPI ranks side by side with automatic outlier highlighting.
2. **Visualizing `std::vector` / `std::span` Buffers (`Array & Field Plotter`, `Ctrl+Alt+G`):**
   * Plot contiguous C++ data buffers using `.data()` or pointer expressions (e.g., `u_field.data()` with element count `nx * ny`) as 1D multi-rank curves or 2D heatmaps without writing file-dump code.
3. **Traversing Trees, Graphs & Smart Pointers (`Pointer & Struct Graph Visualizer`):**
   * Open **Tools -> Pointer & Struct Graph Visualizer...** on root pointers (`root.get()`, `head_node`) to render live object graphs, detect corrupted links or unexpected cycles, and click any node to inspect its fields or raw hex memory.
4. **DWARF Class Padding, vptr Overhead & Cache-Line Straddles (`Struct Layout & Cache-Line Inspector`):**
   * Open **Tools -> Struct Layout & Cache-Line Inspector...** (see [Struct Layout & Cache-Line Inspector](../Struct-Layout-and-Cache-Line-Inspector.md)) and enter a C++ struct/class name (e.g., `Particle` or `gridlock::mpi::MessageEnvelope`) to inspect exact DWARF byte offsets, hidden 8-byte `_vptr` headers on polymorphic classes, alignment holes, and 64-byte cache-line boundaries-plus suggested greedy field reordering to shrink memory footprint.
5. **Catching C++ Exceptions Before Stack Unwinding (`GDB Console` / `Breakpoints`):**
   * When an unhandled exception aborts (`terminate called after throwing an instance of 'std::out_of_range'`), the stack may already be partially unwound in `abort()`. Issue `catch throw` (or `catch throw std::out_of_range`) in GridLock's **GDB Console** (`All Ranks` scope) to stop at the exact `__cxa_throw` site with the full offending C++ call stack intact!
6. **Stopping on Sanitizer Traps:**
   * Launch an ASan/UBSan-instrumented binary inside GridLock with `ASAN_OPTIONS=abort_on_error=1:halt_on_error=1` and `UBSAN_OPTIONS=print_stacktrace=1:abort_on_error=1` in **Launch Configurations -> Environment Variables** so `SIGABRT` halts the offending rank directly in the GUI on the exact out-of-bounds or use-after-free instruction.

### GDB / GridLock Console Commands for C++ Symbols, Templates & Polymorphism

| Task | GDB Console Command (`All Ranks` or `Rank N`) | Effect |
| :--- | :--- | :--- |
| **Demangle & show dynamic RTTI type** | `set print demangle on` / `set print object on` | Displays actual derived subclass (`Derived*`) instead of static `Base*` whenever a class has a vtable. |
| **Break on all template instantiations** | `rbreak ^mesh::Stencil<.*>::step` | Sets breakpoints across every instantiated `Stencil<float>::step`, `Stencil<double>::step`, etc. |
| **Inspect exact class layout & padding** | `ptype /o mesh::Cell` | Prints byte offsets, field sizes, `_vptr`, and padding holes (mirrors GridLock's **Struct Layout Inspector**). |
| **Inspect vtable of polymorphic object** | `info vtbl *base_ptr` | Prints resolved virtual function table addresses for `*base_ptr`'s dynamic class. |
| **Slice contiguous `std::vector` buffer** | `print *vec.data()@16` | Prints 16 contiguous elements starting at `vec.data()` even when pretty-printers are bypassed (`print /r`). |
| **Catch throw / rethrow / catch** | `catch throw` / `catch rethrow` / `catch catch` | Stops at the exact C++ exception site before `std::terminate` destroys caller local frames. |

---

## 9. Authoritative Standards & Reference Links

* [cppreference.com - ISO C++17 / C++20 / C++23 / C++26 Reference](https://en.cppreference.com/w/cpp) - complete standard library, core language, memory model, and compiler support tables.
* [C++ Core Guidelines (Bjarne Stroustrup & Herb Sutter)](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines) - engineering rules for type safety, lifetime safety, RAII, concurrency, and interfaces.
* [Compiler Explorer (Godbolt)](https://godbolt.org/) - inspect generated x86-64 and ARMv8-A assembly for C++23 templates, `constexpr`, and SIMD loops.
* [Itanium C++ ABI Specification](https://itanium-cxx-abi.github.io/cxx-abi/abi.html) - vtable layout, RTTI, exception unwinding, and `_Z` symbol mangling on Linux ELF64 (`c++filt` demangles raw ELF names).

---

## Video Tutorials & Walkthroughs

* [C++ Programming Course – Beginner to Advanced (freeCodeCamp.org)](https://www.youtube.com/watch?v=8jLOx1hD3_o) - comprehensive 31-hour freeCodeCamp C++20 course covering memory management, classes, templates, concepts, and STL fundamentals.
* [Back to Basics: RAII and the Rule of Zero (CppCon / Arthur O'Dwyer)](https://www.youtube.com/watch?v=7Qgd9B1KuMQ) - practical walkthrough of C++ ownership, move semantics, and special member functions.
* [C++ Atomics, from Basic to Advanced (CppCon / Fedor Pikus)](https://www.youtube.com/watch?v=ZQFzMfHIxng) - deep hardware-grounded explanation of `std::atomic`, acquire/release memory barriers, and lock-free hazards.
