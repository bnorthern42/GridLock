# Array, Tensor & Timing Plotters (`src/ui/dialogs/plotter/`)

Live auto-refreshing 1D/2D scientific array, complex field, multi-rank overlay, scalar history plotter, zero-copy 2D/3D C/Fortran tensor slice model, and pure-`QPainter` Timepoint/Caliper timing plotter.

## Contents

- `ArrayPlotDialog.hpp`, `ArrayPlotDialog.cpp`:
  - Top-level scientific array visualization dialog coordinating live auto-refresh on stopped ranks via `IBackendCoordinator` / `NativeMemoryReader`, rank subset overlays, statistics HUD metrics, and 1D/2D/Tensor tab switching.
- `ArrayPlotCanvas.hpp`, `ArrayPlotCanvas.cpp`, `ArrayPlotCanvasInput.cpp`:
  - Custom anti-aliased `QPainter` canvas supporting 1D Line, 1D Bar/Stem, 2D Heatmap, Scalar Time-Series History, safe `Log10` scaling, NumPy-style `start:end:stride` slice parsing (`ArraySliceSpec`), and mouse/keyboard zoom and sample-cursor interaction (`ArrayPlotCanvasInput.cpp`).
- `ArrayPlotExport.cpp`:
  - Typed contiguous/strided memory decoders (`Float64`, `Float32`, `Int32`, `Int64`, `UInt8`, `Complex64`, `Complex128`), scalar/complex statistics (`min`, `max`, `mean`, `L2`, `NaN`/`Inf`, mutation diffing), and CSV/PNG/Gnuplot export.
- `TensorSliceTableModel.hpp`, `TensorSliceTableModel.cpp`:
  - Zero-copy `QAbstractTableModel` indexing `[Nx, Ny, Nz]` row-major (C) and column-major (Fortran) slices on demand with `NaN`/`Inf` highlighting and complex `(Re, Im)` tooltips.
- `TimingPlotterDialog.hpp`, `TimingPlotterDialog.cpp`, `TimingPlotCanvasWidget.hpp`, `TimingPlotCanvasWidget.cpp`, `TimingPlotDataset.hpp`, `TimingPlotDataset.cpp`:
  - Lightweight pure-`QPainter` interactive Bar/Line/Scatter dialog and canvas (`TimingPlotCanvasWidget`) with hover crosshair, `PlotDataset` conversions for Timepoints and Caliper reports (`TimingPlotDataset`), and PNG/SVG/CSV export.

## Expected Behavior & Invariants

- **Overflow-Safe Slicing**:
  - Stride, count, and element byte sizes validate against `MemoryBoundsValidator` before allocating sample buffers or calling `process_vm_readv`.
- **Log10 Paint Safety**:
  - `Log10` scaling clamps/masks non-positive samples (`<= 0`) so `QPainter` never receives `NaN` or `Inf` screen coordinates.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:mem_reg_watch_hardening_tests //:ui_helpers_and_dialogs_tests //:test_timepoints --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(mem_reg_watch_hardening_tests|ui_helpers_and_dialogs_tests|test_timepoints)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir mem_reg_watch_hardening_tests ui_helpers_and_dialogs_tests test_timepoints --print-errorlogs`
