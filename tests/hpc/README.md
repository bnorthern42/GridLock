# HPC, GDB/MI, MPI, OpenMP & System Tests (`tests/hpc/`)

Targeted unit and integration suites for multi-rank GDB/MI3 coordination, adversarial MI parsing and sanitization, `ClangdLspClient`, Linux native memory diff/export, DWARF `libdw` lookup, OpenMP OMPD/concurrency/affinity, OS thread deadlock detection, and MPI communicator/datatype/RMA/replay analysis.

## Subdirectories

- [`fixtures/`](fixtures/README.md): Recorded GDB/MI3 transcripts (`fixtures/gdb14_libstdcxx_locals.mi`, `fixtures/gfortran_ifx_openmp_stop.mi`, `fixtures/rocgdb_amdgpu_lanes.mi`) used for deterministic parser regression testing.

## Contents

### GDB/MI Coordination, Parsing & Resilience

- `test_coordinator.hpp`, `test_coordinator.cpp` (`coordinator_tests`): Tests `GdbRankCoordinator` multi-rank startup, `*stopped`/`*running` state transitions, breakpoint routing, register extraction, variable inspection, deterministic CPU-only ROCm `rocgdb` MI3 parsing (`amdgcn:gfx*` pending-to-resolved kernel breakpoints, `AMDGPU Wave` threads, SIMD lanes, VGPR/PC registers), and opt-in live HIP GPU kernel debugging (`testLiveRocgdbHipKernelOnGpuIfAvailable`, skipped unless `GRIDLOCK_ENABLE_GPU_TESTS=1`).
- `test_gdb_hardening.cpp`: Regression tests for GDB/MI token routing, `RankProcess` re-entrancy, and breakpoint/catchpoint deduplication.
- `test_gdb_crash_resilience.cpp` (`gdb_crash_resilience_tests`): Headless QTest suite for mid-run GDB worker crash unwinding, pending MI rejection, and barrier recovery.
- `test_mi_parser.cpp` (`mi_parser_tests`): Tests `GdbConsoleWidget` GDB/MI output normalization, record stream classification, and `InlineFindBar` integration (embeds its `QObject` fixture via `#include "test_mi_parser.moc"`).
- `test_sanitizer.hpp`, `test_sanitizer.cpp` (`test_hpc_core_suite`): Exercises `MiSanitizer` length truncation, MI brace/bracket recursion depth caps, and ASCII control-character escaping.
- `test_adversarial_parsers.cpp` (`test_hpc_core_suite`): Deterministic adversarial fuzz and concurrency QTest suite covering GDB/MI nesting limits and malformed records.

### Consolidated HPC Core Suite Entry, Memory, DWARF & LSP

- `test_hpc_core_suite_main.cpp`: Consolidated `QApplication` entry point running the 17 HPC core sub-suites (`test_hpc_core_suite`).
- `test_lsp.hpp`, `test_lsp.cpp` (`lsp_tests`): Tests `ClangdLspClient` (`JsonRpcFramer` `Content-Length` framing, fragmented JSON-RPC packets, initialization replies, async hover markdown extraction, `didOpen`/`didChange`/`didClose` document lifecycle, crash recovery, missing-binary graceful degradation, `compile_commands.json` precedence, diagnostics, completion, and cross-file navigation/rename).
- `test_memory_differ.cpp` (`test_hpc_core_suite`): Unit tests for `MemoryDiffer` and `NativeMemoryReader` cross-process memory operations.
- `test_memory_export.hpp`, `test_memory_export.cpp` (`test_hpc_core_suite`): Verifies `MemoryExporter` byte-exact raw dumps, 2D CSV matrix formatting across `Int32`/`Float`/`Double`, and buffer underflow guards.
- `test_libdw_dwarf.cpp` (`libdw_dwarf_tests`): Headless QTest suite for optional elfutils `libdw` DWARF 4/5 line lookup, inline chains, and struct layout decoding.

### MPI, OpenMP & OS Thread Concurrency

- `test_finalize_wait_detection.cpp` (`test_hpc_core_suite`): Tests `MPI_Finalize` wait-state detection and collective mismatch discrimination.
- `test_mpi_communicator_registry.cpp` (`test_hpc_core_suite`): Unit and conditional live-PMPI tests for `MpiCommunicatorRegistry`, sub-communicator world-rank mapping, and 2D/3D Cartesian topologies.
- `test_mpi_datatype_and_collectives.cpp` (`test_hpc_core_suite`): Unit and conditional live-PMPI tests for `MpiDatatypeRegistry`, payload preview decoding, and collective tracking.
- `test_mpi_rma_and_persistent.cpp` (`test_hpc_core_suite`): Unit and SHM wire-format tests for MPI-3/4 one-sided RMA epoch audits and persistent request tracking.
- `test_mpi_deterministic_replay.cpp` (`test_hpc_core_suite`): Unit tests for `MpiDeterministicReplay` binary trace format and workspace trace discovery.
- `test_hybrid_mpi_omp_analyzer.cpp` (`test_hpc_core_suite`): Unit tests for `HybridMpiOmpAnalyzer` (`MPI_Init_thread` concurrency linting and thread-level mismatch detection).
- `test_ompd_hierarchy.cpp` (`test_hpc_core_suite`): Unit tests for OMPD `omp-tools.h` handle traversal (`address_space` -> `thread` -> enclosing `parallel`).
- `test_omp_concurrency.cpp` (`test_hpc_core_suite`): Unit tests for OpenMP barrier straggler detection and `omp_lock_t`/`omp_nest_lock_t`/`#pragma omp critical` contention tracking.
- `test_omp_task_affinity.cpp` (`test_hpc_core_suite`): Unit tests for OpenMP task `depend(in|out|inout)` JSON parsing and Linux `/proc` + sysfs NUMA `ThreadAffinityProbe`.
- `test_os_threads_and_deadlock.cpp` (`os_threads_and_deadlock_tests`): Unit and offscreen UI tests for `DeadlockDetector`, `OsThreadTracker`, and `libgridlock_pthread.so` wait-graph analysis.

## Expected Behavior & Invariants

- **Opt-In Hardware GPU Probing (`GRIDLOCK_ENABLE_GPU_TESTS=1`)**: Standard runs skip live GPU hardware execution (`testLiveRocgdbHipKernelOnGpuIfAvailable`) by default while keeping CPU-only mock `rocgdb` MI3 tests active; pass `GRIDLOCK_ENABLE_GPU_TESTS=1` manually for live `/dev/kfd` + `hipcc` + `rocgdb` verification.
- **Single-File `.moc` Rule (`mi_parser_tests`)**: Because `test_mi_parser.cpp` defines its `QObject` test class directly in `.cpp`, `meson.build` must keep `sources : 'tests/hpc/test_mi_parser.cpp'` inside `qt6.compile_moc(...)`.
- **Adversarial Input Hardening**: New GDB/MI parsing or escaping fixes must add regression coverage in `test_sanitizer.cpp`, `test_adversarial_parsers.cpp`, or `test_coordinator.cpp`.

## Maintainer & Agent Notes

- `coordinator_tests` links the split `src/core/hpc/gdb/` translation units (`src/core/hpc/gdb/GdbRankCoordinator.cpp`, `src/core/hpc/gdb/GdbMiParser.cpp`, `src/core/hpc/gdb/GdbRankInspection.cpp`, `src/core/hpc/gdb/GdbRankCommands.cpp`, and siblings); update build target source lists whenever splitting or renaming files in `src/core/hpc/gdb/`.
- Keep `lsp_tests` and `test_hpc_core_suite` executable offline without external cluster daemons or live `clangd` binaries.
- Maintain strict `< 950` lines per file and update this `README.md` when adding new backend test targets.

## Verification

Run the relevant headless test targets using any supported build system:

- **Bazel:** `bazel test //:coordinator_tests //:lsp_tests //:test_hpc_core_suite //:os_threads_and_deadlock_tests //:mi_parser_tests --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(coordinator_tests|lsp_tests|test_hpc_core_suite|os_threads_and_deadlock_tests|mi_parser_tests|libdw_dwarf_tests|gdb_crash_resilience_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir coordinator_tests lsp_tests test_hpc_core_suite os_threads_and_deadlock_tests mi_parser_tests libdw_dwarf_tests gdb_crash_resilience_tests --print-errorlogs`
