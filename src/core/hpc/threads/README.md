# OS Threads, Mutex Tracing & Deadlock Detection (`src/core/hpc/threads/`)

Unified 1:1 OS kernel thread lifecycle tracking, lightweight `LD_PRELOAD` `pthread` mutex/condvar contention tracing, and live wait-for deadlock cycle plus AB-BA lock-order inversion detection.

## Contents

- `OsThreadTypes.hpp`:
  - Core data types (`OsThreadState`, `OsThreadRecord`, lock and contention event records) shared across tracer ingestion, deadlock analysis, and `OsThreadsView`.
- `GridlockPthreadTrace.h`:
  - Shared C99/C++ wire-format constants (`GridlockPthreadEventKind`) between `libgridlock_pthread` and `OsThreadTracker`.
- `gridlock_pthread.c`:
  - Standalone C99 `LD_PRELOAD` interposer (`libgridlock_pthread.so`) capturing 1:1 OS-thread creation/exit and `pthread_mutex` / `pthread_cond` lock/wait/contention events with minimal overhead.
- `OsThreadTracker.hpp`, `OsThreadTracker.cpp`:
  - Ingests `libgridlock_pthread` trace events, merges them with debugger `ThreadEntry` snapshots (keyed by preserved Linux LWP `osTid`), and resolves owning library/symbol names.
- `DeadlockDetector.hpp`, `DeadlockDetector.cpp`:
  - Live DFS wait-for cycle detector and AB-BA lock-order inversion analyzer surfacing deadlocks to `OsThreadsView` and diagnostics alerts.

## Architecture

Arrows below show trace and debugger event ingestion into `OsThreadTracker` and `DeadlockDetector`.

```mermaid
flowchart LR
  Preload["gridlock_pthread.c (LD_PRELOAD)"] --> Wire["GridlockPthreadTrace.h"]
  Wire --> Tracker["OsThreadTracker (OsThreadTypes)"]
  Dbg["IBackendCoordinator ThreadEntry (osTid)"] --> Tracker
  Tracker --> DD["DeadlockDetector (Wait-For DFS & AB-BA)"]
  Tracker --> View["OsThreadsView (src/ui/views/threads)"]
  DD --> View
```

## Verification

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:os_threads_and_deadlock_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^os_threads_and_deadlock_tests$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir os_threads_and_deadlock_tests --print-errorlogs`
