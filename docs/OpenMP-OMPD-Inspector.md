# OpenMP Logical Region, Task, Sync, and Affinity Inspector (OMPD)

When debugging hybrid MPI + OpenMP scientific applications on a single host (`<= 256` ranks), raw OS thread IDs (`LWP` numbers) rarely match OpenMP's logical `omp_get_thread_num()` execution hierarchy, compiler-outlined closures hide shared/private variables inside `.omp_data_*` structs, and internal runtime frames (`GOMP_*`, `__kmpc_*`) bury user code inside call stacks. GridLock's **OpenMP Inspector** reveals nested parallel teams, multi-scope Internal Control Variables (ICVs), barrier stragglers, lock/critical deadlocks, `depend(in|out|inout)` task DAGs, and single-host Linux CPU/NUMA placement-backed automatically by `libompd.so` when available, with a GCC `libgomp` symbol/DWARF fallback and GDB/LLDB heuristic fallback when `libompd` is absent. See also the companion [OpenMP Reference](reference/OpenMP.md) and [POSIX Threads (Pthreads) Reference](reference/Pthreads.md).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/openmp_ompd_inspector-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/openmp_ompd_inspector-light.png">
  <img alt="OpenMP Inspector showing nested parallel teams, barrier straggler jump, CPU/NUMA pinning, task dependency DAG, multi-scope ICVs, and collapsed OpenMP runtime frames in Call Stack" src="screenshots/openmp_ompd_inspector-dark.png">
</picture>

---

## Nested Parallel Team Hierarchy, Multi-Scope ICVs, and GCC `libgomp` Fallback

**Why use it:** Understand nested `#pragma omp parallel` teams, verify effective OpenMP ICVs at every runtime scope, and retain full team/ICV visibility even on Linux hosts without `libompd.so`.

1. Launch or attach to a target compiled with debug symbols (`-g -O0 -fopenmp` for GCC/GFortran or `-g -O0 -qopenmp` for Intel `ifx`/`icpx`) and pause execution inside a parallel region (`F6` or a breakpoint).
2. Click the **Threading / OpenMP** parallel-fork icon on the bottom-left activity rail (positioned directly below the **MPI** icon and above **Terminal**), or toggle **`View -> Docks & Panels -> OpenMP Inspector`** / **`View -> Bottom Panels -> OpenMP Inspector`** (live checkmarks indicate active visibility).
3. Check the active inspection mode and data provenance in the header status badge:
   * **`OMPD: libompd` (measured runtime state):** Dynamically loads `libompd.so` (`omp-tools.h`) and traverses `address_space` -> `thread` -> enclosing `parallel` handle chains (`ompd_get_enclosing_parallel_handle`) -> generating and scheduling `task` handles.
   * **`OMPD: libgomp Fallback` (probed runtime symbols):** When `libompd.so` is absent on GCC targets, probes `gomp_thread`, `gomp_team`, and `gomp_icv` symbols/DWARF fields where available to reconstruct nested teams and ICVs.
   * **`OMPD: GDB Fallback` (inferred values):** When neither `libompd.so` nor `libgomp` internals are available, infers nested teams from outlined thread stacks and populates global ICVs from the **debugger process's** `OMP_*` environment variables and built-in defaults (not live target runtime memory). Verify inferred ICVs against the target before tuning, and expect fields such as task dependencies or nested runtime handles to be unavailable.
4. Use the four dedicated sub-tabs inside **`OPENMP INSPECTOR`** (`Teams & Barriers`, `Tasks & DAG`, `ICV Scopes`, and `CPU & NUMA`) sharing full bottom-panel height:
   * **`Teams & Barriers`:** Expand top-level **`Team #k (Level 1)`** rows and nested child **`Nested Team #m (Level 2+)`** rows; each worker row displays its logical OpenMP ID (`OMP 0`, `OMP 1`, ..., `[master]`), OS `TID`, debugger thread ID, active user function, synchronization state (**`ACTIVE`**, **`IMP BARRIER`**, **`BARRIER`**, **`REDUCTION`**, **`TASKWAIT`**, **`STRAGGLER`**, or **`DEADLOCK`**), source location, and **`CPU / NUMA`** summary. Click **`Focus Team Thread`** (or double-click any thread row) to switch **Call Stack**, **Variables**, **Source Editor**, and **Disassembly** directly to that thread.
   * **`ICV Scopes`:** Inspect `nthreads-var`, `dyn-var`, `nest-var`, `max-active-levels-var`, `run-sched-var`, `bind-var`, and `place-partition-var` across **Global**, **Parallel**, **Task**, and **Thread** scopes with the scope filter dropdown (`All Scopes`, `Global`, `Parallel`, `Task`, `Thread`).

---

## Barrier Straggler Jump and Lock / Critical Deadlock Detection

**Why use it:** Immediately locate the single slow worker holding up an entire OpenMP team at an implicit or explicit barrier, and flag AB–BA lock cycles or illegal barriers inside `#pragma omp critical`.

1. **Barrier Straggler Detection:**
   * Whenever one or more threads in a team wait at `__kmpc_barrier`, `GOMP_barrier`, or `gomp_team_barrier_wait*` while sibling threads remain active in user code, the team header marks **`N AT BARRIER / M STRAGGLER`** and highlights the straggler row(s).
   * Click **`Jump to Straggler Thread`** in the header bar to select the straggler in the tree and immediately focus its call stack, source line, and instruction address.
2. **Lock & `#pragma omp critical` Deadlock Detection:**
   * `DeadlockAnalyzer` and `OpenMpInspectorWidget` track `omp_lock_t`, `omp_nest_lock_t` (respecting re-entrant ownership), and `#pragma omp critical` ownership and waiters.
   * **AB–BA / $K$-Thread Lock Cycles** and **Barrier-Inside-Critical Stalls** raise an inline red warning banner at the top of **`OPENMP INSPECTOR`** with a **`Focus Deadlocked Thread`** action jumping directly to the primary thread involved.
3. **Team Synchronization (`scheduler-locking`):**
   * After single-stepping one worker thread with `set scheduler-locking on` in **GDB Console**, click **`Sync Team Threads`** before resuming past an `!$omp barrier` / `#pragma omp barrier` or reduction so sibling team threads advance together.

---

## OpenMP Task Dependency Inspector (`depend(in|out|inout)`) and DAG View

**Why use it:** Diagnose stalled taskgraphs by viewing active, suspended, and queued tasks alongside their `tied`/`untied`/`final` attributes, parent-child lineage, and unmet `depend(...)` blockers.

1. Inspect the upper-right **`TASKS & DEPENDENCIES`** section (`OpenMpTaskWidget`):
   * The header summary reports live counts (`N active | M suspended | K queued | B unmet dep(s)`).
   * Filter the task hierarchy with the state dropdown (**`All Tasks`**, **`Active`**, **`Suspended`**, **`Queued`**, **`Blocked`**).
   * Each task row displays its task ID, generating/scheduling lineage (`parent #N` / `gen #N, sched #M`), clause flags (**`[tied]`**, **`[untied]`**, **`[final]`**, **`[implicit]`**), execution state and thread/team assignment, and **`depend(in|out|inout)`** clauses with bold red **`BLOCKED by #ID`** callouts for unmet RAW/WAR/WAW blockers.
   * Child tasks nest under their generating parent task when present in the snapshot; expanding a task reveals its originating **`#pragma omp task`** / **`!$omp task`** creation backtrace frames (double-click any frame to open the creation site).
2. Toggle the compact **`DAG`** button in the task header bar to show or hide the painted dependency graph:
   * Dashed edges represent parent-child task generation; solid labeled edges (`in`, `out`, `inout`) represent dependency constraints, highlighting unmet blockers in error red.
   * Click any node in the DAG to select the corresponding task row in the table above.

---

## Single-Host Linux `/proc` CPU Core and NUMA Pinning

**Why use it:** Verify `OMP_PROC_BIND` / `OMP_PLACES` behavior on multi-socket workstations and catch thread oversubscription or cross-NUMA migration without leaving the debugger.

1. While debugging a local OpenMP process, GridLock probes `/proc/<pid>/task/<tid>/stat` (field 39 `processor`), `sched_getaffinity` (with `/proc/<pid>/task/<tid>/status` `Cpus_allowed_list` fallback), and `/sys/devices/system/node/node*/cpulist` asynchronously off the GUI thread.
2. Check the **`CPU / NUMA`** column in **`Parallel Region / Nested Team / Thread`**:
   * **`CPU 0 / NUMA 0 (pinned)`** - thread is bound to a single logical core with no contention.
   * **`CPU 3 / NUMA 0 (node-bound)`** - thread is constrained within a single NUMA domain without oversubscription.
   * **`CPU 2 / NUMA 0 [OVERSUBSCRIBED x2]`** (highlighted in error red) - multiple OpenMP threads share the same active CPU core or exceed the union of allowed cores.
   * **`CPU 5 / NUMA 1 [UNBOUND]`** / **`[MIGRATED 1->5]`** / **`[CROSS-NUMA MIGRATED 1->5]`** (highlighted in warning amber) - thread mask spans multiple NUMA nodes / all host cores, or the thread migrated across cores/NUMA nodes between stops.
3. Hover over any thread's **`CPU / NUMA`** cell to view its full allowed CPU list, allowed NUMA nodes, and previous-to-current CPU migration history.

---

## Unpacked `.omp_data_*` Variables and Runtime Frame Folding (`Hide OMP`)

**Why use it:** Inspect captured OpenMP variables directly at top level with their OpenMP data-sharing clauses instead of drilling into compiler-generated `.omp_data_i` / `.omp_data_s` / `.omp_data_o` structs, and keep **Call Stack** focused on user frames.

1. **Outlined `.omp_data_*` Variable Unpacking (`Variables`):**
   * When stopped inside a compiler-outlined OpenMP function (`*._omp_fn.*` / `.omp_outlined.`), **`Variables`** automatically unpacks `.omp_data_i`, `.omp_data_s`, and `.omp_data_o` fields into top-level rows annotated with **`[shared]`**, **`[private]`**, **`[firstprivate]`**, or **`[threadprivate]`**.
   * Filter by sharing clause directly in the **`Variables`** search box (for example, type `firstprivate` or `threadprivate`).
2. **Collapse Internal OpenMP Runtime Frames (`Call Stack`):**
   * Check **`Hide OMP`** in the **Call Stack** header bar (supported in both **`Single`** and **`Merged Tree`** modes).
   * Contiguous runs of internal OpenMP runtime frames (`__kmpc_fork_call`, `GOMP_parallel`, `gomp_thread_start`, `GOMP_*`, `__kmp_*`, `ompc_*`, `do_wait`) fold into compact labeled summary rows while keeping user parallel functions visible. Uncheck **`Hide OMP`** at any time to restore the raw unwound stack.

---

## Reference

| Feature | Details |
| :--- | :--- |
| **Runtime Inspection Backends** | Dynamic `libompd.so` (measured handle traversal + ICVs), GCC `libgomp` symbol/DWARF fallback (`gomp_thread`/`gomp_team`/`gomp_icv`), and GDB/LLDB fallback (teams inferred from stacks; ICVs inferred from debugger `OMP_*` env and defaults) |
| **Tracked Multi-Scope ICVs** | `nthreads-var`, `dyn-var`, `nest-var`, `max-active-levels-var`, `run-sched-var`, `bind-var`, `place-partition-var` across `Global`, `Parallel`, `Task`, and `Thread` scopes (in fallback mode, only `Global` inferred entries are populated) |
| **Barrier & Sync Diagnostics** | `ACTIVE`, `IMP BARRIER`, `BARRIER`, `REDUCTION`, `TASKWAIT`, `STRAGGLER` (`Jump to Straggler Thread`), AB–BA `omp_lock_t`/`omp_nest_lock_t`/`critical` cycles, and barrier-inside-critical stalls |
| **Task & Dependence Tracking** | Active, suspended, and queued tasks; `[tied]`/`[untied]`/`[final]`/`[implicit]` flags; parent-child lineage; `depend(in, out, inout, mutexinoutset)` RAW/WAR/WAW unmet blockers; toggleable DAG view |
| **Single-Host CPU/NUMA Probe** | Async Linux `/proc/<pid>/task/<tid>/stat`, `sched_getaffinity` (`CPU_ALLOC`), `/proc/.../status`, and `/sys/devices/system/node/node*/cpulist` classification (`pinned`, `node-bound`, `OVERSUBSCRIBED`, `UNBOUND`, `MIGRATED`, `CROSS-NUMA MIGRATED`) |
| **Variables & Call Stack Ergonomics** | Automatic `.omp_data_i`/`.omp_data_s`/`.omp_data_o` unpacking (`[shared]`/`[private]`/`[firstprivate]`/`[threadprivate]`), **`Track Across OpenMP Team Threads`** (`DifferentialGrid` `R<rank> / T0..T<N-1>` comparison), and `Hide OMP` frame folding (`__kmpc_fork_call`, `GOMP_parallel`, `gomp_thread_start`, etc.) |
| **Hybrid MPI + OpenMP & Breakpoints** | Correlated `MPI Rank -> OpenMP Team -> Thread/Task` badges (`HybridMpiOmpAnalyzer::formatCorrelationBadge`; continuous live concurrency linting is not yet wired in production), `OpenMP Thread (tid == K)` predicates in `ConditionalBreakpointDialog`, and `OpenMP Parallel Enter/Exit`, `Barrier Stall`, and `Lock Contention` triggers in `EventPointEditorDialog` (single-host `<= 256` ranks) - see [Hybrid MPI + OpenMP Debugging](Hybrid-MPI-OpenMP-Debugging) |
| **Hands-On Walkthrough** | See [Hybrid MPI + OpenMP Fortran Tutorial](Tutorial-Fortran-OpenMP) |

> [!TIP]
> **Extending with Custom Plugins:** Build custom thread/task summary panels (`gl.ui.create_panel`) or automated stop hooks (`gl.autocmd.create("RankStopped", ...)`) using the [Lua `gl.*` API Reference](Plugin-Lua-API) and [C++23 Plugin Guide](Plugin-CPP23-API).

---

## Hardware Topology Enrichment (`HardwareTopologyProbe`)

The **CPU & NUMA** sub-tab shares `HardwareTopologyProbe` data (`libhwloc` when available, or native Linux `/sys` + `/proc`) with `ServerRackView`, displaying each OpenMP thread's Socket (`S#`), L3 cache domain (`L3#`), Core/PU, NUMA node, local PCIe device tag, and oversubscription / cross-NUMA / remote-memory alerts.
