# Subprocess Execution & Trust Seam (`src/core/process/`)

Shared, mockable subprocess runner interface enforcing workspace trust, POSIX process-group isolation (`setpgid` + `PR_SET_PDEATHSIG`), bounded stdout/stderr caps, machine-parseable locale guards, and safe termination (`SIGTERM` -> grace -> `SIGKILL`) across build providers, formatters, LSP probes, and Git runners.

## Contents

- `ProcessTypes.hpp`:
  - Value types and policies for subprocess execution: `ProcessTrustPolicy` (`AlwaysAllowed`, `WorkspaceTrustedRequired`), `ProcessLocalePolicy`, `ProcessRequest`, `ProcessResult`, and `ProcessCallbacks`.
- `IProcessRunner.hpp`:
  - Pure-virtual `IProcessRunner` interface exposing synchronous (`runSync`), asynchronous (`runAsync`), and workspace trust (`isWorkspaceTrusted`) operations with zero direct `QProcess` coupling in callers.
- `TrustedProcessRunner.hpp`, `TrustedProcessRunner.cpp`:
  - Production `IProcessRunner` implementation backed by `QProcess` and `ConfigManager::isWorkspaceTrusted()`, applying POSIX child process-group isolation, bounded output capture, timeouts, and clean `finished -> deleteLater()` teardown.
- `MockProcessRunner.hpp`:
  - Header-only deterministic `IProcessRunner` test double recording every `ProcessRequest` and delivering scripted sync or delayed async `ProcessResult` responses with zero OS subprocesses.

## Architecture

Arrows below represent request validation and dispatch from core/UI callers through `IProcessRunner`.

```mermaid
flowchart LR
  Callers["Build Providers / Formatters / Git / LSP"] --> Iface["IProcessRunner"]
  Iface --> Prod["TrustedProcessRunner"]
  Iface --> Mock["MockProcessRunner (Tests)"]
  Prod --> Trust["ConfigManager Workspace Trust"]
  Prod --> Child["QProcess (setpgid + Bounded Output + Timeout)"]
```

## Expected Behavior & Invariants

- Callers never pass shell command strings (`/bin/sh -c`); `ProcessRequest` carries explicit `program` + `arguments` argv vectors.
- When `trustPolicy == ProcessTrustPolicy::WorkspaceTrustedRequired`, untrusted workspaces fail fast before `QProcess::start()` is ever called.
- Output capture is strictly capped to prevent unbounded memory growth from runaway child tools.

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_process_runner --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_process_runner$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_process_runner --print-errorlogs`
