# HPC Backends & Coordination (`src/core/hpc/`)

Top-level backend abstractions (`IBackendCoordinator`, `HpcBackend`), sourceless/assembly stepping policy (`DebugStepModeController`), and domain-grouped engines for GDB/MI3, DAP, DWARF layout inspection, cross-rank memory reads, MPI/MPIR/PMPI/OpenMP/OS-thread analysis, hardware topology, and Slurm/system telemetry.

## Contents

- `BackendCoordinatorTypes.hpp`:
  - Shared backend enums and value structs (`DebuggerBackendKind`, `BackendSessionState`, `TargetExecutionContext`, `StackFrameEntry`, `ThreadEntry` with preserved Linux `osTid`, `SignalDisposition`, `CatchpointSpec`, `ProcessCheckpoint`).
- `IBackendCoordinator.hpp`:
  - Abstract `QObject` debugger interface implemented by `GdbRankCoordinator` and `DapCoordinator` (plus `FakeBackendCoordinator` in tests), exposing unified signals and virtuals for execution control, breakpoints, watchpoints, catchpoints, call stacks, registers, memory reads, checkpoints, and reverse debugging.
- `HpcBackend.hpp`:
  - Abstract asynchronous `HpcBackend` interface and `HpcResult` for cluster package discovery, Slurm job submission/cancellation, and active-job state (`isJobActive()`).
- `DebugStepModeController.hpp`, `DebugStepModeController.cpp`:
  - Tracks whether the active stopped debug frame is sourceless or in an assembly source file and routes Step Into / Step Over commands (`StepAction`) to instruction-level stepping accordingly.
- Subdirectories:
  - [gdb/](gdb/README.md): Multi-rank `gdb` / `rocgdb` / `cuda-gdb` (`--interpreter=mi3`) coordinator, FIFO transport, MI parser, breakpoint/checkpoint handlers, and payload sanitizer.
  - [dap/](dap/README.md): Debug Adapter Protocol coordinator (`DapCoordinator`) for local, multi-rank, and remote `lldb-dap` sessions.
  - [dwarf/](dwarf/README.md): Optional `libdw` DWARF 4/5 reader and `pahole`-style struct layout/padding/cache-line analyzer.
  - [memory/](memory/README.md): Linux `process_vm_readv` zero-copy reader, cross-rank differ, overflow-safe bounds validator, and CSV/binary exporter.
  - [analysis/](analysis/README.md): MPI deadlock/collective/queue analyzers, STAT parallel stack trie, `/proc/<pid>/smaps` + `LD_PRELOAD` heap tracker, Caliper parser/runner, register/SIMD catalog, Fortran array descriptors, SysV ABI decoder, and `MockHpcBackend`.
  - [mpir/](mpir/README.md): MPIR proctable extraction and MPI rank attach helpers.
  - [pmpi/](pmpi/README.md): Lightweight `libgridlock_pmpi.so` shared-memory sidecar (`GRIDLOCK_PMPI_SHM_VERSION = 5`) for live MPI collective/P2P/RMA tracing and deterministic replay.
  - [openmp/](openmp/README.md): RAII `libompd.so` dynamic loader, `libgomp` fallback inspector, barrier straggler/lock contention analyzer, and CPU/NUMA affinity prober.
  - [threads/](threads/README.md): 1:1 OS kernel thread, mutex/condvar `LD_PRELOAD` tracer (`libgridlock_pthread`), and DFS wait-for deadlock/AB-BA lock-order detector.
  - [topology/](topology/README.md): Hardware NUMA/core/cache topology discovery (`hwloc` optional + sysfs fallback).
  - [system/](system/README.md): Linux `/proc` process scanner, Slurm batch backend and script builder, remote `gdbserver` presets, Caliper env builder, IPC cleaner, and `TelemetryObfuscator`.

## Architecture

Arrows below show the polymorphic backend boundary between UI/core consumers and protocol/telemetry engines.

```mermaid
flowchart TD
  UI["UI & Execution Control"] --> IBC["IBackendCoordinator & BackendCoordinatorTypes"]
  UI --> Step["DebugStepModeController"]
  UI --> HB["HpcBackend"]
  IBC --> GDB["gdb/ (GdbRankCoordinator)"]
  IBC --> DAP["dap/ (DapCoordinator)"]
  HB --> Slurm["system/ (LocalSlurmBackend)"]
  HB --> Mock["analysis/ (MockHpcBackend)"]
  GDB --> Mem["memory/ & dwarf/"]
  DAP --> Mem
  GDB --> Diag["analysis/ & openmp/ & threads/ & pmpi/ & mpir/"]
```

## Expected Behavior & Invariants

- **Protocol-Agnostic UI Contract**:
  - `MainWindow`, dock widgets, `VariableTreeModel`, and `DebugCommands` drive debuggers strictly through `IBackendCoordinator` without concrete backend downcasts or dynamic `QObject` property backchannels.
- **Stop-Driven Query Discipline**:
  - Disassembly, stack frame, thread, variable, and register queries dispatch only after a `*stopped` (or DAP `stopped`) event establishes a valid thread and frame context.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:coordinator_tests //:test_backend_coordinator_polymorphism //:test_debug_step_mode_controller //:test_hpc_core_suite //:test_dap_suite --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(coordinator_tests|test_backend_coordinator_polymorphism|test_debug_step_mode_controller|test_hpc_core_suite|test_dap_suite)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir coordinator_tests test_backend_coordinator_polymorphism test_debug_step_mode_controller test_hpc_core_suite test_dap_suite --print-errorlogs`
