# Fortran (Fortran 90 / 2003 / 2008 / 2018) Scientific & HPC Reference

Authoritative engineering reference for modern **ISO Fortran (Fortran 90/95, 2003, 2008, and 2018)** in scientific computing and HPC, covering free-form program units and `implicit none`, portable `iso_fortran_env` kinds, **column-major** memory layout and array descriptors/slicing, `intent` and `allocatable` vs. `pointer` semantics, `do concurrent` / Coarrays / `mpi_f08`, `iso_c_binding` C/C++ interoperability, and DWARF Fortran debugging inside GridLock.

> **Companion Reference Manuals:** [Reference Index](README.md) · [C++ (C++17/20/23)](CPP.md) · [C (C11/17/23)](C.md) · [GDB](GDB.md) · [MPI](MPI.md) · [OpenMP](OpenMP.md) · [POSIX Threads](Pthreads.md) · [x86-64 Assembly](ASM-x86_64.md) · [ARMv8-A Assembly](ASM-ARMv8.md)

---

## 1. Free-Form Source Layout, `implicit none` & Program Units

Modern Fortran uses **free-form source** (`.f90`, `.f95`, `.f03`, `.f08`, `.f18`; uppercase `.F90` triggers the C preprocessor `cpp` automatically in `gfortran`, `ifx`, `nvfortran`, and `flang-new`). Legacy fixed-form column-6/column-72 `.f`/`.f77` punch-card rules do **not** apply to `.f90+`:

* **Case-Insensitive Identifiers:** `SolverStep`, `solverstep`, and `SOLVERSTEP` refer to the exact same entity (lowered to lowercase in DWARF debug info and ELF symbols).
* **Line Continuation & Comments:** `!` starts an inline comment to end-of-line (`!$omp` is an OpenMP sentinel when compiled with `-fopenmp`). Trailing `&` continues a statement onto the next line (up to 132 characters per free-form line by default; pass `-ffree-line-length-none` in `gfortran` to lift the 132-column cap).
* **Mandatory `implicit none`:** Without `implicit none`, legacy Fortran silently auto-declares any misspelled variable starting with `I–N` as default `integer` and `A–H, O–Z` as single-precision `real`! **Always place `implicit none (type, external)`** (Fortran 2018; or `implicit none` in F90–2008) at the top of every `module` and `program` so both undeclared variables *and* untyped external procedures fail at compile time.

### Recommended Compiler & Runtime-Check Flags (`gfortran` / `ifx` / `flang-new`)

```bash
# Interactive debug build (DWARF symbols + bounds/pointer/array-temporary checks + backtraces + FPE traps!)
gfortran -std=f2018 -g -O0 -fno-omit-frame-pointer \
    -Wall -Wextra -Wimplicit-interface -Warray-temporaries \
    -fcheck=all -fbacktrace \
    -ffpe-trap=invalid,zero,overflow \
    stencil.f90 -o stencil

# Hybrid MPI + OpenMP Fortran debug build (see docs/Tutorial-Fortran-OpenMP.md)
mpifort -g -O0 -fopenmp -fno-omit-frame-pointer \
    -fcheck=bounds,do,mem,pointer -fbacktrace \
    poisson_mpi_omp.f90 -o poisson_mpi_omp

# Vectorized HPC production build with DWARF frame/line symbols retained for GridLock & STAT
mpifort -O3 -g -fopenmp -fno-omit-frame-pointer -march=x86-64-v3 \
    poisson_mpi_omp.f90 -o poisson_rel
```

### Program Units & `module` Encapsulation (`private` Default + `use, only:`)

Encapsulate all constants, derived types, and procedures inside **`module`** units (never rely on bare `external` F77 subroutines without explicit interfaces, which disable compile-time argument rank/type/intent checking and break assumed-shape `(:)` arrays!):

```fortran
module mesh_kernels_mod
    use, intrinsic :: iso_fortran_env, only: int32, int64, real64
    implicit none (type, external)
    private                               ! Hide everything by default; export explicit public API
    public :: MeshConfig, axpy_2d, l2_norm_sq

    type :: MeshConfig
        integer(int32) :: nx = 0
        integer(int32) :: ny = 0
        real(real64)   :: dx = 1.0_real64
    end type MeshConfig

contains

    pure subroutine axpy_2d(alpha, x, y)
        real(real64), intent(in)    :: alpha
        real(real64), intent(in)    :: x(:, :)
        real(real64), intent(inout) :: y(:, :)
        integer(int32) :: i, j

        ! Column-major loop order: inner loop MUST stride over first index `i`!
        do j = 1, size(y, dim=2)
            do i = 1, size(y, dim=1)
                y(i, j) = y(i, j) + alpha * x(i, j)
            end do
        end do
    end subroutine axpy_2d

    pure real(real64) function l2_norm_sq(field) result(norm2)
        real(real64), intent(in) :: field(:, :)
        norm2 = sum(field * field)
    end function l2_norm_sq

end module mesh_kernels_mod
```

* **`block ... end block` (Fortran 2008):** Allows local variable declarations scoped tightly inside the middle of an executable section (e.g., temporary diagnostic buffers inside an `if` branch).
* **`submodule (parent_mod) impl_submod` (Fortran 2008):** Separates `module subroutine`/`module function` implementations from a `module` interface file, eliminating cascading recompilation waterfalls across large HPC codebases.

---

## 2. Intrinsic Types & Portable `iso_fortran_env` Kind Parameters

**Never** write non-standard `REAL*8` or raw compiler-dependent `kind=8` (`NAG Fortran` uses `1, 2, 3` for kinds rather than byte counts!). Import exact bit-width kind constants from intrinsic **`iso_fortran_env`** (Fortran 2008+) or decimal precision via `selected_real_kind(p, r)`:

| Intrinsic Type | `iso_fortran_env` Kind | Width & IEEE-754 Mapping | Literal Suffix Example (**Critical Trap!**) |
| :--- | :--- | :--- | :--- |
| `integer(int8)` / `int16` | `int8`, `int16` | 8-bit / 16-bit signed integer (Fortran has no unsigned integers) | `127_int8`, `1024_int16` |
| `integer(int32)` | `int32` | 32-bit signed (`-2,147,483,648 .. 2,147,483,647`) | `42_int32` |
| `integer(int64)` | `int64` | 64-bit signed (required for global cell counts $> 2 \times 10^9$) | `10000000000_int64` |
| `real(real32)` | `real32` | 32-bit IEEE-754 binary32 (~7 decimal digits) | `1.0_real32`, `3.1415927e0_real32` |
| `real(real64)` | `real64` | 64-bit IEEE-754 binary64 (~15–17 decimal digits) | **`0.1_real64`**, **`1.0e-12_real64`** |
| `real(real128)` | `real128` | 128-bit quad precision (software or hardware binary128) | `1.0_real128` |
| `complex(real64)` | `real64` | Pair `(re, im)` of two contiguous `real(real64)` (`16 B`) | `(1.0_real64, -0.5_real64)` or `cmplx(a, b, kind=real64)` |
| `logical` | default `logical` | Boolean (`.true.` / `.false.`); use `logical(c_bool)` for C ABI | `.true.`, `.false.` (operators: `.and.`, `.or.`, `.not.`, `.eqv.`, `.neqv.`) |
| `character(len=n)` / `len=:` | default ASCII / ISO-10646 | Fixed-length padded or `character(len=:), allocatable` string | `trim(filename)` strips trailing space padding |

> [!WARNING]
> **Two Classic Fortran Precision Bugs:**
> 1. **Unsuffixed Floating-Point Literals:** Writing `real(real64) :: dt = 0.1` evaluates `0.1` in **single-precision 32-bit `real`** (`0.10000000149011612`) before widening to 64-bit! Always append **`_real64`** (`0.1_real64`).
> 2. **`cmplx(x, y)` Without `kind=`:** Even when `x` and `y` are `real(real64)`, `cmplx(x, y)` truncates both components to **single precision** by Fortran 77 compatibility rules unless you pass **`cmplx(x, y, kind=real64)`**!

---

## 3. Column-Major Array Layout, Slicing, Descriptors & Whole-Array Intrinsics

### Column-Major (Fortran) vs. Row-Major (C / C++) Memory Order

Fortran stores multi-dimensional arrays in **column-major** order (**first subscript varies fastest / stride-1 in memory**) and defaults to **1-based indexing** (`1:N`, though arbitrary bounds like `0:N+1` for ghost-cell halos are first-class!):

For a $3 \times 2$ matrix (`real(real64) :: A(3, 2)` in Fortran vs. `double A[3][2]` in C):

| Linear Memory Offset | Fortran `A(3, 2)` Element (**Stride-1 = `i`**) | C / C++ `A[3][2]` Element (**Stride-1 = `j`**) |
| :---: | :---: | :---: |
| `+0 B` | `A(1, 1)` | `A[0][0]` |
| `+8 B` | **`A(2, 1)`** | **`A[0][1]`** |
| `+16 B` | `A(3, 1)` | `A[1][0]` |
| `+24 B` | `A(1, 2)` | `A[1][1]` |
| `+32 B` | `A(2, 2)` | `A[2][0]` |
| `+40 B` | `A(3, 2)` | `A[2][1]` |

* **Loop Ordering Rule:** In Fortran `A(i, j, k)`, always nest **`do k` (outer) -> `do j` (middle) -> `do i` (innermost)** so the innermost loop streams sequentially across contiguous 64-byte cache lines and vectorizes cleanly into AVX2/AVX-512/SVE loads! Reversing loop order (`do i` outer, `do j` inner) causes stride-$N_x$ cache thrashing (often a **5x–20x slowdown**).
* **Custom Halo Bounds:** `real(real64), allocatable :: u(:, :)` allocated as `allocate(u(0:nx+1, 0:ny+1))` preserves `0` and `nx+1` ghost cells! **Caution:** When passing `u` to an assumed-shape dummy argument `real(real64) :: arr(:, :)`, lower bounds **reset to `1` inside the callee** unless declared `arr(0:, 0:)`! Query `lbound(arr, 1)` and `ubound(arr, 1)` when bounds matter.

### Array Sections, Non-Contiguous Strides & Copy-In / Copy-Out Pitfalls

```fortran
real(real64) :: u(0:101, 0:101)

u(1:100, 1:100) = 0.0_real64   ! Interior domain slice
u(:, 0)         = u(:, 1)      ! CONTIGUOUS column slice (stride-1 in memory: fast!)
u(0, :)         = u(1, :)      ! NON-CONTIGUOUS row slice (stride = 102 doubles between elements!)
u(1:99:2, 1)    = -1.0_real64  ! Stride-2 slice: start=1, stop=99, step=2
```

> [!IMPORTANT]
> **Hidden Heap Temporary on MPI Non-Contiguous Slices:** Passing a **column** `u(:, 1)` to `MPI_Isend` is contiguous in Fortran memory, whereas passing a **row** `u(1, :)` is strided! If an `MPI_Isend` buffer is non-contiguous, the compiler may allocate a hidden **copy-in temporary array** (`-Warray-temporaries`) that is **freed immediately when `MPI_Isend` returns**-corrupting or crashing asynchronous RDMA before `MPI_Wait` completes! Always pack strided Fortran halo rows into a `contiguous` scratch buffer or use `MPI_Type_vector`, and mark asynchronous MPI buffers `asynchronous`!

### Dummy Array Argument Passing Conventions

| Dummy Declaration | Example | Descriptor Passed? | Safety, Contiguity & When to Use |
| :--- | :--- | :---: | :--- |
| **Assumed-Shape (Default!)** | `real(real64), intent(inout) :: a(:, :)` | Yes (`CFI_cdesc_t` / dope vector: base, bounds, strides) | **Recommended for modern Fortran:** handles arbitrary strided slices without copying; add `contiguous` attribute (`real(real64), contiguous, intent(inout) :: a(:, :)`) on hot kernels to guarantee unit stride-1 vectorization. |
| **Explicit-Shape** | `real(real64), intent(inout) :: a(nx, ny)` | No (raw base address) | Requires caller buffer to be contiguous-passing a non-contiguous slice `u(1:nx:2, :)` silently triggers a **copy-in / copy-out heap temporary**! |
| **Assumed-Size (Legacy F77)** | `real(real64) :: a(lda, *)` | No (raw base address) | Upper bound of last dimension unknown (`size(a)` illegal, no bounds check). Use only when calling legacy BLAS/LAPACK F77 interfaces (`dgemm`). |
| **Assumed-Rank (F2018)** | `type(*), dimension(..) :: buf` | Yes (any rank $0 \dots 15$) | Used by `use mpi_f08` choice-buffer interfaces and C `ISO_Fortran_binding.h` wrappers. |

### High-Value Whole-Array & Inquiry Intrinsics

| Category | Intrinsics & Semantics |
| :--- | :--- |
| **Shape & Bounds Inquiry** | `size(a [, dim])`, `shape(a)`, `lbound(a [, dim])`, `ubound(a [, dim])`, `is_contiguous(a)` (F2008), `allocated(a)`, `associated(p)`. |
| **Reductions (`mask=` & `dim=` optional)** | `sum(a, mask=a>0)`, `product(a)`, `minval(a)`, `maxval(a)`, `minloc(a)`, `maxloc(a)`, `any(mask)`, `all(mask)`, `count(mask)`, `norm2(v)` (F2008 overflow-safe Euclidean $L_2$ norm!). |
| **Linear Algebra & Structural** | `dot_product(x, y)` (conjugates `x` if complex!), `matmul(A, B)` (prefer BLAS `dgemm` for large $N > 64$), `transpose(A)`, `reshape(src, [m, n])`, `pack(a, mask)`, `unpack(vec, mask, field)`, `spread(v, dim, ncopies)`. |
| **Masked Assignment** | `where (u < 0.0_real64) u = 0.0_real64` (vectorizable elementwise mask; note **`forall` was obsolescent in Fortran 2018**-use `do concurrent` or standard `do` loops instead!). |

---

## 4. Procedure Semantics (`intent`, `pure`, `elemental`) & `allocatable` vs. `pointer`

### Dummy Argument `intent` & Purity Contracts

| Attribute | Compiler Guarantee & Subtle Pitfall |
| :--- | :--- |
| `intent(in)` | Read-only inside procedure; compiler rejects writes and allows passing expressions/literals. |
| **`intent(out)`** | **Trap:** On entry, an `allocatable` dummy argument with `intent(out)` is **automatically deallocated**, and derived-type components revert to default initializers! Use **`intent(inout)`** whenever updating an already-allocated buffer in place! |
| `intent(inout)` | Must correspond to a definable variable at the callsite; preserves incoming allocation and contents. |
| `optional` | Test **`if (present(tol)) then`** *before* reading `tol` (evaluating an absent optional argument without guarding `present()` segfaults!). |
| `value` (F2003) | Pass-by-value copy (default in Fortran is pass-by-reference/address! Essential for `bind(c)` C scalars like `integer(c_int), value :: n`). |
| `pure` / `elemental` | No external side effects (`no global state mutation`, `no I/O`, `error stop` allowed in F2018). `elemental` defines a scalar function (`elemental real(real64) function relu(x)`) that automatically broadcasts over arrays of any rank! |

### Prefer `allocatable` Over `pointer` (99% of Scientific Fortran)

Unlike C pointers, a Fortran **`allocatable`** array owns its memory exclusively, **cannot alias** any other variable (giving the compiler automatic C-`restrict`-grade vectorization!), and **automatically deallocates itself on scope exit** (leak-free RAII semantics-even for `allocatable` components inside nested derived types!):

```fortran
subroutine step_workspace(nx, ny, status_ok)
    integer(int32), intent(in) :: nx, ny
    logical, intent(out)       :: status_ok
    real(real64), allocatable  :: scratch(:, :), next_buf(:, :)
    integer(int32)             :: istat
    character(len=128)         :: emsg

    allocate(scratch(nx, ny), source=0.0_real64, stat=istat, errmsg=emsg)
    if (istat /= 0) then
        status_ok = .false.
        return
    end if

    ! Zero-copy O(1) swap/transfer without reallocating (ideal for double-buffered stencil ping-pong):
    allocate(next_buf(nx, ny), source=1.0_real64)
    call move_alloc(from=next_buf, to=scratch) ! `scratch` now owns `next_buf`; `next_buf` becomes unallocated!
    status_ok = .true.
    ! `scratch` is automatically deallocated here on return - zero memory leaks!
end subroutine step_workspace
```

* Reserve **`pointer` + `target`** strictly for genuine aliasing (linked data structures, sliding window views `win => grid(2:nx-1, 2:ny-1)`, or wrapping raw C pointers via `c_f_pointer`). A Fortran `pointer` may point to **non-contiguous strided targets**, disables non-aliasing vectorization assumptions unless marked `contiguous`, and does **not** auto-deallocate on scope exit! Always initialize pointers (`real(real64), pointer :: p(:) => null()`).

### Derived Types, Type-Bound Procedures (F2003) & SoA vs. AoS Vectorization

Modern Fortran 2003/2008 supports object-oriented derived types with type-bound procedures (`contains`), inheritance (`extends`), and polymorphic dispatch (`class(Type)`), while keeping **Structure-of-Arrays (SoA)** data layout for SIMD throughput:

```fortran
module field_state_mod
    use, intrinsic :: iso_fortran_env, only: int32, real64
    implicit none (type, external)
    private
    public :: FluidState2D

    ! Structure-of-Arrays (SoA) derived type: each physical field is a contiguous 2D array
    ! (far faster for AVX-512 / SVE stencil vectorization than an Array-of-Structures `Cell(nx, ny)`!)
    type :: FluidState2D
        integer(int32) :: nx = 0
        integer(int32) :: ny = 0
        real(real64), allocatable :: rho(:, :)
        real(real64), allocatable :: u(:, :)
        real(real64), allocatable :: v(:, :)
        real(real64), allocatable :: p(:, :)
    contains
        procedure :: init        => fluid_init
        procedure :: kinetic_sum => fluid_kinetic_sum
    end type FluidState2D

contains

    subroutine fluid_init(self, nx, ny)
        class(FluidState2D), intent(out) :: self
        integer(int32), intent(in)       :: nx, ny
        self%nx = nx
        self%ny = ny
        allocate(self%rho(nx, ny), source=1.0_real64)
        allocate(self%u(nx, ny), self%v(nx, ny), self%p(nx, ny), source=0.0_real64)
    end subroutine fluid_init

    pure real(real64) function fluid_kinetic_sum(self) result(ke)
        class(FluidState2D), intent(in) :: self
        ke = 0.5_real64 * sum(self%rho * (self%u**2 + self%v**2))
    end function fluid_kinetic_sum

end module field_state_mod
```

### Modern Binary Stream I/O (`newunit=`, `access='stream'`) & `ieee_arithmetic`

* **Always use `newunit=uid`** (Fortran 2008) instead of hardcoded unit numbers (`open(10, ...)` collides across libraries!) and check `iostat=` + `iomsg=`.
* **Raw Binary Checkpoint Files (`access='stream'`):** Legacy Fortran `form='unformatted'` (sequential access) wraps every `write` statement in hidden 4-byte head/tail record-length markers that break C/Python/NumPy/ParaView binary readers! Use **`access='stream', form='unformatted'`** for raw headerless C-compatible byte streams:

```fortran
subroutine write_raw_checkpoint(path, field, ok)
    use, intrinsic :: iso_fortran_env, only: int32, real64
    use, intrinsic :: ieee_arithmetic, only: ieee_is_finite
    character(len=*), intent(in) :: path
    real(real64), intent(in)     :: field(:, :)
    logical, intent(out)         :: ok
    integer(int32)               :: uid, ios
    character(len=256)           :: msg

    ! Guard checkpoint output against silent NaN / Inf corruption before touching disk:
    if (.not. all(ieee_is_finite(field))) then
        ok = .false.
        return
    end if

    open(newunit=uid, file=trim(path), access="stream", form="unformatted", &
         status="replace", action="write", iostat=ios, iomsg=msg)
    if (ios /= 0) then
        ok = .false.
        return
    end if

    write(uid, iostat=ios, iomsg=msg) int(shape(field), int32), field
    close(uid)
    ok = (ios == 0)
end subroutine write_raw_checkpoint
```

### Portable High-Resolution Timing, CLI Arguments & Clean Termination (`F2003 / F2018`)

Avoid non-portable `etime` / `iargc` extensions; use standard Fortran 2003/2018 intrinsics:

```fortran
subroutine parse_cli_and_benchmark()
    use, intrinsic :: iso_fortran_env, only: int64, real64, error_unit, output_unit
    integer(int64)    :: t0, t1, count_rate
    real(real64)      :: elapsed_sec
    character(len=64) :: arg1
    integer           :: status_len, rc

    if (command_argument_count() >= 1) then
        call get_command_argument(1, arg1, length=status_len, status=rc)
    end if

    ! Monotonic integer clock (prefer int64 counters so count_rate never wraps every few seconds!):
    call system_clock(count=t0, count_rate=count_rate)
    ! ... run solver kernel ...
    call system_clock(count=t1)
    elapsed_sec = real(t1 - t0, real64) / real(count_rate, real64)
    write(output_unit, '(A, F10.6, A)') "Kernel wall time: ", elapsed_sec, " s"

    ! Fatal error termination with non-zero POSIX exit status (F2008/F2018; allowed inside `pure` in F2018!):
    if (elapsed_sec < 0.0_real64) error stop "Monotonic clock regression"
end subroutine parse_cli_and_benchmark
```

---

## 5. Parallel Fortran: `do concurrent`, Coarrays, OpenMP & `use mpi_f08`

### 1. `do concurrent` (Fortran 2008 / 2018 / 2023 Data-Parallel Loops)

Asserts zero cross-iteration dependencies and explicit `local(...)` / `shared(...)` / `reduce(...)` locality specifiers (offloadable directly to multi-core CPUs or GPUs via `nvfortran -stdpar=gpu` / `ifx` / `gfortran -ftree-parallelize-loops`):

```fortran
do concurrent (integer(int32) :: j = 2:ny-1, i = 2:nx-1) local(laplacian)
    laplacian = u(i-1, j) + u(i+1, j) + u(i, j-1) + u(i, j+1) - 4.0_real64 * u(i, j)
    u_new(i, j) = u(i, j) + dt * alpha * laplacian
end do
```

### 2. Coarray Fortran PGAS (`codimension[*]`, `this_image()`, `num_images()`)

Fortran 2008/2018 embeds Partitioned Global Address Space (PGAS) SPMD parallelism directly into the language syntax (compiled via OpenCoarrays `caf` / `cafrun -n 8` with `gfortran -fcoarray=lib`, or Intel `ifx -coarray`):

```fortran
real(real64) :: halo_right[*], halo_left[*]   ! Scalar coarray replicated across 1..num_images()
integer      :: me, nimgs, right_neighbor

me    = this_image()
nimgs = num_images()
right_neighbor = mod(me, nimgs) + 1

halo_left[right_neighbor] = local_edge_val    ! One-sided remote put to neighbor image!
sync all                                      ! Collective image barrier + memory fence
call co_sum(global_energy)                    ! F2018 intrinsic collective reduction across images
```

### 3. Modern `use mpi_f08` vs. Legacy `use mpi` / `include 'mpif.h'`

**Never** use `include 'mpif.h'` in new Fortran code (zero compile-time argument checking-forgetting `ierr` corrupts the stack silently!). Prefer **`use mpi_f08`**:
* Distinct strongly typed handles (`type(MPI_Comm)`, `type(MPI_Request)`, `type(MPI_Status)`) instead of raw `integer` handles.
* Assumed-rank `type(*), dimension(..)` choice buffers with compile-time checking and **optional `ierror`** argument!
* Pass **`MPI_DOUBLE_PRECISION`** (or `MPI_REAL8`) matching `real(real64)` and mark non-blocking `MPI_Isend`/`MPI_Irecv` buffers with the **`asynchronous`** attribute so aggressive optimizers never hoist reads/writes across `MPI_Wait`!

```fortran
! Hybrid MPI (`mpi_f08`) + OpenMP 1D domain-decomposed column halo exchange (contiguous in Fortran!):
subroutine exchange_x_halos_and_relax(u, nx_loc, ny, left_rank, right_rank, comm, global_l2)
    use, intrinsic :: iso_fortran_env, only: int32, real64
    use mpi_f08
    implicit none
    integer(int32), intent(in)  :: nx_loc, ny, left_rank, right_rank
    type(MPI_Comm), intent(in)  :: comm
    real(real64), asynchronous, intent(inout) :: u(0:nx_loc+1, 0:ny+1)
    real(real64), intent(out)   :: global_l2

    type(MPI_Request) :: reqs(4)
    real(real64)      :: local_sq, diff
    integer(int32)    :: i, j

    ! Columns u(0, :), u(1, :), u(nx_loc, :), u(nx_loc+1, :) are non-contiguous if sliced along dim 2!
    ! Wait: in u(0:nx_loc+1, 0:ny+1), a fixed column `u(:, j)` IS contiguous in memory!
    ! Decomposing along Y (`j = 1..ny_loc`) makes halo planes `u(:, 0)` and `u(:, ny_loc+1)` 100% stride-1 contiguous:
    call MPI_Irecv(u(0, 0),      nx_loc + 2, MPI_DOUBLE_PRECISION, left_rank,  10, comm, reqs(1))
    call MPI_Irecv(u(0, ny + 1), nx_loc + 2, MPI_DOUBLE_PRECISION, right_rank, 11, comm, reqs(2))
    call MPI_Isend(u(0, ny),     nx_loc + 2, MPI_DOUBLE_PRECISION, right_rank, 10, comm, reqs(3))
    call MPI_Isend(u(0, 1),      nx_loc + 2, MPI_DOUBLE_PRECISION, left_rank,  11, comm, reqs(4))
    call MPI_Waitall(4, reqs, MPI_STATUSES_IGNORE)

    local_sq = 0.0_real64
    !$omp parallel do default(none) shared(u, nx_loc, ny) private(i, j, diff) reduction(+:local_sq)
    do j = 1, ny
        do i = 1, nx_loc
            diff = 0.25_real64 * (u(i-1, j) + u(i+1, j) + u(i, j-1) + u(i, j+1)) - u(i, j)
            local_sq = local_sq + diff * diff
        end do
    end do
    !$omp end parallel do

    call MPI_Allreduce(local_sq, global_l2, 1, MPI_DOUBLE_PRECISION, MPI_SUM, comm)
    global_l2 = sqrt(global_l2)
end subroutine exchange_x_halos_and_relax
```

> [!TIP]
> **Decompose Along the Last Dimension (`Y` or `Z`) in Fortran MPI:** Because Fortran arrays `u(i, j, k)` are contiguous along `i`, decomposing your MPI domain along the **outermost** index (`k` in 3D, `j` in 2D) makes every inter-rank boundary plane `u(:, :, k_halo)` a single **stride-1 contiguous block** that RDMA NICs transfer directly with zero packing overhead!

---

## 6. C & C++ Interoperability (`iso_c_binding`)

Standard **`use, intrinsic :: iso_c_binding`** (Fortran 2003 / 2018) guarantees portable binary ABI compatibility with C and `extern "C"` C++ without fragile trailing-underscore hacks (`foo_`):

| Fortran `iso_c_binding` Type | Matching C / C++ `extern "C"` Type | Passing Convention Note |
| :--- | :--- | :--- |
| `integer(c_int)` / `integer(c_int64_t)` | `int` / `int64_t` | Add **`value`** in Fortran to match C `int n`; omit `value` to match `int *n`. |
| `real(c_float)` / `real(c_double)` | `float` / `double` | Fortran `A(nx, ny)` arrives in C as linear `double *A` where `A[j * nx + i]` == Fortran `A(i+1, j+1)`! |
| `integer(c_size_t)` | `size_t` | Signed 64-bit integer with C `size_t` bit width. |
| `logical(c_bool)` | `bool` / `_Bool` | **Do not** pass default 4-byte Fortran `logical` to 1-byte C `bool`! |
| `type(c_ptr)` / `type(c_funptr)` | `void *` / `void (*)(void)` | `c_loc(target_var)` takes C address; `call c_f_pointer(cptr, fptr, [nx, ny])` wraps C heap pointer into Fortran array pointer; test `c_associated(cptr)`. |
| `character(kind=c_char), intent(in) :: s(*)` | `const char *s` | **Fortran strings are NOT NUL-terminated!** Always append **`// c_null_char`** (`trim(path) // c_null_char`) when calling C! |

```fortran
module c_bridge_mod
    use, intrinsic :: iso_c_binding, only: c_int, c_double, c_char, c_null_char
    implicit none (type, external)

    interface
        ! Calls C function: int c_smoother_2d(int nx, int ny, double *field, const char *tag);
        integer(c_int) function c_smoother_2d(nx, ny, field, tag) bind(c, name="c_smoother_2d")
            import :: c_int, c_double, c_char
            integer(c_int), value         :: nx, ny
            real(c_double), intent(inout) :: field(nx, *)
            character(kind=c_char), intent(in) :: tag(*)
        end function c_smoother_2d
    end interface
end module c_bridge_mod
```

---

## 7. Debugging Fortran Applications in GridLock

Fortran compilers emit DWARF (`DW_LANG_Fortran08` / `DW_LANG_Fortran18`) with several conventions worth knowing when inspecting hybrid Fortran + MPI/OpenMP binaries (for a complete hands-on exercise, see [Hybrid MPI + OpenMP Fortran Tutorial](../Tutorial-Fortran-OpenMP.md)):

1. **Case-Insensitive DWARF Lowering & Module Symbols:**
   * `gfortran` and `flang-new` lower variable and procedure identifiers to **lowercase** in DWARF (`TemperatureField` appears as `temperaturefield` in **Variables** and `print temperaturefield`).
   * Module-level variables and procedures inside `module mesh_kernels_mod` carry qualified DWARF names (`mesh_kernels_mod::axpy_2d`) while the underlying ELF symbol in **Symbols** / **Disassembly** mangles as `__mesh_kernels_mod_MOD_axpy_2d` (GFortran) or `mesh_kernels_mod_mp_axpy_2d_` (Intel `ifx`). GridLock resolves gutter breakpoints cleanly regardless of case.
2. **1-Based Array Descriptors & Slicing in `Variables`, `Watch` & `GDB Console`:**
   * Assumed-shape `(:)` and `allocatable` Fortran arrays carry full runtime DWARF lower/upper bound descriptors-expanding `u` in GridLock's **Variables** tree displays exact custom bounds (such as `(0:101, 0:101)`) automatically!
   * In **GDB Console** or **Watch (`DifferentialGrid`)** (when stopped in a Fortran frame where `show language` is `fortran`), index arrays with Fortran parentheses and 1-based slices:
     * `print u(1, 1)` - single element
     * `print u(1:8, 1)` - contiguous 8-element column slice across all MPI ranks in **Watch**!
     * `whatis u` / `ptype u` - shows exact runtime dimensions, e.g., `real(kind=8) (0:101,0:101), allocatable`.
3. **Visualizing Column-Major Fields in `Array & Field Plotter` (`Ctrl+Alt+G`):**
   * Plot 1D profiles (`u(:, j_mid)`) across ranks to spot halo-exchange sign or boundary discontinuities, or plot 2D fields noting that Fortran's contiguous fast axis in memory is the first index `i` (`1..nx`).
4. **OpenMP Private/Shared Fortran Variables (`OpenMP Inspector`):**
   * Inside `!$omp parallel do private(i, j, lap)`, GFortran outlines the parallel region into `MAIN__._omp_fn.0` and packs `shared` variables into a `.omp_data_i` struct while keeping `private` variables on each worker thread's stack. Switch logical threads in GridLock's **OpenMP Inspector** or **Call Stack** thread selector (with **`Hide OMP`** toggled as needed) to inspect per-thread private loop indices and detect accidental shared-variable race conditions.
5. **Catching Bounds Violations Live Inside GridLock:**
   * Compile with `-g -O0 -fcheck=all` so out-of-bounds array subscripts (`Index '102' of dimension 1 of array 'u' above upper bound of 101`) or unallocated pointer dereferences trap immediately inside the live rank with the full Fortran call stack open in GridLock.

### GDB / GridLock Console Cheat Sheet for Fortran Frames

| Task | GDB / GridLock Console Command | Notes |
| :--- | :--- | :--- |
| **Confirm Fortran expression parser** | `show language` (or `set language fortran`) | Uses Fortran `()` array subscripts, `%` derived-type member access (`state%nx`), and `.and.` / `/=` operators. |
| **Print 1-based or custom-bound slice** | `print u(1:10, 1)` / `print state%rho(0:4, 1)` | Evaluates Fortran array section using live DWARF descriptor bounds. |
| **Inspect dynamic array bounds & type** | `ptype u` / `whatis state` | Displays `real(kind=8) (0:101, 0:101), allocatable` or `Type fluidstate2d`. |
| **Inspect module-level global variable** | `print mesh_kernels_mod::default_tol` | Accesses module state from any frame (falls back to `__mesh_kernels_mod_MOD_default_tol` if stripped of DWARF module scope). |
| **Break on module subroutine** | `break mesh_kernels_mod::axpy_2d` (or click gutter) | Resolves DWARF qualified procedure name across all MPI ranks. |
| **Inspect raw descriptor memory** | `x/16fg &u(1, 1)` | Dumps 16 contiguous `real(real64)` values down column `1` (`u(1,1) .. u(16,1)`). |

---

## 8. Official Standards & Reference Links

* [fortran-lang.org - Modern Fortran Community, Tutorials & Standard Library (`stdlib` / `fpm`)](https://fortran-lang.org/learn/) - idiomatic Fortran 2008/2018 best practices, package management, and quickstart guides.
* [GNU Fortran (`gfortran`) Manual](https://gcc.gnu.org/onlinedocs/gfortran/) - complete intrinsic procedure reference, `-fcheck` / `-ffpe-trap` runtime diagnostics, and OpenMP/Coarray flags.
* [ISO/IEC JTC1/SC22/WG5 Fortran Standards Committee](https://wg5-fortran.org/) - official Fortran 2018 and Fortran 2023 standard working drafts and feature summaries.

---

## Video Tutorials & Walkthroughs

* [Short Course: Introduction to Fortran (Texas A&M HPRC)](https://www.youtube.com/watch?v=4O5CPdi3VvY) - HPC-focused short course on Fortran 90/95 numerical computation, arrays, modules, and open-source compilers.
* [Fortran Tutorial (Derek Banas)](https://www.youtube.com/watch?v=__2UgFNYgf8) - dense single-video walkthrough of Fortran types, arrays, subroutines, modules, and `gfortran` compilation.
