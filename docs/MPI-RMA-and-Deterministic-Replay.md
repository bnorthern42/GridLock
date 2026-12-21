# MPI-3/4 One-Sided RMA Audits & Deterministic Wildcard Replay

GridLock extends its single-host (`<= 256` ranks) PMPI sidecar (`libgridlock_pmpi.so`, `GridlockPmpiShm.h` v4) and **`MPI Diagnostics`** panel with two verification subsystems:

1. **One-Sided RMA Window/Epoch & Persistent/Partitioned Request Auditing (`RMA & Requests` tab)**
2. **Deterministic Wildcard Message Record & Replay (`.gridlock/mpi_replay_rank_<r>.bin`)**

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="screenshots/mpi_diagnostics_docsets-dark.png">
  <source media="(prefers-color-scheme: light)" srcset="screenshots/mpi_diagnostics_docsets-light.png">
  <img alt="MPI Diagnostics panel showing RMA & Requests mode tab and Replay selector" src="screenshots/mpi_diagnostics_docsets-dark.png">
</picture>

---

## 1. MPI-3/4 One-Sided RMA Epoch Tracking & Audits

Enable **`MPI Queue Sidecar`** in **Run -> Launch Configurations...** (`LaunchConfigDialog`) to preload `libgridlock_pmpi.so`. GridLock intercepts window lifecycle, synchronization epochs, and one-sided transfers per rank (`0..255`) with lock-free seqlock snapshots:

| Category | Intercepted MPI Primitives |
| --- | --- |
| **Window Lifecycle** | `MPI_Win_create`, `MPI_Win_allocate`, `MPI_Win_allocate_shared`, `MPI_Win_free` |
| **Active-Target Epochs** | `MPI_Win_fence` (`MPI_MODE_NOSUCCEED` closes epoch), `MPI_Win_post`, `MPI_Win_start`, `MPI_Win_complete`, `MPI_Win_wait` |
| **Passive-Target Epochs** | `MPI_Win_lock` (`SHARED` / `EXCLUSIVE`), `MPI_Win_lock_all`, `MPI_Win_unlock`, `MPI_Win_unlock_all`, `MPI_Win_flush`, `MPI_Win_flush_all`, `MPI_Win_flush_local`, `MPI_Win_flush_local_all` |
| **One-Sided Transfers** | `MPI_Put`, `MPI_Get`, `MPI_Accumulate`, `MPI_Compare_and_swap` |

### Automated RMA Violations Flagged in `RMA & Requests -> Audit Findings`

- **Out-of-Epoch RMA (`OutOfEpochRma`):** Flags any `MPI_Put`, `MPI_Get`, `MPI_Accumulate`, or `MPI_Compare_and_swap` issued outside an active `Fence`, `PSCW Start..Complete`, `Lock` (matching target rank), or `Lock_all` access epoch.
- **Missing `MPI_Win_flush` (`MissingWinFlush`):** Flags passive-target (`MPI_Win_lock` / `MPI_Win_lock_all`) windows holding unflushed RMA operations that have not yet been completed with `MPI_Win_flush*` or `MPI_Win_unlock*`.
- **Conflicting Concurrent `MPI_Put` (`ConflictingConcurrentPut`):** Cross-checks active/unflushed RMA operations across ranks targeting the same `(targetRank, window)` and flags overlapping byte ranges `[targetDispBytes, targetDispBytes + bytes)` whenever at least one operation is `MPI_Put` from a different origin rank in the same epoch.
- **Window Lifecycle Leaks (`WindowFreedInActiveEpoch`, `LeakedWindowAtFinalize`):** Flags windows freed while an epoch or unflushed ops remain open, or still live at `MPI_Finalize`.

Double-click any row in **Windows & Epochs**, **Persistent & Partitioned**, or **Audit Findings** to focus that rank in the editor, call stack, and server rack.

---

## 2. Persistent & MPI-4 Partitioned Request Audits

GridLock tracks reusable and partitioned communication handles inside **`RMA & Requests -> Persistent & Partitioned`**:

- **Classic Persistent P2P (MPI 1.0–4.0):** `MPI_Send_init`, `MPI_Recv_init`, `MPI_Start`, `MPI_Startall`, `MPI_Wait` / `MPI_Waitall` / `MPI_Test`, and `MPI_Request_free`.
- **Partitioned P2P (MPI 4.0+, compiled behind `#if MPI_VERSION >= 4`):** `MPI_Psend_init`, `MPI_Precv_init`, `MPI_Pready`, and `MPI_Parrived` (matched per `MPI_Request` handle).

### Automated Request Lifecycle Audits

- **Persistent Double-Start (`PersistentDoubleStart`):** Flags `MPI_Start` / `MPI_Startall` invoked on a request that is still `ACTIVE` before completion.
- **Freed Active Handle (`FreedActivePersistentRequest`):** Flags `MPI_Request_free` called while a persistent/partitioned request is still in-flight.
- **Unfreed Handle at Finalize (`UnfreedPersistentRequest`):** Flags persistent or partitioned requests still unfreed when the rank reaches `MPI_Finalize`.
- **Invalid `MPI_Pready` (`PartitionedInvalidReady`):** Flags out-of-range partition indices (`partition < 0 || partition >= partitions`) or duplicate `MPI_Pready` calls on the same partition within a single active cycle.

---

## 3. Deterministic Wildcard Message Record & Replay

Non-deterministic races in `MPI_ANY_SOURCE`, `MPI_ANY_TAG`, `MPI_Test`, `MPI_Waitany`, and `MPI_Waitsome` can be captured once and replayed identically across subsequent debugging sessions on a single host (`<= 256` ranks):

1. **Select Mode in the UI:**
   - Use the **`Replay: Off / Record / Enforce`** dropdown in the **`MPI Diagnostics`** status strip, **or** set **`Wildcard Replay`** inside **Run -> Launch Configurations...** (`LaunchConfigDialog`).
   - Selecting **`Record`** or **`Enforce` (`Deterministic Replay`)** automatically enables the PMPI sidecar (`libgridlock_pmpi.so`) and sets `GRIDLOCK_MPI_REPLAY_MODE` and `GRIDLOCK_MPI_REPLAY_DIR=<workspace>/.gridlock`.
2. **Record a Run (`Record`):**
   - Launch your MPI target. Each rank records resolved `(source_rank, tag, completed_index, batch_count)` outcomes for wildcard `MPI_Recv` / `MPI_Irecv`, `MPI_Test`, `MPI_Waitany`, and `MPI_Waitsome` into local binary trace files:
     ```text
     .gridlock/mpi_replay_rank_0.bin
     .gridlock/mpi_replay_rank_1.bin
     ...
     ```
   - Traces are written via `fopen(path, "wb")` (overwriting any existing file of the same name for that rank). On `MPI_Finalize` (and on process exit via the PMPI destructor), the writer seeks back to offset `0` and rewrites the header in place with the recorded `event_count`. This update is not atomic: back up prior `.bin` traces before re-recording, and note that interrupted or crashed runs may leave incomplete traces (for example, `event_count = 0` or truncated records).
3. **Replay Deterministically (`Enforce` / `Deterministic Replay`):**
   - Switch the selector to **`Replay: Enforce`** (or **`Deterministic Replay`** in Launch Configurations) and re-run under GDB/LLDB.
   - PMPI validates each per-rank binary header (`magic`, `version`, `rank`, `world_size >= 1`, `event_count <= GRIDLOCK_MPI_REPLAY_MAX_EVENTS`) and confirms it can read `event_count` records (it does not check for trailing bytes past `event_count`), then enforces the recorded `(source_rank, tag)` on wildcard receives, the exact `MPI_Test` ready/not-ready sequence, and the exact `MPI_Waitany` / `MPI_Waitsome` completion indices via `PMPI_Wait`.
   - Corrupt, missing, or truncated trace files gracefully fall back to `Off` without hanging MPI calls.

---

## Related Guides

- [MPI Diagnostics and HPC Analysis](MPI-Diagnostics-and-HPC-Analysis)
- [MPI Message Queue Inspector](MPI-Message-Queue-Inspector)
- [Server Rack View](Server-Rack-View)
- [Quickstart and Workflows](Quickstart-and-Workflows)
