# GDB/MI3 Rank Backend (`src/core/hpc/gdb/`)

Multi-rank GDB Machine Interface v3 (`gdb --interpreter=mi3`) process launcher, asynchronous MI stream parser, execution/breakpoint command builder, frame/varobj inspector, and payload sanitizer.

## Contents

- `GdbRankCoordinator.hpp` (`739` lines):
  - Declares `GdbRankCoordinator` implementing `IBackendCoordinator`.
  - Owns per-rank `QProcess` instances, POSIX named pipe descriptors, pending/resolved breakpoint (`^done,bkpt`, `=breakpoint-created`, `=breakpoint-modified`) and watchpoint/catchpoint tables, per-rank target architecture and GPU SIMD lane tracking (`activeArchitectureForRank()`, `activeLaneForRank()`), signal dispositions, and checkpoint records.
- `GdbRankCoordinator.cpp`:
  - Implements coordinator lifecycle, `buildGdbBaseArgs`, FIFO/`QProcess` command transport (`queueOrWriteCmd`, `writeCmd`, `handleGdbOutput`), crash handlers, and session teardown (`stopAll`).
- `GdbRankLaunch.cpp`:
  - Launches multi-rank sessions via `mpirun`/`mpiexec` and `mkfifo` named pipes, or standalone single-rank `gdb` / `rocgdb` / `cuda-gdb`.
  - Resolves `ConfigManager::debuggerEngine()` (`gdb`, `rocgdb`, `cuda-gdb`), probes sibling `rocgdb-py_3.x` binaries against local Python 3 runtimes (`LD_LIBRARY_PATH` + `PYTHONHOME`) when host Python exceeds the packaged `rocm-gdb` wrapper version, and handles local `/proc` attach and remote `gdbserver`/`qemu-user` connections.
- `GdbMiParser.cpp` (`483` lines):
  - Implements incremental GDB/MI3 stream parsing in `processGdbOutput`.
  - Routes `*stopped`/`*running`, `=thread-selected`/`^done,new-thread-id` GPU lane/thread switches, `214-data-list-register-names` per-architecture register name tables (for AMDGPU `amdgcn:gfx*` vector/scalar/PC registers alongside `x86_64`), hover/expression evaluations, locals, memory reads, watchpoint triggers, and inferior stdout/stderr.
- `GdbRankCommands.cpp`:
  - Emits MI commands for execution stepping (`-exec-*`), reverse debugging, signal `handle` rules, console dispatch/completions, watch variable registration, and variable/register writes.
- `GdbRankBreakpoints.cpp`:
  - Emits MI commands and tracks per-rank state for source/address/temporary/regex breakpoints, data watchpoints, and catchpoints (`^done,bkpt` and `=breakpoint-*` resolution).
- `GdbRankInspection.cpp` (`535` lines):
  - Implements 64-frame backtrace unwinding (`requestStackAndThreads`), OS/OpenMP and `AMDGPU Wave` / `CUDA` thread parsing, `selectStackFrame`, and lazy `varobj` child expansion (`requestVariableChildren`).
- `MiSanitizer.hpp` (`57` lines), `MiSanitizer.cpp`:
  - Enforces payload size truncation, brace/bracket nesting depth limits, and ASCII control-character escaping on untrusted MI streams.

## Expected Behavior & Invariants

- **Strict `*stopped` Synchronization**:
  - Disassembly, frame, register, and variable queries remain gated until `GdbMiParser.cpp` processes `*stopped` with a valid thread and frame context.
- **FIFO & Process Teardown Safety**:
  - Named FIFOs under `/tmp` must unlink cleanly on exit or error; session termination must cleanly kill child `gdb` PIDs without leaving orphaned processes.
- **Adversarial MI Hardening**:
  - Oversized payloads, deeply nested tuples/lists, and injected control characters pass through `MiSanitizer` guards (`tests/hpc/test_sanitizer.cpp`, `tests/hpc/test_coordinator.cpp`).
- **Bounds-Checked Rank Dispatch**:
  - Every per-rank operation validates `rankId >= 0 && rankId < m_ranks.size()` before indexing rank state.

## Maintainer & Agent Notes

- Preserve the split across the four coordinator `.cpp` files (lifecycle, MI parsing, frame/varobj inspection, command emission) so each file stays well under the `< 950` line limit.
- Any new GDB/MI3 async record handler belongs in `GdbMiParser.cpp` with matching unit coverage in `tests/hpc/test_coordinator.cpp` or `tests/hpc/test_mi_parser.cpp`.
- Never fire execution (`-exec-*`) or inspection (`-data-disassemble`, `-stack-list-frames`) commands blindly; synchronize state transitions on `*stopped` / `*running` tokens.
- Check `meson.build` (`coordinator_test_src`, `dap_commands_test_src`, `dap_variables_test_src`, `advanced_features_test_src`) whenever adding or splitting files here, as multiple test targets compile GDB files directly.
- Update this `README.md` whenever adding new MI helpers or splitting coordinator files.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:coordinator_tests //:test_hpc_core_suite --test_output=errors` (`mi_parser_tests` and `gdb_crash_resilience_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(coordinator_tests|test_hpc_core_suite|mi_parser_tests|gdb_crash_resilience_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir coordinator_tests test_hpc_core_suite mi_parser_tests gdb_crash_resilience_tests --print-errorlogs`
