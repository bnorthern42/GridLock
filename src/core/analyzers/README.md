# Diagnostics Analyzers (`src/core/analyzers/`)

Focused runtime analyzers for floating-point anomalies and hybrid MPI + OpenMP concurrency issues.

## Contents

- `FloatingPointDiagnostics.hpp`, `FloatingPointDiagnostics.cpp`: Detects NaN/Inf/subnormal values, FTZ/DAZ register flags (`MXCSR`/`FPCR`), and mixed-precision range/truncation hazards.
- `HybridMpiOmpAnalyzer.hpp`, `HybridMpiOmpAnalyzer.cpp`: Validates `MPI_Init_thread` threading-level rules (`SINGLE`, `FUNNELED`, `SERIALIZED`) against active OpenMP team threads.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_hpc_core_suite --test_output=errors` (`test_fp_diagnostics`, `mpi_collective_analyzer_tests`, and `mpi_queue_analyzer_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_hpc_core_suite|test_fp_diagnostics|mpi_collective_analyzer_tests|mpi_queue_analyzer_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_hpc_core_suite test_fp_diagnostics mpi_collective_analyzer_tests mpi_queue_analyzer_tests --print-errorlogs`
