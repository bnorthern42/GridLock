# Stress & Soak Tests (`tests/stress/`)

Standalone MPI chaos and soak-testing targets for manual stability and scalability validation.

## Contents

- `mpi_chaos_target.cpp`: Multi-rank MPI target injecting variable delays, divergences, and fault scenarios.
- `stress_soak.cpp`: Long-running stress harness for repeated session and inspection cycles.

## Verification

Stress and soak targets are manual developer-only harnesses (never registered in automated CI tests):

- **Bazel:** `bazel build //...` (compile check; stress/soak binaries are manual developer-only targets (`build_by_default: false` in Meson) and are intentionally excluded from automated test suites)
- **CMake (CTest):** `cmake --build build && bash scripts/stress_soak.sh --mode asan --duration 20 --ranks 8 --seed 42`
- **Meson:** `meson compile -C builddir gridlock_stress_soak mpi_chaos_target && bash scripts/stress_soak.sh --mode asan --duration 20 --ranks 8 --seed 42`
