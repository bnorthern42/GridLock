# MPI Cluster Rank Views (`src/ui/views/mpi/`)

Visual cluster rank status views for multi-rank MPI debugging sessions.

## Contents

- `ServerRackView.hpp`, `ServerRackView.cpp`, `ServerRackViewRendering.cpp`: MPI rank hardware blade rack widget split across rank state/filtering/selection/context menus (`ServerRackView.cpp`) and custom blade delegate painting, badge styling, and collective/topology overlays (`ServerRackViewRendering.cpp`).
- `MpiCartesianGridWidget.hpp`, `MpiCartesianGridWidget.cpp`: Compact 2D/3D Cartesian topology grid overlay (`MpiCartesianGridCanvas`) visualizing `MPI_Cart_create` communicators and rank neighbors.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_docks_and_terminal_tests //:mpi_diagnostics_timestamp_tests --test_output=errors` (`ui_tests_part1`..`4` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_docks_and_terminal_tests|mpi_diagnostics_timestamp_tests|ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_docks_and_terminal_tests mpi_diagnostics_timestamp_tests ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 --print-errorlogs`
