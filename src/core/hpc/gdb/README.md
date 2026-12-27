# GDB/MI3 Rank Backend (`src/core/hpc/gdb/`)

Multi-rank GDB Machine Interface v3 (`gdb --interpreter=mi3`) process launcher, FIFO transport, asynchronous MI stream parser, execution/breakpoint/checkpoint command builders, frame/varobj inspector, transcript recorder, and payload sanitizer.

## Contents

- `GdbRankCoordinator.hpp`, `GdbRankCoordinator.cpp`:
  - `GdbRankCoordinator` implementing `IBackendCoordinator`: owns per-rank `QProcess` instances, `0700`-scoped POSIX named pipe descriptors, pending/resolved breakpoint/watchpoint/catchpoint/checkpoint tables, per-rank architecture/GPU lane state, FIFO/`QProcess` command transport (`buildGdbBaseArgs`, safe-init flags `-nx` in untrusted workspaces), crash handlers, and session teardown (`stopAll`).
- `GdbRankLaunch.cpp`, `MpiLauncherCommandBuilder.hpp`:
  - Launches multi-rank sessions via `MpiLauncherCommandBuilder` (`MpiLauncherFamily` classification and CLI flag building for Open MPI / MPICH / Intel MPI / Slurm `srun`) with `0700` FIFOs, or single-rank `gdb` / `rocgdb` / `cuda-gdb`, applies `ProjectSettings::environmentVariables`, and handles local `/proc` attach, core files, and remote `gdbserver`/`qemu-user` connections.
- `GdbMiParser.hpp`, `GdbMiParser.cpp`, `GdbRankMiRecords.cpp`:
  - Quote- and escape-aware balanced-delimiter GDB/MI3 scanner (`GdbMiParser.hpp`), incremental async/result record router (`*stopped`/`*running`, GPU lane/thread switches, register name tables, evaluations, memory reads, inferior output), and out-of-line breakpoint/checkpoint record parsers supporting GDB 16+ `Active` columns (`GdbRankMiRecords.cpp`).
- `GdbRankCommands.cpp`:
  - Emits MI commands for execution stepping (`-exec-*`), reverse debugging, signal `handle` rules, console dispatch/completions, watch variables, and variable/register writes.
- `GdbRankBreakpoints.cpp`, `GdbRankSymbolicBreakpoints.cpp`:
  - Per-rank source, address, temporary, regex, and symbolic/pending function breakpoint management (`-break-insert`, `-break-disable`, `-break-enable`, `-break-delete`), data watchpoints, and catchpoints.
- `GdbRankInspection.cpp`:
  - 64-frame backtrace unwinding (`requestStackAndThreads`), Linux LWP `osTid` preservation from GDB/MI `target-id`, OpenMP/`AMDGPU Wave`/`CUDA` thread parsing, `selectStackFrame`, and lazy `varobj` child expansion (`requestVariableChildren`).
- `LanguageExpressionHelper.hpp`:
  - Header-only source-language expression utilities (`SourceLanguage`, `FortranArrayDimension`, `FortranArrayTypeInfo`) for 1-based Fortran slicing and column-major vs. row-major linear indexing.
- `MiSanitizer.hpp`, `MiSanitizer.cpp`:
  - Defensive payload size truncation, brace/bracket nesting depth limits, and control-character escaping (`SanitizationResult`) on untrusted MI streams and user expressions.
- `GdbMiTranscriptRecorder.hpp`:
  - Thread-safe bounded ring-buffer recorder and privacy sanitizer (`SanitizeContext`) for GDB/MI session traces.

## Architecture

Arrows below show session launch, MI command dispatch, and inbound MI parsing across the split coordinator units.

```mermaid
flowchart LR
  IBC["IBackendCoordinator Callers"] --> Launch["GdbRankLaunch & MpiLauncherCommandBuilder"]
  IBC --> Cmds["GdbRankCommands & Breakpoints & SymbolicBreakpoints"]
  Launch --> Core["GdbRankCoordinator (QProcess / 0700 FIFOs)"]
  Cmds --> Core
  Core --> San["MiSanitizer & GdbMiTranscriptRecorder"]
  Core --> Parser["GdbMiParser & GdbRankMiRecords & GdbRankInspection"]
  Parser --> IBC
```

## Expected Behavior & Invariants

- **Strict `*stopped` Synchronization**:
  - Disassembly, frame, register, and variable queries remain gated until `GdbMiParser.cpp` processes `*stopped` with a valid thread and frame context.
- **0700 FIFO & Safe-Init Hygiene**:
  - Named FIFOs live inside `0700` per-session directories and unlink cleanly on exit or error; untrusted workspaces pass `-nx` to prevent automatic `.gdbinit` execution.
- **No Root-Safeguard Bypasses**:
  - Never inject `OMPI_ALLOW_RUN_AS_ROOT*` or `PRTE_ALLOW_RUN_AS_ROOT*` in `src/`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:coordinator_tests //:test_hpc_core_suite //:mi_parser_tests //:test_debugger_safe_init_and_fifo //:test_symbolic_breakpoints --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(coordinator_tests|test_hpc_core_suite|mi_parser_tests|gdb_crash_resilience_tests|test_debugger_safe_init_and_fifo|test_symbolic_breakpoints)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir coordinator_tests test_hpc_core_suite mi_parser_tests gdb_crash_resilience_tests test_debugger_safe_init_and_fifo test_symbolic_breakpoints --print-errorlogs`
