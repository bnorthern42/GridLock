# OpenMP Inspector Widgets (`src/ui/widgets/openmp/`)

Interactive widgets for inspecting OpenMP teams, barriers, tasks, and dependency graphs.

## Contents

- `OpenMpInspectorTabs.cpp`: Tabbed sub-view builders (teams/barriers, ICV scopes, CPU/NUMA) for `OpenMpInspectorWidget`.
- `OpenMpTaskWidget.hpp`, `OpenMpTaskWidget.cpp`, `OpenMpTaskGraphView.cpp`: Filterable OpenMP task table/blocker analyzer (`OpenMpTaskWidget.cpp`) and interactive keyboard-navigable task dependency DAG canvas (`OpenMpTaskGraphView.cpp`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:os_threads_and_deadlock_tests //:ui_docks_and_terminal_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(os_threads_and_deadlock_tests|ui_docks_and_terminal_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir os_threads_and_deadlock_tests ui_docks_and_terminal_tests --print-errorlogs`
