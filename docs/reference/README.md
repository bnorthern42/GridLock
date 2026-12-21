# Language, Runtime & Assembly Reference Manuals

GridLock's standalone engineering reference manuals for parallel runtimes, multi-threading APIs, CPU architectures/calling conventions, systems and scientific programming languages, and command-line debugging-each tailored to Linux/HPC workloads and connected directly to GridLock's graphical inspectors.

> [!TIP]
> **In-App Offline Lookup (`F1`):** Press **`F1`** on any symbol or instruction inside GridLock (or open the bottom **Docs -> Reference Manual** panel via `Alt+7`) to browse offline Zeal/Dash `.docset` bundles, built-in MPI/ABI/ISA cards, these bundled reference guides, and asynchronous system `man` pages without leaving your debug session. See [Reference Manual and Package Manager Search](../Reference-Manual-and-Package-Search.md).

---

## 1. Debugger & CLI Reference

| Manual | Scope & GridLock Integration |
| :--- | :--- |
| **[GDB Reference](GDB.md)** | Core GDB CLI and `GDB/MI3` commands for compilation (`-g3 -O0`, `-Og`), execution control, conditional/rank-scoped breakpoints, hardware watchpoints, stack/thread inspection, `x/FMT` memory dumps, and multi-rank **GDB Console** broadcasting (GDB-focused; see the [GDB/MI vs LLDB-DAP Parity Matrix](../User-Manual-UI-and-Debugging#debugger-backend-parity-matrix-gdbmi-vs-lldb-dap) for backend differences). |

---

## 2. Parallel, Threading & Cluster Runtimes

| Manual | Scope & GridLock Integration |
| :--- | :--- |
| **[MPI (Message Passing Interface) Reference](MPI.md)** | MPI-3.1 / MPI-4.0 rank execution model, `MPI_Init_thread` levels, communicators and Cartesian topologies, blocking vs. non-blocking (`MPI_Isend`/`MPI_Irecv`) point-to-point messaging, collectives, derived datatypes, RMA windows, and diagnosing deadlocks, collective mismatches, and `MPIR`/`mqs_` message queues in GridLock. |
| **[OpenMP Reference](OpenMP.md)** | Fork-join thread teams, `#pragma omp parallel for` / `!$omp parallel do` scheduling (`static`, `dynamic`, `guided`), data-sharing clauses (`private`, `firstprivate`, `reduction`), task DAGs (`task`, `depend`), SIMD/target directives, `OMP_*` affinity variables, and **OpenMP OMPD Inspector** debugging. |
| **[POSIX Threads (Pthreads) Reference](Pthreads.md)** | `pthread_create` / `join` lifecycle, mutex types & lock-ordering hierarchies, condition-variable predicate loops, RW-locks, barriers, TLS, async-signal-safe multi-threaded signal handling (`pthread_sigmask` + `sigwait`), and `scheduler-locking` / TSan/Helgrind workflows. |
| **[Slurm Workload Manager Reference](Slurm.md)** | `slurmctld`/`slurmd`/`slurmdbd` + MUNGE architecture, `sinfo`/`sbatch`/`srun`/`salloc`/`squeue`/`sacct`/`sstat` cheat sheet, `#SBATCH` templates (OpenMP, MPI, hybrid, job arrays), PMIx/PMI-2 vs. `mpirun` launching, interactive debugging, and GridLock's local Slurm Docker test harness. |

---

## 3. Assembly & Calling Conventions

| Manual | Scope & GridLock Integration |
| :--- | :--- |
| **[x86-64 (AMD64) Assembly Reference](ASM-x86_64.md)** | Intel vs. AT&T syntax traps, 64/32/16/8-bit GPR aliasing (32-bit write zero-extension), `RFLAGS` & signed/unsigned `Jcc` conditions, `[base + index*scale + disp]` & `RIP`-relative addressing, **System V AMD64 ABI** (`RDI, RSI, RDX, RCX, R8, R9`, 16-B stack alignment, 128-B red zone), SSE2/AVX2/AVX-512 SIMD, Linux `syscall`, and `[Registers & ELF Symbols]` inspection. |
| **[ARMv8-A (AArch64) Assembly Reference](ASM-ARMv8.md)** | Fixed-width 32-bit A64 ISA, `X0–X30` / `W0–W30` / `XZR` / `LR` (`X30`) & 16-byte hardware-enforced `SP` alignment, `PSTATE`/`NZCV` flags, pre-/post-index `ldp`/`stp` & `adrp`+`add` PC-relative addressing, **AAPCS64** calling convention (`X0–X7`, `V0–V7`), LL/SC & LSE atomics, NEON & SVE, and native or `qemu-aarch64 -g` cross-debugging. |

---

## 4. Systems & Scientific Languages

| Manual | Scope & GridLock Integration |
| :--- | :--- |
| **[C++ (C++17 / C++20 / C++23) Reference](CPP.md)** | Translation units, C++20 modules & ODR/linkage (`extern "C"` firewalls), value categories (`lvalue`/`xvalue`/`prvalue`) & Rule of 0/5 move semantics, RAII (`unique_ptr`) vs. non-owning views (`span`, `string_view`, `mdspan`), `constexpr`/`consteval` & `concepts`, `optional`/`variant`/`expected`, STL container complexity & iterator invalidation, `jthread`/`atomic` memory orders, UB/Sanitizers, and DWARF/STL inspection. |
| **[C (C11 / C17 / C23) Reference](C.md)** | Integer promotions & `<stdint.h>` types, bitwise/precedence traps, array decay & contiguous 2D arrays vs. `double**`, `const` & `restrict` vectorization, struct alignment/padding/`offsetof` & versioned C99 vtables, `malloc`/`calloc`/`realloc` & safe `snprintf`/`memmove` idioms, `_Generic`, C11 `<stdatomic.h>`, POSIX `errno` & IEEE-754 `fenv.h` traps, and **Struct Layout** / **Memory View** / **Pointer Graph** debugging. |
| **[Fortran (Fortran 90–2018) Reference](Fortran.md)** | Free-form `.f90` layout & `implicit none`, `module` encapsulation, portable `iso_fortran_env` kinds (`real64` literal suffixes), **column-major** memory order vs. C row-major, assumed-shape `(:)` descriptors & non-contiguous slice MPI traps, `intent` & RAII `allocatable` vs. `pointer`, `do concurrent` / Coarrays / `use mpi_f08`, `iso_c_binding` C interop, and DWARF 1-based Fortran debugging. |
