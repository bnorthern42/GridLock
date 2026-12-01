# Memory, Profiler & Register Views (`src/ui/views/memory/`)

Live hex/ASCII memory inspection, typed `(StructType*)0x...` overlays, heap/smaps treemap profiling, and CPU register delta tables.

## Contents

- `MemView.hpp`, `MemView.cpp`, `MemViewRender.cpp`: Segmented hex dump and library memory map view, cross-rank diffing, CSV/`.bin` export, and HTML/text hex rendering.
- `MemoryProfilerWidget.hpp`, `MemoryProfilerWidget.cpp`, `MemoryProfilerChart.cpp`: `/proc/<pid>/smaps` + `LD_PRELOAD` heap-caller treemap profiler and sortable breakdown table.
- `RegisterView.hpp`, `RegisterView.cpp`: Per-rank/per-thread GP and SIMD register table with value-delta highlighting.
