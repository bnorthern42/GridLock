# Hardware Topology Probe (`src/core/hpc/topology/`)

Single-host CPU socket, NUMA node, cache domain, and PCIe locality probing for rank and thread binding audits.

## Contents

- `HardwareTopologyProbe.hpp`, `HardwareTopologyProbe.cpp`: Discovers hardware topology via optional `libhwloc` or Linux `/sys` and `/proc` fallbacks and audits process/thread affinity.
