# Hybrid MPI + OpenMP Debugging

GridLock supports single-host hybrid **MPI + OpenMP** debugging (`1..256` MPI ranks via the unified `kMaxMpiRanks = 256` ceiling), correlating each MPI rank with its active OpenMP teams, worker threads, tasks, and `MPI_Init_thread` concurrency contract.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/openmp-inspector-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/openmp-inspector-light.png">
  <img alt="Hybrid MPI + OpenMP workspace showing OpenMP Inspector in the Threading bottom category" src="screenshots/openmp-inspector-dark.png">
</picture>

---

## 1. Unified `MPI Rank -> OpenMP Team -> Thread / Task` Navigation

1. **Select MPI Rank:** Click a rank blade in **`Server Rack`** (or switch **`Scope:`** in **`Variables`** / **`#`** in the Command Palette, `1..256` ranks).
2. **Select OpenMP Team / Thread / Task:** Open the **`Threading`** category on the bottom-left activity rail to display **`OpenMP Inspector`** (`Teams & Barriers`, `Tasks & DAG`, `ICV Scopes`, `CPU & NUMA`).
3. **Synchronized Context Badges:** Focusing a thread in **`OpenMP Inspector`** (or clicking **`Jump to Straggler Thread`** / **`Focus Thread`**) switches GDB/LLDB frame context and updates the correlated **`Rank R -> Team #T -> OMP #K (Task #X)`** context badge across **`Call Stack`**, **`Variables`**, and **`OpenMP Inspector`**.

---

## 2. `MPI_Init_thread` Concurrency Rules (`HybridMpiOmpAnalyzer`)

> [!NOTE]
> `HybridMpiOmpAnalyzer` implements the rule checks below, and the UI currently calls `HybridMpiOmpAnalyzer::formatCorrelationBadge(...)` to format the `Rank -> Team -> OMP` badge. Continuous live concurrency linting is not yet wired into `OpenMpInspectorWidget` in production builds; verify thread-safety rules manually against your active stacks until that wiring is connected.

| `MPI_Init_thread` Level | Permitted `MPI_*` Calls | Flagged Violation |
| :--- | :--- | :--- |
| **`MPI_THREAD_SINGLE`** | Single-threaded execution only (`threads == 1`) | Any `MPI_*` call while `activeTeamThreads > 1` (`SingleLevelMultiThreadMpi`) |
| **`MPI_THREAD_FUNNELED`** | Only the thread that called `MPI_Init_thread` (typically master `omp_get_thread_num() == 0`) | Any `MPI_*` call from a thread other than the MPI-initializing thread (`FunneledNonMasterMpi`) |
| **`MPI_THREAD_SERIALIZED`** | Any thread, one at a time (externally locked) | Two or more threads on the same rank simultaneously inside `MPI_*` frames (`SerializedConcurrentMpi`) |
| **`MPI_THREAD_MULTIPLE`** | Concurrent `MPI_*` calls across threads | Permitted (no concurrency violation) |

---

## 3. Cross-Thread `DifferentialGrid` (`Track Across OpenMP Team Threads`)

To compare `private` or `firstprivate` variable values across all threads (`tid 0..T-1`) of an OpenMP team on the focused MPI rank:

1. Pause inside an OpenMP parallel region and open **`Variables`** (compiler-outlined `.omp_data_*` fields are unpacked automatically with `[shared]` / `[private]` / `[firstprivate]` / `[threadprivate]` tags).
2. Right-click any local or unpacked OpenMP variable and choose **`Track Across OpenMP Team Threads`**.
3. **`WATCH` (`DifferentialGrid`)** switches into OpenMP Team-Thread mode (`R<rank> / T0` .. `R<rank> / T<N-1>`), highlighting any thread whose value diverges from `tid 0`.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/tutorial_differential_grid-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/tutorial_differential_grid-light.png">
  <img alt="DifferentialGrid comparing variable values across parallel execution contexts" src="screenshots/tutorial_differential_grid-dark.png">
</picture>

---

## 4. OpenMP Breakpoint Predicates & EventPoint Triggers

### OpenMP Thread Predicate (`tid == K`) in `ConditionalBreakpointDialog`

Right-click a source gutter breakpoint to open the breakpoint popover:
- Check **`OpenMP Thread (tid ==):`** and pick a thread index (`0..255`), or pick **`omp_get_thread_num() == 0`** / **`omp_get_thread_num() > 0`** from **`Presets ▾`**.
- `ConditionalBreakpointDialog::effectiveCondition()` combines your boolean condition with `(omp_get_thread_num() == K)` automatically.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/breakpoint_popover-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/breakpoint_popover-light.png">
  <img alt="Conditional Breakpoint popover with OpenMP Thread (tid ==) predicate filter" src="screenshots/breakpoint_popover-dark.png">
</picture>

### OpenMP Runtime Triggers in `EventPointEditorDialog`

Open **Debug -> Execution Control Center...** (`Ctrl+Shift+B`) and create an MPI / Parallel EventPoint to configure OpenMP runtime triggers:
- **`OpenMP Parallel Enter`** (`GOMP_parallel` / `__kmpc_fork_call`)
- **`OpenMP Parallel Exit`**
- **`OpenMP Barrier Stall`** (`GOMP_barrier` / `__kmpc_barrier`)
- **`OpenMP Lock Contention`** (`omp_set_lock` / `#pragma omp critical`)

---

## 5. Unified Single-Host `256`-Rank Cap (`kMaxMpiRanks = 256`)

All single-host MPI rank controls and data structures share a single compile-time ceiling **`kMaxMpiRanks = 256`** (`src/core/mpi/MpiLimits.hpp`, `static_assert`-matched to `GRIDLOCK_PMPI_MAX_WORLD_RANKS`):
- Toolbar `-np` spinbox (`#toolbarRankSpin`), **`LaunchConfigDialog`**, **`ProjectSettingsDialog`**, **`ProjectWizard`**, **`DebuggerSettingsPage`**, **`CheckpointDialog`**, **`AttachProcessDialog`**, **`CommandPaletteDialog`**, **`ServerRackView`**, PMPI shared memory, RMA tracker, and deterministic replay traces all enforce `1..256` single-host ranks consistently.

---

## Related Guides

- [OpenMP / OMPD Inspector](OpenMP-OMPD-Inspector)
- [MPI Diagnostics and HPC Analysis](MPI-Diagnostics-and-HPC-Analysis)
- [MPI-3/4 One-Sided RMA Audits & Deterministic Wildcard Replay](MPI-RMA-and-Deterministic-Replay)
- [Hybrid MPI + OpenMP Fortran Tutorial](Tutorial-Fortran-OpenMP)
