# Memory, Profiler & Register Views (`src/ui/views/memory/`)

Live hex/ASCII memory inspection, typed `(StructType*)0x...` overlays, heap/smaps treemap profiling, and CPU register delta tables.

## Contents

- `MemView.hpp`, `MemView.cpp`, `MemViewRender.cpp`: Segmented hex dump and library memory map view, cross-rank diffing, CSV/`.bin` export, and HTML/text hex rendering.
- `MemoryRankDiffCoordinator.hpp`, `MemoryRankDiffCoordinator.cpp`: Asynchronous multi-rank and multi-thread memory diff coordinator (`MemoryCompareScope`, `MemoryDiffTargetEntry`, `MemoryDiffBatchResult`) backing `MemView` comparison sessions.
- `MemoryProfilerWidget.hpp`, `MemoryProfilerWidget.cpp`, `MemoryProfilerChart.cpp`: `/proc/<pid>/smaps` + `LD_PRELOAD` heap-caller treemap profiler (`MemoryTreemapCanvas`) and sortable breakdown table.
- `RegisterView.hpp`, `RegisterView.cpp`, `RegisterViewSimdTree.cpp`, `RegisterViewLayout.cpp`, `RegisterViewFlowLayout.hpp`: Per-rank/per-thread GP and collapsible grouped SIMD vector register tree (`f32`/`f64`/`i8`/`i16`/`i32`/`i64`/`hex` lanes, FP trap toggles, value-delta highlighting, wrapping flow toolbars, non-collapsible ABI/register splitter, and scrollable column sizing).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:mem_reg_watch_hardening_tests --test_output=errors` (`ui_tests_part1`..`4` are also registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(mem_reg_watch_hardening_tests|ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir mem_reg_watch_hardening_tests ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 --print-errorlogs`
