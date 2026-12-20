# MPI Core Registries & Validators (`src/core/mpi/`)

Shared MPI limits, communicator/datatype registries, collective validation, RMA epoch audits, and deterministic replay state.

## Contents

- `MpiLimits.hpp`: Unified single-host MPI rank cap (`kMaxMpiRanks`) and shared constants.
- `MpiCollectiveValidator.hpp`, `MpiCollectiveValidator.cpp`: Cross-rank validation of collective arguments, signatures, buffer aliasing, ordering, and arrival skew.
- `MpiCommunicatorRegistry.hpp`, `MpiCommunicatorRegistry.cpp`: Maps sub-communicator ranks back to `MPI_COMM_WORLD` and tracks Cartesian topologies.
- `MpiDatatypeRegistry.hpp`, `MpiDatatypeRegistry.cpp`: Tracks derived `MPI_Datatype` layouts and decodes message payload previews.
- `MpiDeterministicReplay.hpp`, `MpiDeterministicReplay.cpp`: Manages local replay records for wildcard receives and non-deterministic waits.
- `MpiRmaTracker.hpp`, `MpiRmaTracker.cpp`: Tracks MPI-3/4 RMA windows, epochs, and persistent/partitioned request audits.
