# Stress & Soak Tests (`tests/stress/`)

Standalone MPI chaos and soak-testing targets for manual stability and scalability validation.

## Contents

- `mpi_chaos_target.cpp`: Multi-rank MPI target injecting variable delays, divergences, and fault scenarios.
- `stress_soak.cpp`: Long-running stress harness for repeated session and inspection cycles.
