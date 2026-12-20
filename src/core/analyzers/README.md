# Diagnostics Analyzers (`src/core/analyzers/`)

Focused runtime analyzers for floating-point anomalies and hybrid MPI + OpenMP concurrency issues.

## Contents

- `FloatingPointDiagnostics.hpp`, `FloatingPointDiagnostics.cpp`: Detects NaN/Inf/subnormal values, FTZ/DAZ register flags (`MXCSR`/`FPCR`), and mixed-precision range/truncation hazards.
- `HybridMpiOmpAnalyzer.hpp`, `HybridMpiOmpAnalyzer.cpp`: Validates `MPI_Init_thread` threading-level rules (`SINGLE`, `FUNNELED`, `SERIALIZED`) against active OpenMP team threads.
