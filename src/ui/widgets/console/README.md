# Debugger & HPC Console Widgets (`src/ui/widgets/console/`)

Interactive GDB/MI and HPC/package manager console widgets.

## Contents

- `GdbConsoleWidget.hpp`, `GdbConsoleWidget.cpp`: 60 FPS coalesced multi-rank GDB/MI console with readline history, `Ctrl+R`, Tab completion, and rank filter bar (`tests/hpc/test_mi_parser.cpp`).
- `HpcConsoleWidget.hpp`, `HpcConsoleWidget.cpp`, `HpcConsoleFormatting.cpp`: Multi-distro package and HPC console (`spack`, `pacman`, `dnf`, `apt`, `zypper`) with Slurm/SSH remote probing and rich-text output formatting.
