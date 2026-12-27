# MPI Diagnostic & Telemetry Widgets (`src/ui/widgets/mpi/`)

Rank comparison, deadlock diagnostics, collective alignment, point-to-point message queues, RMA/persistent request auditing, and MPI network packet trace widgets.

## Contents

- `DifferentialGrid.hpp`, `DifferentialGrid.cpp`:
  - 2D table comparing MPI ranks (rows) against watched expressions (columns) with cross-rank outlier highlighting.
- `MpiDiagnosticsWidget.hpp`, `MpiDiagnosticsWidget.cpp`:
  - Automated MPI wait-for deadlock, collective mismatch, and deterministic replay control dashboard.
- `MpiNetworkLogWidget.hpp`, `MpiNetworkLogWidget.cpp`:
  - Structured 6-column P2P and collective MPI network packet trace and event logging view.
- `CollectiveAlignmentWidget.hpp`, `CollectiveAlignmentWidget.cpp`:
  - 4-column MPI Collective Alignment Matrix `(Caller Location, MPI Collective, Rank Set, Status)` with semantic validation banner.
- `MpiMessageQueueWidget.hpp`, `MpiMessageQueueWidget.cpp`:
  - Point-to-point MPI message queue and non-blocking `MPI_Request` inspector panel.
- `MpiRmaAuditWidget.hpp`, `MpiRmaAuditWidget.cpp`:
  - MPI-3/4 One-Sided RMA Window/Epoch and Persistent/Partitioned Request audit panel.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_docks_and_terminal_tests //:mpi_diagnostics_timestamp_tests //:perf_hud_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_docks_and_terminal_tests|mpi_diagnostics_timestamp_tests|perf_hud_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_docks_and_terminal_tests mpi_diagnostics_timestamp_tests perf_hud_tests --print-errorlogs`
