# Debugger & HPC Console Widgets (`src/ui/widgets/console/`)

Interactive GDB/MI and HPC/package manager console widgets.

## Contents

- `GdbConsoleWidget.hpp`, `GdbConsoleWidget.cpp`, `GdbOutputColorizer.hpp`, `GdbOutputColorizer.cpp`: 60 FPS coalesced multi-rank GDB/MI console with linear-time ANSI + semantic theme-aware output colorization, readline history, `Ctrl+R`, Tab completion, and rank filter bar (`tests/hpc/test_mi_parser.cpp`, `tests/ui/test_output_colorization.cpp`).
- `HpcConsoleWidget.hpp`, `HpcConsoleWidget.cpp`, `HpcConsoleFormatting.cpp`: Multi-distro package and HPC console (`spack`, `pacman`, `dnf`, `apt`, `zypper`) with Slurm/SSH remote probing and rich-text output formatting.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_docks_and_terminal_tests --test_output=errors` (`ui_tests_part1`..`4` are also registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_docks_and_terminal_tests|ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_docks_and_terminal_tests ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 --print-errorlogs`
