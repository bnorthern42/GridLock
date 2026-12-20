# MPIR Message Queue Adapter (`src/core/hpc/mpir/`)

Adapter layer for inspecting MPI message queues through the standard MPIR DLL interface.

## Contents

- `mpi_interface.h`: C interface definitions for `libmpidebug`/MPIR message queue inspection.
- `MpirMessageQueueAdapter.hpp`, `MpirMessageQueueAdapter.cpp`: Bridges GridLock rank inspection queries to MPIR queue tables.
