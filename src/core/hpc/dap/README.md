# DAP Backend Coordinator (`src/core/hpc/dap/`)

Debug Adapter Protocol (DAP) coordinator implementing `IBackendCoordinator` for `Content-Length` JSON-framed `lldb-dap` / `lldb-vscode` sessions across single-rank, multi-rank, and remote targets.

## Contents

- `DapCoordinator.hpp`:
  - Defines `SessionState` lifecycle enum (`Disconnected`, `Launching`, `Queued`, `Running`, `Paused`, `Terminating`) and declares `DapCoordinator` implementing `IBackendCoordinator`, managing DAP subprocess streams, monotonically increasing `seq` IDs, breakpoint caches, and `variablesReference` handles.
- `DapCoordinator.cpp`:
  - Implements `QProcess` adapter lifecycle, `JsonRpcFramer` `Content-Length` packet accumulation, request serialization, safe env-var newline parsing, and clean session teardown (`stopAll` / `stopSession` / `terminateSession`).
- `DapCoordinatorEvents.cpp`:
  - Dispatches incoming DAP `response` (`initialize`, `stackTrace`, `threads`, `scopes`, `variables`, `readMemory`, `evaluate`, `dataBreakpointInfo`, `setFunctionBreakpoints`) and `event` (`initialized`, `stopped` -> `IBackendCoordinator::rankStopped`, `output`, `process`, `terminated`) messages, maps Linux OS TIDs cleanly to rank `0` without UI allocation storms, and handles async heatmap reads.
- `DapCoordinatorRequests.cpp`:
  - Implements outbound target `launch`/`attach` setup, stepping (`continue`, `next`, `stepIn`, `stepOut`, `pause`), source/symbolic (`setFunctionBreakpoints`) breakpoints, hardware data watchpoints (`syncDataBreakpoints`), inspection queries, `NativeMemoryReader` fast-path reads, `MiSanitizer`-guarded REPL commands, and live variable/register writes.

## Architecture

Arrows below show outbound request encoding and inbound event/response routing through `DapCoordinator`.

```mermaid
flowchart LR
  IBC["IBackendCoordinator Callers"] --> Req["DapCoordinatorRequests (launch / step / bps / inspect)"]
  Req --> Core["DapCoordinator (QProcess + JsonRpcFramer)"]
  Core <--> Adapter["lldb-dap Subprocess (JSON-RPC stdio)"]
  Core --> Ev["DapCoordinatorEvents (rankStopped / frames / vars / heatmap)"]
  Ev --> IBC
```

## Expected Behavior & Invariants

- **Exact `Content-Length` Framing**:
  - Incoming byte streams parse strictly by byte length across arbitrary chunk splits (`tests/dap/test_dap_parser.cpp`).
- **SessionState & Rank Mapping Discipline**:
  - Execution and inspection requests honor `SessionState` transitions; Linux OS TIDs from `lldb-dap` map to logical rank `0` (never used directly as vector indices), and `ThreadEntry::osTid` stays `0` when unavailable rather than spoofing logical thread IDs.
- **Native Memory Bridge Fallback**:
  - When `process_vm_readv` lacks permissions or remote targets lack local PIDs, memory inspection falls back cleanly to DAP `readMemory`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_dap_suite //:test_dap_eventpoints_and_checkpoints --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_dap_suite|test_dap_eventpoints_and_checkpoints)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_dap_suite test_dap_eventpoints_and_checkpoints --print-errorlogs`
