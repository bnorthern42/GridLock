# MPI Diagnostic & Telemetry Widgets (`src/ui/widgets/mpi/`)

Rank comparison, deadlock diagnostics, and MPI P2P/collective trace widgets.

## Contents

- `DifferentialGrid.hpp`, `DifferentialGrid.cpp`: 2D table comparing MPI ranks (rows) against watched expressions (columns) with cross-rank outlier highlighting.
- `MpiDiagnosticsWidget.hpp`, `MpiDiagnosticsWidget.cpp`: Automated MPI wait-for deadlock and collective mismatch alert dashboard.
- `MpiNetworkLogWidget.hpp`, `MpiNetworkLogWidget.cpp`: 6-column P2P and collective MPI network trace table.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_docks_and_terminal_tests --test_output=errors` (`mpi_diagnostics_timestamp_tests` and `perf_hud_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_docks_and_terminal_tests|mpi_diagnostics_timestamp_tests|perf_hud_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_docks_and_terminal_tests mpi_diagnostics_timestamp_tests perf_hud_tests --print-errorlogs`
