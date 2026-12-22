# OpenMP OMPD Inspector (`src/core/hpc/openmp/`)

RAII-managed `libompd.so` dynamic loader and graceful GDB/LLDB fallback engine (`OmpdInspector`) that inspects OpenMP logical parallel regions, teams, `omp_get_thread_num()` thread mappings, barrier/reduction wait states, `omp task` creation backtraces, and runtime frame collapsing (`GOMP_*`, `__kmp_*`, `ompc_*`).

## Contents

- `OmpdInspector.hpp`, `OmpdInspector.cpp`: RAII `OmpdLibraryHandle` `dlopen` loading, target OpenMP runtime detection, snapshot aggregate helpers, and structured OMPD JSON parsing.
- `OmpdThreadFallback.cpp`: OpenMP runtime frame detection/collapsing, barrier classification, and heuristic nested team/task synthesis from debugger thread stacks.
- `OmpdAbi.hpp`, `OmpdHierarchyTraversal.cpp`, `LibgompFallbackInspector.hpp`/`.cpp`, `OmpConcurrencyAnalyzer.hpp`/`.cpp`, `ThreadAffinityProbe.hpp`/`.cpp`: OMPD C ABI bindings, handle traversal, `libgomp` fallback, concurrency analysis, and thread affinity probing.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:os_threads_and_deadlock_tests //:coordinator_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(os_threads_and_deadlock_tests|coordinator_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir os_threads_and_deadlock_tests coordinator_tests --print-errorlogs`
