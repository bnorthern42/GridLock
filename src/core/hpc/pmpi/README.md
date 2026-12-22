# PMPI Preload Sidecar (`src/core/hpc/pmpi/`)

C99 `LD_PRELOAD` PMPI interception library capturing MPI message queues, derived datatypes, RMA epochs, and deterministic wildcard replay records over shared memory.

## Contents

- `GridlockPmpiShm.h`: Shared-memory ring buffer layout and versioned event structures shared between the sidecar and GridLock host.
- `GridlockPmpiReplay.h`, `gridlock_pmpi_replay.c`: Record/replay hooks for wildcard receives and non-deterministic test/wait operations.
- `gridlock_pmpi_internal.h`: Internal helpers shared across PMPI translation units.
- `gridlock_pmpi.c`: Core MPI init/finalize, point-to-point, collective, and communicator interception hooks.
- `gridlock_pmpi_types.c`: Derived `MPI_Datatype` construction, commit, and free tracking.
- `gridlock_pmpi_rma.c`: MPI-3/4 one-sided RMA window/epoch and persistent/partitioned request tracking.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_hpc_core_suite --test_output=errors` (`mpi_collective_analyzer_tests` and `mpi_queue_analyzer_tests` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_hpc_core_suite|mpi_collective_analyzer_tests|mpi_queue_analyzer_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_hpc_core_suite mpi_collective_analyzer_tests mpi_queue_analyzer_tests --print-errorlogs`
