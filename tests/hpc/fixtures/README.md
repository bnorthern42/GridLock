# HPC MI Fixture Transcripts (`tests/hpc/fixtures/`)

Recorded GDB/MI and ROCgdb output fixtures used by parser unit tests without launching live debuggers.

## Contents

- `gdb14_libstdcxx_locals.mi`: Sample GDB 14 MI locals output with `libstdc++` pretty-printed values.
- `gfortran_ifx_openmp_stop.mi`: Sample Fortran (`gfortran`/`ifx`) OpenMP stop and frame records.
- `rocgdb_amdgpu_lanes.mi`: Sample ROCgdb AMDGPU SIMD lane stop output.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:coordinator_tests //:test_hpc_core_suite --test_output=errors` (`mi_parser_tests` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(coordinator_tests|test_hpc_core_suite|mi_parser_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir coordinator_tests test_hpc_core_suite mi_parser_tests --print-errorlogs`
