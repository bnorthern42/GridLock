# Hardware Topology Probe (`src/core/hpc/topology/`)

Single-host CPU socket, NUMA node, cache domain, and PCIe locality probing for rank and thread binding audits.

## Contents

- `HardwareTopologyProbe.hpp`, `HardwareTopologyProbe.cpp`: Discovers hardware topology via optional `libhwloc` or Linux `/sys` and `/proc` fallbacks and audits process/thread affinity.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_hardware_topology --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R ^test_hardware_topology$`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_hardware_topology --print-errorlogs`
