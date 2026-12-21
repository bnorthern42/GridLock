# C (C11 / C17 / C23) Systems Reference

Authoritative systems programming reference for **ISO C11, C17, and C23** on Linux and HPC platforms, covering translation phases, integer promotions and `<stdint.h>` exact-width types, pointer/array memory models and `restrict` aliasing, struct alignment/padding and `offsetof`, dynamic allocation and safe buffer idioms, `_Generic` and static assertions, C11 `<stdatomic.h>` / POSIX `errno` conventions, and low-level C debugging inside GridLock.

> **Companion Reference Manuals:** [Reference Index](README.md) · [C++ (C++17/20/23)](CPP.md) · [Fortran (90–2018)](Fortran.md) · [GDB](GDB.md) · [MPI](MPI.md) · [OpenMP](OpenMP.md) · [POSIX Threads](Pthreads.md) · [x86-64 Assembly](ASM-x86_64.md) · [ARMv8-A Assembly](ASM-ARMv8.md)

---

## 1. Translation Phases, Compiler Flags & Standard Evolution

A C compilation pipeline transforms `.c` source files through preprocessing (`cpp`), C-to-assembly code generation (`cc1`), assembling (`as` -> ELF `.o`), and linking (`ld` -> executable or `.so`). Unlike C++, C uses **unmangled ELF symbol names** (`func` maps directly to symbol `func`), making C99/C11 the universal binary ABI boundary on POSIX systems (including GridLock's frozen C99 Plugin ABI v2.0 in `include/gridlock/plugin_api.h`).

### Recommended Compiler & Hardening Flags (GCC / Clang)

```bash
# Interactive debug build (DWARF v5 + macro definitions preserved for GDB `info macro`)
gcc -std=c17 -g3 -O0 -fno-omit-frame-pointer \
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion \
    -Wstrict-prototypes -Wmissing-prototypes -Wshadow \
    kernel.c -o kernel -lm

# Address + Undefined Behavior Sanitizer build (catches buffer overflows, UAF, signed overflow)
clang -std=c23 -Og -g -fno-omit-frame-pointer \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    kernel.c -o kernel_asan -lm

# Vectorized HPC release build with DWARF debug info retained
gcc -std=c17 -O3 -g -fno-omit-frame-pointer -march=x86-64-v3 \
    kernel.c -o kernel_rel -lm
```

### Key C11 / C17 / C23 Additions Over C99

| Feature | C99 / C11 / C17 Form | C23 (`-std=c23`) Native Form | Purpose |
| :--- | :--- | :--- | :--- |
| **Boolean type** | `#include <stdbool.h>` (`_Bool` / `bool`, `true`, `false`) | Built-in keywords `bool`, `true`, `false` | Exact `0` or `1` truth value (`1` byte). |
| **Null pointer constant** | `NULL` (`((void*)0)` or `0`) | `nullptr` (`nullptr_t`) | Prevents accidental integer/variadic overload ambiguity. |
| **Compile-time assert** | `_Static_assert(expr, "msg");` (C11) | `static_assert(expr);` (message optional) | Zero-runtime-cost ABI size/offset verification. |
| **Alignment control** | `_Alignas(64)`, `_Alignof(T)` / `<stdalign.h>` (C11) | `alignas(64)`, `alignof(T)` | Cache-line / SIMD alignment and query. |
| **Typed enums & constants** | `enum { N = 64 };` (`int` only) | `enum : uint8_t { ... };` + `constexpr` scalars | Explicit underlying enum integer width and typed compile-time constants. |
| **Attributes** | `__attribute__((...))` | `[[nodiscard]]`, `[[maybe_unused]]`, `[[fallthrough]]`, `[[deprecated]]` | Portable compiler diagnostics on ignored error returns and switch fallthroughs. |
| **Empty parameter list** | `int foo(void);` (`int foo()` meant unspecified args!) | `int foo(void);` and `int foo();` both mean **zero parameters** | Always write `(void)` in C11/C17 headers (`-Wstrict-prototypes`)! |

---

## 2. Integer Types, Promotions & Usual Arithmetic Conversions

Never rely on `long` or plain `char` signedness for binary wire formats, file headers, or MPI message buffers (`char` is **signed** on x86-64 Linux and **unsigned** on ARMv8-A Linux!). Use `<stdint.h>` and `<stddef.h>` on LP64 Linux (`int` = 32-bit, `long` = 64-bit, pointers = 64-bit):

| Type (`Header`) | LP64 Linux Width | `printf` Specifier (`<inttypes.h>`) | Canonical Use |
| :--- | :---: | :--- | :--- |
| `int8_t` / `uint8_t` (`<stdint.h>`) | 1 byte | `%" PRId8` / `%" PRIu8` (`%" PRIx8`) | Raw byte arithmetic, packet/register fields. |
| `int32_t` / `uint32_t` (`<stdint.h>`) | 4 bytes | `%" PRId32` / `%" PRIu32` (`0x%08" PRIx32`) | Fixed 32-bit IDs, tags, CRC/hash words. |
| `int64_t` / `uint64_t` (`<stdint.h>`) | 8 bytes | `%" PRId64` / `%" PRIu64` (`0x%016" PRIx64`) | Global mesh indices, timestamps, bitmasks (`1ULL << k`). |
| `size_t` (`<stddef.h>`) | 8 bytes (unsigned) | `%zu` (`%zx`) | Byte sizes (`sizeof`), allocation sizes, array lengths/indices. |
| `ptrdiff_t` (`<stddef.h>`) | 8 bytes (signed) | `%td` | Difference `p2 - p1` between two pointers into the **same** array. |
| `uintptr_t` / `intptr_t` (`<stdint.h>`) | 8 bytes | `0x%" PRIxPTR` (or `%p` via `(void*)`) | Lossless integer representation of a `void*` address (alignment masking `addr & ~63ULL`). |

### Silent Integer Promotion & Signed/Unsigned Conversion Traps

1. **Integer Promotions:** Every integer narrower than `int` (`bool`, `char`, `uint8_t`, `int16_t`, `uint16_t`) is promoted to signed **`int`** before *any* arithmetic or bitwise operator runs:
   * `uint16_t a = 50000, b = 50000; uint32_t prod = a * b;` -> **Signed 32-bit `int` overflow (Undefined Behavior!)** because `a` and `b` promote to `int` (`2,500,000,000 > INT32_MAX`). **Fix:** `(uint32_t)a * b`.
   * `uint8_t mask = 0xFF; uint8_t inv = ~mask;` -> `~0x000000FF` produces signed `int` `0xFFFFFF00`; shifting `inv >> 4` shifts negative sign bits unless cast `(uint8_t)(~mask)`.
2. **Usual Arithmetic Conversions (`signed` vs. `unsigned` of equal rank):** When mixing `int` and `unsigned int` (or `int64_t` and `size_t`), **the signed operand converts to unsigned**!
   * `int delta = -1; size_t n = 10; if (delta < n)` evaluates **`false`** because `(size_t)(-1)` wraps to `18446744073709551615ULL`! Enable **`-Wsign-conversion`** to flag every mixed signed/unsigned comparison at compile time.
3. **32-Bit Shift Trap:** `1 << 32` is **UB** because `1` is a 32-bit `int`; always write **`UINT64_C(1) << bit`** or `1ULL << bit` (with `0 <= bit < 64`).

### Bitwise Idioms, Endianness & Operator-Precedence Traps

Bitwise `&`, `^`, and `|` bind **more loosely than `==` and `!=`**-one of C's most notorious bug sources (`flags & MASK == 0` parses as `flags & (MASK == 0)`!). Always parenthesize bitwise tests (`(flags & MASK) == 0`):

```c
#include <endian.h>   // Linux/glibc: htobe32, be32toh, htole64, le64toh
#include <stdbool.h>  // Required for `bool` in C11/C17 (keyword in C23)
#include <stdint.h>

// Safe unsigned bit manipulation (always use unsigned types so >> performs logical zero-fill):
static inline uint64_t bit_set(uint64_t w, unsigned k)   { return w |  (UINT64_C(1) << k); }
static inline uint64_t bit_clear(uint64_t w, unsigned k) { return w & ~(UINT64_C(1) << k); }
static inline bool     bit_test(uint64_t w, unsigned k)  { return ((w >> k) & UINT64_C(1)) != 0; }
static inline bool     is_pow2(uint64_t x)               { return x != 0 && (x & (x - 1u)) == 0; }

// C23 <stdbit.h> / GCC & Clang builtins (compile to single popcnt / tzcnt / lzcnt / bswap instructions):
//   stdc_count_ones(x)       / __builtin_popcountll(x)
//   stdc_trailing_zeros(x)   / __builtin_ctzll(x)      (note: __builtin_ctzll(0) is UB!)
//   __builtin_bswap32(u32)   / __builtin_bswap64(u64)  (byte-swap big <-> little endian)
```

| Precedence Trap | Buggy Expression | Actual Parse | Correct Form |
| :--- | :--- | :--- | :--- |
| **Bitwise vs. Equality** | `if (status & FLAG_READY == FLAG_READY)` | `status & (FLAG_READY == FLAG_READY)` | `if ((status & FLAG_READY) == FLAG_READY)` |
| **Shift vs. Addition** | `size_t bytes = n << 3 + hdr_len;` | `n << (3 + hdr_len)` | `size_t bytes = (n << 3) + hdr_len;` |
| **Dereference vs. Post-increment** | `*p++` vs. `(*p)++` | `*(p++)` advances pointer, returns old `*p` | Write `(*p)++` to increment the pointed-to value |
| **Dereference vs. Member** | `*pp.field` | `*(pp.field)` (compile error) | `(*pp).field` or `pp->field` |

---

## 3. Pointers, Arrays, Decay, `const` & `restrict` Aliasing

### Arrays Are Not Pointers (Array-to-Pointer Decay Rules)

An array `double a[128];` is a single contiguous `1024`-byte block of memory (`sizeof(a) == 1024`). In most expressions, `a` **decays** to `&a[0]` (`double*`), **except** as the operand of:
1. **`sizeof(a)`** - yields total byte size of the array (`1024`), whereas inside `void f(double a[128])`, the parameter `a` is **actually adjusted to `double*`** (`sizeof(a) == 8`!). Always use `ARRAY_LEN(a)` only on true local/static arrays.
2. **`_Alignof(a)` / `alignof(a)`** - yields alignment of the element type.
3. **Unary `&a`** - yields `double (*)[128]` (pointer to the entire 128-double row; `&a + 1` advances by `1024` bytes, whereas `a + 1` advances by `8` bytes).

### Contiguous 2D Arrays vs. Pointer-to-Pointer (`double**`)

**Never** allocate dense scientific matrices as jagged `double**` arrays of row `malloc`s (breaks cache locality, SIMD prefetching, and contiguous `MPI_Send` transfers). Allocate a single flat 1D slab or C99 pointer-to-VLA row view (**row-major** layout: last index `j` is contiguous in memory, opposite to Fortran's column-major):

```c
#include <stddef.h>
#include <stdlib.h>

// Flat contiguous Ny x Nx row-major allocation: element (i, j) sits at data[i * nx + j].
// Or bind a C99 pointer-to-row-array for clean A[i][j] indexing over one contiguous malloc!
void solve_heat_2d(size_t ny, size_t nx, double dt) {
    double (*A)[nx] = calloc(ny, sizeof(*A)); // single contiguous ny * nx * sizeof(double) block!
    if (!A) return;

    for (size_t i = 1; i + 1 < ny; ++i) {
        for (size_t j = 1; j + 1 < nx; ++j) {
            A[i][j] += dt * (A[i - 1][j] + A[i + 1][j] + A[i][j - 1] + A[i][j + 1] - 4.0 * A[i][j]);
        }
    }
    free(A);
}
```

### `const` Placement, Function Pointers & `restrict` Vectorization

| Declaration | Meaning |
| :--- | :--- |
| `const double *p` (or `double const *p`) | Pointer is mutable (`p++` allowed); pointed-to `double` is **read-only** via `p`. |
| `double * const p` | Pointer itself is **constant** (`p` always points to same address); `*p = 1.0` is mutable. |
| `const double * const p` | Both pointer and pointed-to `double` are read-only. |
| `double * restrict dst` | **C99 Aliasing Contract:** Promises the compiler that during the lifetime of `dst`, bytes modified through `dst` are **never** accessed through any other pointer (`src_a`, `src_b`). Enables AVX2/AVX-512/NEON auto-vectorization without runtime overlap branches. Passing overlapping buffers to `restrict` parameters is **UB**! |
| `int (*op_fn)(const void *, size_t)` | Pointer to a function taking `(const void*, size_t)` and returning `int` (`typedef int (*packet_handler_fn)(const void*, size_t);`). |

```c
// Without `restrict`, the compiler must reload `a[i]` / `b[i]` or emit an overlap check in case `out` aliases `a` or `b`.
// With `restrict`, GCC/Clang emit clean unrolled AVX2/AVX-512 FMA vector loops:
void daxpy_kernel(size_t n, double alpha,
                  const double * restrict x,
                  const double * restrict y,
                  double * restrict out) {
    for (size_t i = 0; i < n; ++i) {
        out[i] = alpha * x[i] + y[i];
    }
}
```

---

## 4. Structs, Unions, Alignment, Padding & `offsetof`

The C compiler preserves field declaration order inside a `struct`, inserting internal **padding bytes** so every member sits at an offset divisible by its `_Alignof(field)`, and trailing padding so `sizeof(struct S)` is a multiple of `_Alignof(struct S)` (the maximum alignment of its fields).

```c
#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>

// Poor field order: 24 bytes (8 bytes wasted on internal + trailing padding!)
struct BadCell {
    uint8_t  boundary_flag; // offset 0 (1 B) + 7 B padding!
    double   pressure;      // offset 8 (8 B)
    uint32_t cell_id;       // offset 16 (4 B) + 4 B trailing padding -> sizeof == 24
};

// Reordered descending by alignment: 16 bytes (33% smaller, 4 cells per 64-B cache line!)
struct PackedCell {
    double   pressure;      // offset 0 (8 B)
    uint32_t cell_id;       // offset 8 (4 B)
    uint8_t  boundary_flag; // offset 12 (1 B) + 3 B trailing padding -> sizeof == 16
};

_Static_assert(sizeof(struct PackedCell) == 16, "PackedCell ABI size regressed");
_Static_assert(offsetof(struct PackedCell, cell_id) == 8, "cell_id offset mismatch");

// Cache-line aligned hot per-thread state (prevents false sharing across cores):
struct ThreadAccumulator {
    alignas(64) double partial_sum;
    uint64_t           sample_count;
};
```

* **Designated Initializers (C99+):** Always initialize structs explicitly by field name (`struct PackedCell c = { .pressure = 101.325, .cell_id = 7 };`); unlisted fields are guaranteed zero-initialized.
* **Bitfields & Unions:** Bitfield bit ordering (`uint32_t ready : 1;`) and padding are ABI/endianness-specific-prefer explicit masks/shifts (`flags & (1u << 3)`) for portable wire protocols and MMIO registers. Unlike C++, C99/C11/C17/C23 permit type-punning by reading a different `union` member than last written (implementation-defined byte representation), though `memcpy(&bits, &flt, sizeof(bits))` remains portable across both C and C++ and compiles to a single register move.
* **Inspecting Struct Padding in GridLock:** Open **Tools -> Struct Layout & Cache-Line Inspector...** (see [Struct Layout & Cache-Line Inspector](../Struct-Layout-and-Cache-Line-Inspector.md)) to visualize DWARF byte offsets, padding holes, 64-byte cache-line straddles, greedy field packing savings, and apply **`(struct PackedCell*)0x...` typed memory overlays** directly inside **Memory View**.

### Opaque Pointers, `container_of` & Frozen C99 Function-Pointer Vtables

Systems C libraries (and GridLock's own C99 Plugin ABI v2.0 in `include/gridlock/plugin_api.h`) achieve ABI stability and polymorphism via **opaque incomplete struct pointers** (`typedef struct solver_ctx solver_ctx_t;`) paired with **versioned `struct_size` function-pointer vtables**:

```c
#include <stddef.h>
#include <stdint.h>

// Intrusive container_of macro: recovers enclosing struct pointer from an embedded node pointer
// (relies on standard offsetof; verify member type with typeof in C23 / GNU C):
#define CONTAINER_OF(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

// Versioned C99 Vtable Pattern (extensible across minor ABI bumps without breaking old .so binaries):
typedef struct transport_vtable {
    uint32_t abi_version;   // e.g., 0x00020000u (v2.0)
    uint32_t struct_size;   // caller checks struct_size >= offsetof(..., new_fn) + sizeof(void*)
    int (*send_bytes)(void *ctx, int dest_rank, const void *buf, size_t len);
    int (*poll_progress)(void *ctx);
    void (*destroy)(void *ctx);
} transport_vtable_t;
```

---

## 5. Dynamic Memory Management & Buffer/String Safety

### Heap Allocation Primitives (`<stdlib.h>`)

| Function | Signature & Behavior | Critical Rules & Overflow Pitfalls |
| :--- | :--- | :--- |
| `malloc(size)` | `void *malloc(size_t size)` - **uninitialized** heap bytes (`alignof(max_align_t)`, 16 B on x86-64/AArch64). | Guard `n * sizeof(*p)` against `size_t` multiplication overflow (`if (n > SIZE_MAX / sizeof(*p)) return NULL;`) or prefer `calloc`! In C, **do not cast** `malloc` return (`double *p = malloc(n * sizeof(*p));` adapts automatically if `p`'s type changes). |
| `calloc(nmemb, size)` | `void *calloc(size_t nmemb, size_t size)` - **zero-initialized** bytes (often kernel CoW zero pages for large arrays). | Checks `nmemb * size` for overflow internally! Note: all-bits-zero equals `0`, `NULL`, and IEEE-754 `+0.0` on POSIX targets. |
| `realloc(ptr, new_size)` | Resizes allocation in place or allocates-copies-frees to a new address. | **Never write `p = realloc(p, new_sz);`**-if `realloc` returns `NULL`, `p` is **not** freed and overwriting `p` leaks the original block! Assign to `void *tmp = realloc(p, new_sz);` first. |
| `aligned_alloc(align, size)` | `void *aligned_alloc(size_t alignment, size_t size)` (C11; or `posix_memalign`) | `alignment` must be a power of 2 (e.g., `64` for AVX-512 / cache lines); in C11 `size` should be a multiple of `alignment` (relaxed in C17 DR 460). Release with standard `free()`. |
| `free(ptr)` | Releases heap block; `free(NULL)` is a guaranteed no-op. | Immediately set `ptr = NULL;` on long-lived structs to turn accidental double-free into a safe no-op or deterministic `NULL` fault. |

### Flexible Array Members (C99+)

Embed a variable-length payload directly at the tail of a header struct in a **single heap allocation**:

```c
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct MpiPacket {
    uint32_t rank;
    uint32_t payload_bytes;
    uint8_t  payload[]; // Flexible Array Member (contributes 0 to sizeof(struct MpiPacket))
};

struct MpiPacket *packet_create(uint32_t rank, const void *src, uint32_t len) {
    struct MpiPacket *pkt = malloc(sizeof(*pkt) + (size_t)len);
    if (!pkt) return NULL;
    pkt->rank = rank;
    pkt->payload_bytes = len;
    if (len > 0 && src != NULL) {
        memcpy(pkt->payload, src, len);
    }
    return pkt;
}
```

### String & Memory Operation Safety Matrix

| Banned / Hazardous Call | Failure Mode | Safe Idiom |
| :--- | :--- | :--- |
| `gets(buf)` / `sprintf(buf, fmt, ...)` | Unbounded stack/heap buffer overflow (removed in C11 / CWE-120). | `fgets(buf, sizeof(buf), fp)` and **`int n = snprintf(buf, sizeof(buf), fmt, ...);`** (check `n >= 0 && (size_t)n < sizeof(buf)` for truncation!). |
| `strcpy(dst, src)` / `strcat(dst, src)` | Overflows `dst` whenever `strlen(src) >= cap`. | Track explicit lengths (`memcpy(dst, src, len); dst[len] = '\0';`) or `snprintf(dst, cap, "%s", src)`. |
| `strncpy(dst, src, cap)` | **Silently omits `'\0'` terminator** when `strlen(src) >= cap` and wastes time zero-padding huge buffers! | Prefer bounded `snprintf` or POSIX.1-2024 `strlcpy(dst, src, cap)` (returns `strlen(src)`). |
| `atoi(s)` / `atof(s)` | **UB on overflow** and indistinguishable `0` return on invalid input `"abc"`. | **`strtol(s, &endptr, 10)`** / `strtoull` / `strtod` with `errno = 0;` set beforehand and checking `endptr != s && *endptr == '\0' && errno != ERANGE`. |
| `memcpy(dst, src, n)` on overlapping slices | **UB** when `[dst, dst+n)` overlaps `[src, src+n)` (e.g., shifting elements inside the same buffer). | Use **`memmove(dst, src, n)`** whenever source and destination ranges can overlap; also guard `n > 0` before calling `memcpy`/`memmove` (passing `NULL` even with `n == 0` is UB prior to C2y!). |

---

## 6. Preprocessor Idioms, `_Generic` & Compile-Time Hygiene

* **Parenthesize Every Macro Parameter & Body, and Wrap Multi-Statement Macros in `do { ... } while (0)`:**

```c
#define ALIGN_UP_POW2(x, align) (((x) + ((align) - 1u)) & ~((align) - 1u))
#define ARRAY_COUNT(arr)        (sizeof(arr) / sizeof((arr)[0]))

#define CHECK_MPI(call, comm)                                                   \
    do {                                                                        \
        const int mpi_rc_ = (call);                                             \
        if (mpi_rc_ != MPI_SUCCESS) {                                           \
            fprintf(stderr, "%s:%d: %s failed (%d)\n", __FILE__, __LINE__,      \
                    #call, mpi_rc_);                                            \
            MPI_Abort((comm), mpi_rc_);                                         \
        }                                                                       \
    } while (0)

// C11 `_Generic` type-generic dispatch (compile-time overload selection in pure C!):
#define cbrt_real(x) _Generic((x), \
    float:       cbrtf,            \
    long double: cbrtl,            \
    default:     cbrt              \
)(x)
```

> [!TIP]
> Prefer `static inline` functions over function-like macros whenever type polymorphism is not needed: `static inline` evaluates each argument **exactly once** (avoiding `SQUARE(i++)` double-side-effect bugs), enforces parameter type checking, and lets you step into or inspect parameters cleanly in GridLock.

---

## 7. C11 `<stdatomic.h>`, `<threads.h>` & POSIX `errno` Handling

### C11 Atomics (`<stdatomic.h>`)

```c
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

struct RingCursor {
    _Atomic uint64_t write_idx;
    _Atomic uint64_t read_idx;
};

// Producer publishes payload before release-storing write_idx; consumer acquire-loads write_idx:
static inline void publish_slot(struct RingCursor *c, uint64_t next_idx) {
    atomic_store_explicit(&c->write_idx, next_idx, memory_order_release);
}

static inline uint64_t observe_slot(const struct RingCursor *c) {
    return atomic_load_explicit(&c->write_idx, memory_order_acquire);
}

// Lock-free atomic maximum update via compare_exchange_weak:
// Note: on CAS failure, `&expected` is automatically updated with the current value of `*target`!
static inline void atomic_update_max_u64(_Atomic uint64_t *target, uint64_t candidate) {
    uint64_t expected = atomic_load_explicit(target, memory_order_relaxed);
    while (candidate > expected &&
           !atomic_compare_exchange_weak_explicit(
               target, &expected, candidate,
               memory_order_acq_rel, memory_order_relaxed)) {
        // retry with updated `expected`
    }
}
```

* On Linux/HPC systems, prefer **POSIX Threads (`<pthread.h>`)** over C11 optional `<threads.h>` (`thrd_t`, `mtx_t`) because Pthreads exposes CPU affinity, barrier attributes, error-checking mutexes, and full GDB/GridLock thread-state decoding (see the [POSIX Threads Reference](Pthreads.md)).

### Thread-Safe POSIX `errno` & Low-Level File / `mmap` I/O (`<errno.h>`, `<sys/mman.h>`)

* `errno` is a **thread-local modifiable lvalue** (`*__errno_location()` on glibc). A successful library/syscall **never resets `errno` to `0`** (and may even clobber `errno` internally while succeeding!).
* **Rule:** Check `errno` **immediately** *only after* a syscall/function returns its documented failure sentinel (`-1`, `NULL`, or `MAP_FAILED`), save `const int saved_err = errno;` before calling `printf`/`free`/`close`, and format messages with thread-safe **`strerror_r`** (or `perror`) rather than non-reentrant `strerror` in multi-threaded code. Note that modern `pthread_*` functions **return the error code directly** and do **not** set `errno`!
* **Signal-Safe & Multi-Thread File Reads (`pread` / `pwrite` + `EINTR` retry):** Unlike `lseek` + `read` (which races on the shared file-descriptor offset across threads), `pread(fd, buf, len, offset)` is atomic with respect to the file offset and must retry short reads and `errno == EINTR`:

```c
#include <errno.h>
#include <sys/types.h>
#include <unistd.h>

ssize_t pread_exact(int fd, void *buf, size_t count, off_t offset) {
    uint8_t *dst = (uint8_t *)buf;
    size_t total = 0;
    while (total < count) {
        const ssize_t n = pread(fd, dst + total, count - total, offset + (off_t)total);
        if (n > 0) {
            total += (size_t)n;
        } else if (n == 0) {
            break; // EOF reached early
        } else if (errno != EINTR) {
            return -1; // real I/O error preserved in errno
        }
    }
    return (ssize_t)total;
}
```

### IEEE-754 Floating-Point Diagnostics (`<math.h>`, `<fenv.h>`) in Scientific C

Silent `NaN` and `Inf` propagation across stencil iterations or MPI reductions can run for thousands of steps before corrupting output files. Use `<math.h>` classification macros and `<fenv.h>` hardware floating-point traps during debugging:

```c
#define _GNU_SOURCE
#include <fenv.h>
#include <float.h>
#include <math.h>
#include <stdbool.h>

// Note: `x == NAN` is ALWAYS FALSE by IEEE-754! Always test with isnan(x) / isfinite(x):
static inline bool array_is_finite(const double * restrict v, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (!isfinite(v[i])) return false; // catches NaN, +Inf, and -Inf
    }
    return true;
}

// Trap invalid (0/0, sqrt(-1)), divide-by-zero, and overflow immediately via SIGFPE on Linux/glibc
// so GridLock stops on the exact offending FMA/div instruction instead of propagating NaNs:
static inline void enable_debug_fpe_traps(void) {
#if defined(__GLIBC__) && (defined(__x86_64__) || defined(__aarch64__))
    feenableexcept(FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW);
#endif
}
```

| IEEE-754 / C Macro (`<float.h>` / `<math.h>`) | Double-Precision (`double`, 64-bit) Value / Meaning |
| :--- | :--- |
| `DBL_EPSILON` | $2^{-52} \approx 2.2204460492503131 \times 10^{-16}$ (smallest $\epsilon$ such that $1.0 + \epsilon \neq 1.0$). |
| `DBL_MIN` / `DBL_TRUE_MIN` | $2^{-1022} \approx 2.225 \times 10^{-308}$ (smallest normal) / $2^{-1074} \approx 4.94 \times 10^{-324}$ (subnormal). |
| `DBL_MAX` | $(2 - 2^{-52}) \times 2^{1023} \approx 1.7976931348623157 \times 10^{308}$. |
| `fma(a, b, c)` | Single-rounding $(a \times b) + c$ (maps to `vfmadd213sd` / `fmadd` without intermediate rounding loss). |
| `fpclassify(x)` | Classifies `FP_NORMAL`, `FP_SUBNORMAL` (10–100x slower on some older CPUs unless FTZ/DAZ set), `FP_ZERO`, `FP_INFINITE`, `FP_NAN`. |

---

## 8. Debugging C Binaries with Sanitizers, Valgrind & GridLock

### Local Crash, Leak & Memory-Corruption Commands

```bash
# Run under Valgrind Memcheck (detects uninitialized jumps, invalid reads/writes, exact leak stacks)
valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes ./kernel

# Multi-rank MPI run with per-rank Valgrind logs (suppresses OpenMPI/PMIx benign startup noise if needed)
mpirun -np 4 valgrind --log-file=vg.rank.%q{OMPI_COMM_WORLD_RANK}.log ./mpi_kernel
```

### GridLock Low-Level C Debugging Workflows

1. **Macro Expansion at Breakpoints (`-g3`):**
   * Compile with `gcc -g3 -O0` so DWARF `.debug_macro` embeds `#define` constants and bitmasks. Inside GridLock's **GDB Console** or **Expression Evaluator**, evaluate macro expressions directly (`print ALIGN_UP_POW2(len, 64)` or `macro expand CHECK_MPI(rc, comm)`).
2. **Raw Hex Dump, Cross-Rank Memory Diffs & Typed Struct Overlays (`Memory View`):**
   * Open **Memory View** (`Alt+4` / bottom **Debug** rail) -> enter any pointer expression (`pkt`, `&grid[i * nx]`, `0x7fffffffe120`) -> select element format (`Hex8`, `Int32`, `Float64`) or apply a **Typed Struct Overlay** (`(struct MpiPacket*)pkt`) to decode fields live over raw bytes.
   * Enable **`Pin Rank` + `Diff Ranks`** in **Memory View** to highlight exact byte divergences between two MPI ranks' buffers (ideal for catching off-by-one `memcpy` halo transfers or endianness corruption).
3. **Hardware Read/Write Watchpoints on Heap Corruption:**
   * When an unknown pointer overwrites `pkt->payload_bytes` or a struct function pointer, right-click the field in **Variables** (or its address in **Registers** / **Memory View**) -> **Set Hardware Write Watchpoint** (`watch -l pkt->payload_bytes`). x86-64 `DR0–DR3` / ARMv8 hardware debug registers trap the exact instruction mutating those 4–8 bytes at full native execution speed!
4. **Linked-List, Ring-Buffer & Intrusive Tree Inspection (`Pointer & Struct Graph Visualizer`):**
   * Open **Tools -> Pointer & Struct Graph Visualizer...** on C intrusive list heads (`list->head`, `rb_root`) to map `next`/`prev`/`left`/`right` pointer topologies visually and spot broken back-pointers or `0xdeadbeef` / dangling heap links before a `SIGSEGV` occurs.
5. **Heap & `/proc/<pid>/smaps` Footprint (`Memory Profiler`):**
   * Open the **Memory Profiler** view while paused to inspect virtual memory mappings, RSS/PSS growth, stack vs. anonymous `mmap` arenas, and allocation hotspots per rank.

### Essential GDB / GridLock Console Expressions for C Pointers, Arrays & Bitmasks

| Inspection Goal | GDB / GridLock Console Expression | Output / Behavior |
| :--- | :--- | :--- |
| **Inspect dynamic heap array slice** | `print *buf@32` or `print *(double (*)[16])ptr` | Expands 32 elements from a decayed `double *buf` pointer (works in **Watch** & **GDB Console**!). |
| **Pretty-print C struct & union fields** | `set print pretty on` then `print *pkt` | Formats nested struct fields one per line with indentation. |
| **Show exact struct offsets & padding** | `ptype /o struct MpiPacket` | Prints `/* offset, size */` table for every field, bitfield, and alignment hole. |
| **Examine raw memory words (`x/FMT`)** | `x/16gx pkt` / `x/8fg &A[i][0]` | Dumps 16 giant (`8-byte`) hex words or 8 `double`s at target virtual address. |
| **Print bitfields / masks in binary** | `print /t status_reg` | Renders integer in base-2 binary (`10110010`) alongside GridLock's **Programmer's Calculator** (`Ctrl+Alt+C`). |
| **Resolve function pointer target** | `info symbol vtbl->send_bytes` | Maps a raw function pointer address back to its exact C function name and `.so` module. |

---

## 9. Official Standards & Reference Links

* [cppreference.com - ISO C11 / C17 / C23 Reference](https://en.cppreference.com/w/c) - complete standard library headers, operator precedence, integer conversion rules, and C23 updates.
* [SEI CERT C Coding Standard (Carnegie Mellon)](https://wiki.sei.cmu.edu/confluence/display/c/SEI+CERT+C+Coding+Standard) - authoritative secure systems rules for integer overflow (`INT32-C`), memory management (`MEM30-C`), and strings (`STR31-C`).
* [Linux man-pages Project (`man7.org`, Sections 2 & 3)](https://man7.org/linux/man-pages/index.html) - canonical Linux syscall (`man 2`) and glibc/POSIX C library (`man 3`) specifications (also searchable offline via `F1` / **`MAN PAGES`** inside GridLock's **Reference Manual**).

---

## Video Tutorials & Walkthroughs

* [C Programming Tutorial for Beginners (freeCodeCamp.org Playlist)](https://m.youtube.com/playlist?list=PLeuIRKJDNouPhUsQidWnUNPiWsWpjhFvE) - freeCodeCamp's full C fundamentals course covering pointers, memory addresses, structs, and file I/O.
* [C Programming Full Course for Beginners](https://www.youtube.com/watch?v=dnfHGWEOT0A) - complete walkthrough of C syntax, pointers, dynamic allocation, and data structures.
