# HPC, GDB/MI & System Tests (`tests/hpc/`)

Targeted unit and integration suites for multi-rank GDB/MI3 coordination, MI parsing/sanitization, `clangd` LSP hover, Linux native memory reads, CSV/binary exports, and MTU traffic shaping.

## Contents

- `test_coordinator.hpp`, `test_coordinator.cpp` (`coordinator_tests` / `gridlock_tests`):
  - Tests `GdbRankCoordinator` multi-rank startup, `*stopped`/`*running` state transitions, breakpoint routing, register extraction, variable inspection, deterministic CPU-only ROCm `rocgdb` MI3 parsing (`amdgcn:gfx*` pending-to-resolved kernel breakpoints, `AMDGPU Wave` threads, SIMD lanes, and VGPR/PC registers), and opt-in live HIP GPU kernel debugging (`testLiveRocgdbHipKernelOnGpuIfAvailable`, disabled by default via `QSKIP` unless `GRIDLOCK_ENABLE_GPU_TESTS=1` is set).
- `test_mi_parser.cpp` (`mi_parser_tests`):
  - Tests `GdbConsoleWidget` GDB/MI output normalization, record stream classification, and `InlineFindBar` integration (embeds its `QObject` fixture via `#include "test_mi_parser.moc"`).
- `test_sanitizer.hpp`, `test_sanitizer.cpp` (part of `test_hpc_core_suite`):
  - Exercises `MiSanitizer` length truncation, MI brace/bracket recursion depth caps, and ASCII control-character escaping.
- `test_lsp.hpp`, `test_lsp.cpp` (`lsp_tests`):
  - Tests the unified `ClangdLspClient` (`JsonRpcFramer` `Content-Length` framing, fragmented JSON-RPC packets, initialization replies, async hover markdown extraction, `didOpen`/`didChange`/`didClose` document lifecycle, crash recovery, missing-binary graceful degradation, `compile_commands.json` precedence, diagnostics, completion, and cross-file navigation/rename).
- `test_hpc_memory.hpp`, `test_hpc_memory.cpp` (part of `test_hpc_core_suite`):
  - Forks a local child process and verifies `NativeMemoryReader` (`process_vm_readv`) double-array reads directly from child virtual memory.
- `test_memory_export.hpp`, `test_memory_export.cpp` (part of `test_hpc_core_suite`):
  - Verifies `MemoryExporter` byte-exact raw dumps, 2D CSV matrix formatting across `Int32`/`Float`/`Double`, and buffer underflow guards.
- `test_obfuscator.hpp`, `test_obfuscator.cpp` (part of `test_hpc_core_suite`):
  - Verifies `TelemetryObfuscator` constant `1400`-byte MTU padding and `50 ms` timer flushing.

## Expected Behavior & Invariants

- **Opt-In Hardware GPU Probing (`GRIDLOCK_ENABLE_GPU_TESTS=1`)**:
  - Standard `meson test` and CI runs skip live GPU hardware execution (`testLiveRocgdbHipKernelOnGpuIfAvailable`) by default while keeping CPU-only mock `rocgdb` MI3 tests active; pass `GRIDLOCK_ENABLE_GPU_TESTS=1` manually (matching the manual opt-in policy for `./scripts/e2e_cli_suite.mjs`) to run live `/dev/kfd` + `hipcc` + `rocgdb` kernel verification.
- **Ptrace Environment Awareness (`hpc_memory_tests`)**:
  - `test_hpc_memory.cpp` uses Linux `process_vm_readv` between parent and forked child processes under Yama `ptrace_scope`.
- **Single-File `.moc` Rule (`mi_parser_tests`)**:
  - Because `test_mi_parser.cpp` defines its `QObject` test class directly in `.cpp`, `meson.build` must keep `sources : 'tests/hpc/test_mi_parser.cpp'` inside `qt6.compile_moc(...)`.
- **Adversarial Input Hardening**:
  - New GDB/MI parsing or escaping fixes must add regression coverage in `test_sanitizer.cpp` or `test_coordinator.cpp`.

## Maintainer & Agent Notes

- Coordinator Target Linkage:
  - `coordinator_tests` in `meson.build` links `GdbRankCoordinator.cpp`, `GdbMiParser.cpp`, `GdbRankInspection.cpp`, and `GdbRankCommands.cpp` directly.
  - Update its source list whenever splitting or renaming files in `src/core/hpc/gdb/`.
- Offline Execution Guarantees:
  - Keep `lsp_tests` and `test_hpc_core_suite` executable without external cluster daemons or live `clangd` binaries.
- Paths & File Ceiling:
  - Keep `#include "../../src/..."` relative includes accurate across every file in `tests/hpc/`.
  - Maintain strict `< 950` lines per file and update this `README.md` when adding new backend test targets.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:coordinator_tests //:lsp_tests //:test_hpc_core_suite //:os_threads_and_deadlock_tests //:mi_parser_tests --test_output=errors` (`libdw_dwarf_tests` and `gdb_crash_resilience_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(coordinator_tests|lsp_tests|test_hpc_core_suite|os_threads_and_deadlock_tests|mi_parser_tests|libdw_dwarf_tests|gdb_crash_resilience_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir coordinator_tests lsp_tests test_hpc_core_suite os_threads_and_deadlock_tests mi_parser_tests libdw_dwarf_tests gdb_crash_resilience_tests --print-errorlogs`
