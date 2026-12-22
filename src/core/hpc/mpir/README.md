# MPIR Message Queue Adapter (`src/core/hpc/mpir/`)

Adapter layer for inspecting MPI message queues through the standard MPIR DLL interface.

## Contents

- `mpi_interface.h`: C interface definitions for `libmpidebug`/MPIR message queue inspection.
- `MpirMessageQueueAdapter.hpp`, `MpirMessageQueueAdapter.cpp`: Bridges GridLock rank inspection queries to MPIR queue tables.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `bazel build //...` (compile check; `test_register_simd_and_mpir` is registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_register_simd_and_mpir$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_register_simd_and_mpir --print-errorlogs`
