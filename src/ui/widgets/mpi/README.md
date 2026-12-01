# MPI Diagnostic & Telemetry Widgets (`src/ui/widgets/mpi/`)

Rank comparison, deadlock diagnostics, and MPI P2P/collective trace widgets.

## Contents

- `DifferentialGrid.hpp`, `DifferentialGrid.cpp`: 2D table comparing MPI ranks (rows) against watched expressions (columns) with cross-rank outlier highlighting.
- `MpiDiagnosticsWidget.hpp`, `MpiDiagnosticsWidget.cpp`: Automated MPI wait-for deadlock and collective mismatch alert dashboard.
- `MpiNetworkLogWidget.hpp`, `MpiNetworkLogWidget.cpp`: 6-column P2P and collective MPI network trace table.
