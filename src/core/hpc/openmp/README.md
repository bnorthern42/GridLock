# OpenMP OMPD Inspector (`src/core/hpc/openmp/`)

RAII-managed `libompd.so` dynamic loader, `omp-tools.h` hierarchy traversal, GCC `libgomp` DWARF/symbol fallback inspector, barrier straggler and lock-contention analyzer, and single-host Linux CPU/NUMA thread affinity prober.

## Contents

- `OmpdAbi.hpp`:
  - Portable OpenMP 5.0/5.1 OMPD C ABI types and dynamic `dlsym` function table (`omp-tools.h` compatible).
- `OmpdInspector.hpp`, `OmpdInspector.cpp`:
  - RAII `OmpdLibraryHandle` `dlopen` loading, runtime detection, snapshot aggregate helpers (`OmpBarrierState`, `OmpIcvScope`, `OmpLockKind`, `OmpLockRecord`), and structured OMPD JSON parsing.
- `OmpdHierarchyTraversal.cpp`:
  - `omp-tools.h` OMPD handle traversal (`address_space` -> `thread` -> enclosing `parallel` chain -> team/task/ICV enumeration) using preserved Linux LWP `ThreadEntry::osTid`.
- `OmpdThreadFallback.cpp`:
  - OpenMP runtime frame collapsing (`GOMP_*`, `__kmp_*`, `ompc_*`), barrier classification, and heuristic nested team/task synthesis from debugger thread stacks when `libompd.so` is absent.
- `LibgompFallbackInspector.hpp`, `LibgompFallbackInspector.cpp`:
  - GCC `libgomp` symbol/DWARF fallback inspector (`gomp_thread`, `gomp_team`, `gomp_task`, `GompIcvState`, `OmpDataSharingKind`) and `.omp_data_*` outlined variable unpacking (`UnpackedOmpVariable`).
- `OmpConcurrencyAnalyzer.hpp`, `OmpConcurrencyAnalyzer.cpp`:
  - OpenMP barrier straggler detection (`OmpBarrierStraggler`) and `omp_lock_t` / `omp_nest_lock_t` / `#pragma omp critical` contention and deadlock cycle analysis.
- `ThreadAffinityProbe.hpp`, `ThreadAffinityProbe.cpp`:
  - Single-host Linux `/proc/<pid>/task/<tid>/stat`, `sched_getaffinity`, and `/sys/devices/system/node` CPU/NUMA affinity probe (`NumaTopology`, `OmpAffinityStatus`, `ThreadAffinityInfo`).

## Architecture

Arrows below show how `OmpdInspector` combines OMPD or fallback inspection with concurrency and Linux affinity probing.

```mermaid
flowchart LR
  Threads["IBackendCoordinator Threads (osTid + Frames)"] --> Insp["OmpdInspector (OmpdAbi)"]
  Insp --> Trav["OmpdHierarchyTraversal (libompd.so)"]
  Insp --> Fallback["OmpdThreadFallback & LibgompFallbackInspector"]
  Trav --> Conc["OmpConcurrencyAnalyzer"]
  Fallback --> Conc
  Threads --> Aff["ThreadAffinityProbe (/proc & sysfs NUMA)"]
  Conc --> UI["OpenMpInspectorWidget"]
  Aff --> UI
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:os_threads_and_deadlock_tests //:test_hpc_core_suite //:coordinator_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(os_threads_and_deadlock_tests|test_hpc_core_suite|coordinator_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir os_threads_and_deadlock_tests test_hpc_core_suite coordinator_tests --print-errorlogs`
