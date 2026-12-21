# MPI Diagnostics and HPC Analysis

Parallel MPI bugs rarely fail on a single process in isolation: one rank blocks inside `MPI_Bcast` while another waits in `MPI_Barrier`, or a boundary-halo bug corrupts values on Rank 3 alone. GridLock brings multi-rank process control, automated deadlock and collective-divergence detection, and cross-rank variable diffing together so you can diagnose parallel stalls in minutes. For MPI-3.1/4.0 API semantics, derived datatypes, RMA epochs, and launcher flags, see the [MPI Reference](reference/MPI.md).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/mpi_diagnostics_docsets-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/mpi_diagnostics_docsets-light.png">
  <img alt="MPI Diagnostics Panel highlighting a 4-rank circular wait cycle" src="screenshots/mpi_diagnostics_docsets-dark.png">
</picture>

---

## Diagnose an MPI Deadlock or Collective Mismatch

**What you will do:** Halt a hung MPI job, identify why ranks are stalled, and jump straight to the offending caller line.

1. When your multi-rank job stops making progress, press **`F6`** (or click **`Pause`** on the main toolbar) to halt all ranks simultaneously.
2. Click the **MPI** icon on the bottom tool rail (`Alt+5`) or open **`MPI Diagnostics`** / **`Server Rack`** from the dock tabs or `View` menu.
3. Check the status pill in the header bar:
   * **`STATUS: NO CYCLE`** (teal): Fewer than two ranks are stalled in incompatible blocking MPI calls.
   * **`STATUS: COLL DIVERGENCE`** (crimson): Paused ranks are blocked in different collectives (for example, Rank 0 in `MPI_Bcast` while Rank 1 is in `MPI_Barrier`), or a collective is mixed with a point-to-point wait.
   * **`STATUS: CYCLE DETECTED`** (crimson): Two or more ranks are simultaneously blocked in point-to-point or wait routines (such as a circular `MPI_Send` ring or mismatched send/receive tags).
4. Inspect the **`DEADLOCK ANALYZER`** table to see each rank's OS PID, state, active MPI routine, peer/target, communicator, and `file:line` caller location. Use the filter box in the header bar to narrow large runs by rank ID, primitive, or communicator.
5. **Double-click** any stalled row (or alert entry at the bottom) to focus that rank and jump both the **Source Editor** and **Disassembly** view directly to your caller line (skipping internal `MPI_*` / `PMPI_*` library frames automatically).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/tool_rail_mpi_diagnostics-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/tool_rail_mpi_diagnostics-light.png">
  <img alt="Bottom Tool Rail in MPI Diagnostics Mode" src="screenshots/tool_rail_mpi_diagnostics-dark.png">
</picture>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/mpi_collective_queue_inspector-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/mpi_collective_queue_inspector-light.png">
  <img alt="MPI Collective Alignment Matrix" src="screenshots/mpi_collective_queue_inspector-dark.png">
</picture>

### How Deadlock Detection Works

```mermaid
flowchart LR
    MPMD["MPI Ranks (0..N-1)"] --> Pipes["Per-Rank Debugger Streams"]
    Pipes --> Analyzer["Deadlock Analyzer (Frames 0..7)"]
    Analyzer -->|"Stall or mismatch"| Table["MPI Diagnostics Wait Table"]
    Analyzer -.->|"Highlight stalled ranks"| Rack["Server Rack (DLOCK / DIV Badges)"]
    Table -->|"Double-click row"| Editor["Source Editor & Disassembly"]
```

---

## Isolate Stragglers with the Merged Parallel Stack Tree

When 8 or 64 ranks stop in different functions, stepping through call stacks one rank at a time is slow. Use the STAT-style **Merged Tree** mode inside the **Call Stack** dock to compare all active ranks in a single prefix trie:

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/merged_parallel_stack_tree-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/merged_parallel_stack_tree-light.png">
  <img alt="Call Stack dock in Merged Tree mode isolating straggler ranks alongside Diverged execution scope" src="screenshots/merged_parallel_stack_tree-dark.png">
</picture>

1. Pause the cluster (`F6` or **Debug -> Pause All Ranks**).
2. In the **Call Stack** dock header bar, click **`Merged`** (next to **`Single`**).
3. Use the **Communicator Filter** dropdown (next to **`Merged`**) to scope the merged prefix trie to any live sub-communicator (`MPI_Comm_split`, `MPI_Comm_split_type`, `MPI_Comm_create*`, `MPI_Comm_dup`, or `MPI_Cart_create`) so ranks outside the selected sub-communicator do not dilute consensus badges.
4. Read the tree top-down from `main` / `_start` to leaf frames:
   * Each node displays a compact rank-range badge (**`Ranks 0-3 (4/4)`**, **`Ranks 0-2 (3/4)`**, **`Rank 3 (1/4)`**) so function names and source locations stay readable without clutter.
   * Full-consensus frames (`M == N`) appear in green; diverged/straggler branches (`M < N`) highlight in bold amber so outlier paths stand out immediately.
   * Hover any node to see the exact compact rank range (for example, `Ranks: 0-2, 4-6 (6 of 8)`).
5. Toggle **`Symbol`** in the header bar to merge frames by function name only when ranks are on slightly different lines inside the same routine.
6. Click any node to focus its representative rank and jump the **Source Editor** and **Disassembly** view directly to that frame. Ranks that exit mid-session are removed cleanly from the tree.

To narrow stepping and **Continue** / **Pause** actions strictly to those diverged or stopped ranks, combine **Merged Tree** with [Dynamic Execution Rank Sub-Groups](Server-Rack-View#dynamic-execution-rank-sub-groups).

---

## Unwind Progress Spins (`[MPI WAIT]`), Validate Collective Semantics, and Jump to Late Ranks

When an MPI solver pauses inside OpenMPI PAL, UCX, or Libfabric polling loops (`opal_progress`, `mca_btl_*_progress`, `ucp_worker_progress`, `libmpi*`, `libopen-pal*`, `libucp*`, `libfabric*`), raw frame `0` points inside shared transport libraries rather than your numerical code:

1. **`[MPI WAIT] (<MPI_Symbol>)` Unwinding (`MpiCollectiveAnalyzer`):**
   * On every `*stopped` event and stack refresh, GridLock classifies transport/progress frames automatically, tags the rank card in **Server Rack** with **`[MPI WAIT] (MPI_Allreduce)`** (amber when aligned, crimson when mismatched), and displays the first non-runtime solver caller `file:line` directly on the rank card.
2. **Collective Alignment Matrix (`Collectives` & Server Rack Dock):**
   * Click **`Collectives`** in the **MPI Diagnostics** header bar (or view the compact alignment matrix beneath the **Server Rack** cards) to see active stopped ranks grouped by **`(Caller Location, MPI Collective, Rank Set, Status)`**.
   * Whenever ranks split across different collectives (`MPI_Allreduce` vs. `MPI_Bcast`) or some ranks wait in a collective while peer ranks remain paused at a non-collective user line, divergent groups highlight in **amber/crimson** (`MISMATCH: SPLIT COLLECTIVES` / `MISMATCH: PEER AT USER LINE`). Double-click any group row to jump straight to its representative rank and solver `file:line`.
3. **Cross-Rank Collective Semantic Validation & `"Jump to Late Rank"` (`MpiCollectiveValidator`):**
   * When the optional `libgridlock_pmpi.so` sidecar is active, GridLock intercepts blocking and non-blocking collectives (`MPI_Barrier`, `MPI_Bcast`, `MPI_Reduce`, `MPI_Allreduce`, `MPI_Ibcast`, `MPI_Iallreduce`) with per-communicator sequence epochs and `CLOCK_MONOTONIC` arrival timestamps, automatically flagging:
     * **`MPI_Op` Mismatches:** e.g., Ranks `0–2` calling `MPI_SUM` while Rank `3` calls `MPI_MAX`.
     * **Datatype Signature & Element Count Mismatches:** Flattened primitive type-map comparisons across predefined and derived datatypes (`vector(2,2,4,f64)` x1 matches `f64` x4; `struct{i32,f64}` vs. `f64` x2 or mismatched counts trigger errors).
     * **`root` Rank Mismatches:** Conflicting `root` arguments across ranks in rooted collectives (`MPI_Bcast`, `MPI_Reduce`, `MPI_Ibcast`).
     * **`MPI_IN_PLACE` & Buffer Aliasing Violations:** Identical non-null `sendbuf == recvbuf` without `MPI_IN_PLACE`, or invalid `MPI_IN_PLACE` placement on non-root `MPI_Reduce` / `MPI_Allreduce` `recvbuf`.
     * **Non-Blocking Collective Ordering Mismatches:** Ranks issuing `MPI_Ibcast` and `MPI_Iallreduce` in conflicting order on the same communicator.
     * **Arrival Skew & `"Jump to Late Rank"`:** Flags late-arriving ranks exceeding the skew threshold and enables the **`Jump to Late Rank (R<k> +<ms> ms)`** button in the banner (falling back to user-code straggler groups when paused without PMPI timestamps) to focus that rank and jump directly to its callsite.
4. **Single-Rank Collective Resume Guard:**
   * If you trigger **Continue** (`F5`) in single-rank scope (`Rank k`) while the focused rank is parked inside `[MPI WAIT]` on an `MPI_*` collective, GridLock warns of a communicator stall before resuming and offers a one-click **"Continue All Ranks in Communicator"** action.
5. **Lua Inspection (`gl.mpi.collectives()`):**
   * Query per-rank `{ rank, in_mpi_wait, collective, caller_file, caller_line, caller_func, mismatch }` tables from Lua plugins and scripts (see [Lua `gl.*` API Reference](Lua-API)).

---

## Track Sub-Communicators & 2D/3D Cartesian Topologies

Single-host MPI applications (`<= 256` ranks) frequently partition `MPI_COMM_WORLD` into row/column sub-communicators or Cartesian grids:

1. **PMPI Communicator Registry (`MpiCommunicatorRegistry`):**
   * `libgridlock_pmpi.so` intercepts `MPI_Comm_split`, `MPI_Comm_split_type`, `MPI_Comm_create`, `MPI_Comm_create_group`, `MPI_Comm_dup`, `MPI_Cart_create`, and `MPI_Comm_free`, translating every sub-communicator rank back to its `MPI_COMM_WORLD` rank (`0..255`).
2. **Synchronized Communicator Filtering:**
   * Select any active sub-communicator from the **Communicator Filter** dropdown in **[Server Rack View](Server-Rack-View)**, **Differential Grid** (`Watch` dock), or **Call Stack (`Merged`)** to focus exclusively on member ranks and inspect `sub-rank -> world-rank` mappings.
3. **2D/3D `MPI_Cart_create` Grid Overlay (`MpiCartesianGridWidget`):**
   * Selecting a Cartesian communicator reveals a compact interactive grid beneath **Server Rack** displaying each cell's `(r, c)` / `(r, c, z)` coordinates, world/sub-rank labels, periodic torus borders, live execution-state colors, and a **Z-slice** spinner for 3D topologies. Click any cell to focus that rank.

---

## Inspect Point-to-Point Message Queues, Derived Datatypes & `MPI_Request` Leaks

Non-blocking halo and ghost-DOF exchanges (`MPI_Isend`, `MPI_Irecv`, `MPI_Send`, `MPI_Recv`, `MPI_Wait`, `MPI_Waitall`, `MPI_Test`) frequently stall or leak due to off-by-one message tags, mismatched neighbor ranks, derived datatype mismatches, or `MPI_Request` variables overwritten in a loop before completion:

1. **Enable the `libgridlock_pmpi.so` Queue Sidecar (Optional `LD_PRELOAD` Toggle):**
   * Open **Run -> Edit Configurations...** (`LaunchConfigDialog`) and check **`Preload MPI Message Queue & Request Inspector (libgridlock_pmpi.so)`** (or rely on automatic `MPIR_Recvq_posted_head_ptr` / `MPIR_Recvq_unexpected_head_ptr` GDB symbol probing when MPI debug symbols are installed).
   * When enabled, `libgridlock_pmpi.so` intercepts point-to-point calls, derived datatype constructors (`MPI_Type_contiguous`, `MPI_Type_vector`, `MPI_Type_indexed`, `MPI_Type_create_struct`, `MPI_Type_create_subarray`, `MPI_Type_commit`, `MPI_Type_free`), communicators, and collectives into an isolated `0600` POSIX shared-memory table (`/dev/shm/gridlock_pmpi_*`, automatically unlinked on session teardown) with PIE-safe DWARF caller `file:line` addresses.
2. **Inspect Queues, Decoded Payloads & Open `MPI_Request` Handles (`Message Queues`):**
   * Click **`Message Queues`** in the **MPI Diagnostics** header bar to view **Posted Receives**, **Unexpected Messages**, **Active Sends**, and **Open `MPI_Request` Handles** (`RANK`, `PEER`, `DIRECTION`, `TAG`, `BYTES`, `REQUEST`, `CALLSITE`, `STATUS`, `DATATYPE / PREVIEW`), with one-click filter pills (`All`, `Posted Recvs`, `Unexpected`, `Active Sends`, `Open Requests`).
   * **Derived Payload Decoding & Mismatch Highlighting:** Leading message elements are decoded directly into `DATATYPE / PREVIEW` (e.g., `vector(2,2,4,f64): [1.5, 2.25, 3.75, 4]`, `struct{i32,f64}: [{i32=42, f64=3.125}]`). Sender/receiver flattened type-signature mismatches (`DATATYPE MISMATCH`), tag mismatches (`TAG MISMATCH`), off-by-one partner ranks (`OFF-BY-ONE PEER` / `PEER MISMATCH`), overwritten `MPI_Request` slots (`OVERWRITTEN LEAK`), and unwaited handles remaining live on pause or `MPI_Finalize` (`ORPHANED AT FINALIZE`) highlight in crimson/amber. See [MPI Message Queue (`MPIR` / `mqs_`) Inspector](MPI-Message-Queue-Inspector) for full column details.
3. **Lua Inspection (`gl.mpi.queues([rank])`):**
   * Query `{ posted_recvs, unexpected, active_sends, open_requests, diagnostics }` across all ranks or a single rank from Lua scripts (see [Lua `gl.*` API Reference](Lua-API)).

---

## Compare Variable Values Across Ranks

When an algorithm diverges on one rank (such as a ghost-cell boundary drift), compare a variable across all ranks side by side:

1. Open the **`Differential Grid`** tab while paused.
2. Add the variable or expression you want to track across ranks.
3. Scan for highlighted outlier cells: GridLock computes the cross-rank consensus value and flags any rank whose value differs from the majority so corrupted ranks stand out immediately.
4. Click a divergent rank in the **Server Rack** panel (see [Server Rack View](Server-Rack-View)) to inspect its call stack, registers, and memory.

---

## Coordinate OpenMP Threads Inside MPI Ranks

When launching hybrid MPI + OpenMP binaries:

1. Unless `OMP_NUM_THREADS` is already set in your environment or **Edit -> Preferences -> HPC / Cluster -> MPI Env Vars**, GridLock automatically sets `OMP_NUM_THREADS = max(1, cores / rankCount)` and `OMP_WAIT_POLICY=PASSIVE` so oversubscribed jobs do not spin-lock your CPU.
2. While paused inside an OpenMP parallel region, use the **`Thread:`** dropdown at the top of the **Call Stack** panel to switch between worker threads on the focused rank.
3. For a full hands-on Fortran 90/2008 + OpenMP + MPI walkthrough (including `set scheduler-locking on/off`), see the [Hybrid MPI + OpenMP Fortran Tutorial](Tutorial-Fortran-OpenMP).

---

## Inspect the MPI Network Event Log

In the **MPI Diagnostics** header bar, click **`NETWORK LOG`** to switch from the wait-for table to the chronological transcript of MPI launch, attach, collective, point-to-point, and deadlock events recorded during the active session.

---

## MPI-3/4 One-Sided RMA Audits & Deterministic Wildcard Replay

In the **MPI Diagnostics** header bar, click **`RMA & Requests`** to inspect active MPI-3/4 RMA windows (`MPI_Win_create`/`allocate`/`allocate_shared`), active/passive epochs (`Fence`, `PSCW`, `Lock`/`Lock_all`, `Flush*`), persistent requests (`MPI_Send_init`/`Startall`), and MPI-4 partitioned requests (`MPI_Psend_init`/`Pready`), with automated checks for out-of-epoch RMA calls, missing `MPI_Win_flush`, conflicting concurrent `MPI_Put` overlaps, double-starts, and unfreed handles. Use the **`Replay: Off / Record / Enforce`** dropdown in the status strip (or **Launch Configurations**) to record and deterministically replay `MPI_ANY_SOURCE`, `MPI_ANY_TAG`, `MPI_Test`, `MPI_Waitany`, and `MPI_Waitsome` outcomes via local `.gridlock/mpi_replay_rank_<r>.bin` traces. See [MPI-3/4 One-Sided RMA Audits & Deterministic Wildcard Replay](MPI-RMA-and-Deterministic-Replay) for full details.

---

## Reference

### Recognized Blocking MPI Primitives

GridLock inspects the innermost 8 stack frames (`0..7`) of each paused rank (normalizing `PMPI_*` profiling symbols to `MPI_*`) for 16 canonical blocking MPI routines (32 symbols including `PMPI_*`):

* **Collective Routines (9):** `MPI_Barrier`, `MPI_Bcast`, `MPI_Reduce`, `MPI_Allreduce`, `MPI_Gather`, `MPI_Scatter`, `MPI_Allgather`, `MPI_Alltoall`, `MPI_Scan`.
* **Point-to-Point & Wait Routines (7):** `MPI_Send`, `MPI_Ssend`, `MPI_Sendrecv`, `MPI_Recv`, `MPI_Wait`, `MPI_Waitall`, `MPI_Waitany`.

When a rank stops inside an internal MPI library frame without DWARF symbols (`??`), GridLock walks up to the first user caller frame outside `MPI_*`/`PMPI_*` so wait-table locations always point to your own source file and line.

### Multi-Rank Process Backends

* **GNU GDB / CUDA-GDB / ROCm GDB (`GDB/MI3`):** Launches a single MPMD `mpirun` / `mpiexec` job wired to private `0600` POSIX named pipes per rank (capped consistently at **`1..256` single-host ranks** via `kMaxMpiRanks = 256` across the toolbar `-np` spinbox, `LaunchConfigDialog`, `AttachProcessDialog`, `CommandPaletteDialog`, `ServerRackView`, and the PMPI shared-memory ring buffer), configuring `pagination off`, `confirm off`, `breakpoint pending on`, and pass-through dispositions for MPI transport signals (`SIGPIPE`, `SIGUSR1`, `SIGUSR2`, `SIG32..34`). Enable **`Trap FPE (NaN/Overflow)`** in **Edit -> Preferences -> Debugger** to broadcast `catch signal SIGFPE` across all ranks on launch.
* **Hybrid `MPI_Init_thread` Correlation (`HybridMpiOmpAnalyzer`):** Formats correlated `MPI Rank -> OpenMP Team -> Thread/Task` badges across `OpenMpInspectorWidget`, `CallStackDockWidget`, and `VariablesDockWidget`. `HybridMpiOmpAnalyzer` also defines rule checks for `MPI_THREAD_SINGLE` (`threads > 1`), `MPI_THREAD_FUNNELED` (calls outside the thread that called `MPI_Init_thread`), and `MPI_THREAD_SERIALIZED` (concurrent `MPI_*` calls), though continuous live linting is not yet wired into `OpenMpInspectorWidget` in production builds. See [Hybrid MPI + OpenMP Debugging](Hybrid-MPI-OpenMP-Debugging).
* **LLVM LLDB (`lldb-dap`):** Select **`LLVM LLDB-DAP (lldb-dap)`** in **Edit -> Preferences -> Debugger** to drive multi-rank debugging over the Debug Adapter Protocol.
* **Package Manager & Environment Verification:** Use the **`Package Manager`** tab on the Docs rail (`Alt+7`) to verify installed MPI/Spack packages (see [Reference Manual and Package Manager Search](Reference-Manual-and-Package-Search)).

> [!TIP]
> **Extending with Custom Plugins:** Automate custom MPI rank anomaly badges (`gl.dbg.set_rank_badge`), inspect collective alignment via `gl.mpi.collectives()` and point-to-point queues via `gl.mpi.queues()`, build multi-rank telemetry tables (`gl.ui.create_panel`), and subscribe to `RankStopped` / `FinalizeDetected` hooks in Lua or C++23. See the [Lua `gl.*` API Reference](Lua-API) and [C++23 Plugin Guide](Plugin-CPP23-API).

---

## Hardware Topology & NUMA Binding Overlay (`ServerRackView`)

`HardwareTopologyProbe` discovers single-host sockets, NUMA nodes + distance matrices, shared L3 cache domains, physical cores/logical PUs, and local PCIe GPU/NIC affinity using optional `libhwloc` (`-DGRIDLOCK_HAS_HWLOC=1`) with an automatic zero-dependency Linux `/sys` + `/proc` fallback. When the **Topology / NUMA** overlay is enabled in `ServerRackView`, each rank blade displays a color-coded NUMA/L3 domain bar and compact affinity badge (`S0 · N0 · L3#0 · C4 · GPU local`), flagging **Core Oversubscription** (`OVERSUB`), **Cross-Socket Split** (`X-NUMA`), **Remote NUMA Memory** (`REM-MEM` from `/proc/<pid>/numa_maps`), and **Remote PCIe Root** (`REM-PCIe`) in tooltips.
