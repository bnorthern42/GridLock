# Memory, Profiler & Register Views (`src/ui/views/memory/`)

Live hex/ASCII memory inspection, typed `(StructType*)0x...` overlays, heap/smaps treemap profiling, and CPU register delta tables.

## Contents

- `MemView.hpp`, `MemView.cpp`, `MemViewRender.cpp`: Segmented hex dump and library memory map view, cross-rank diffing, CSV/`.bin` export, and HTML/text hex rendering.
- `MemoryProfilerWidget.hpp`, `MemoryProfilerWidget.cpp`, `MemoryProfilerChart.cpp`: `/proc/<pid>/smaps` + `LD_PRELOAD` heap-caller treemap profiler and sortable breakdown table.
- `RegisterView.hpp`, `RegisterView.cpp`: Per-rank/per-thread GP and SIMD register table with value-delta highlighting.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:mem_reg_watch_hardening_tests --test_output=errors` (`ui_tests_part1`..`4` are also registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(mem_reg_watch_hardening_tests|ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir mem_reg_watch_hardening_tests ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 --print-errorlogs`
