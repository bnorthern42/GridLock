# PMPI Preload Sidecar (`src/core/hpc/pmpi/`)

C99 `LD_PRELOAD` PMPI interception library capturing MPI message queues, derived datatypes, RMA epochs, and deterministic wildcard replay records over shared memory.

## Contents

- `GridlockPmpiShm.h`: Shared-memory ring buffer layout and versioned event structures shared between the sidecar and GridLock host.
- `GridlockPmpiReplay.h`, `gridlock_pmpi_replay.c`: Record/replay hooks for wildcard receives and non-deterministic test/wait operations.
- `gridlock_pmpi_internal.h`: Internal helpers shared across PMPI translation units.
- `gridlock_pmpi.c`: Core MPI init/finalize, point-to-point, collective, and communicator interception hooks.
- `gridlock_pmpi_types.c`: Derived `MPI_Datatype` construction, commit, and free tracking.
- `gridlock_pmpi_rma.c`: MPI-3/4 one-sided RMA window/epoch and persistent/partitioned request tracking.
