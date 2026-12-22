# Application Source (`src/`)

Main GridLock C++23 / Qt6 Widgets source tree, entry point, and shared rank state definitions.

## Top-Level Files

- `main.cpp`: CLI parsing, headless mode dispatch (batch, MCP stdio, verify-plugin), and GUI application startup.
- `GridLockApp.hpp`, `GridLockApp.cpp`: `QApplication` bootstrap, platform setup, and top-level startup coordination.
- `RankState.hpp`: Shared per-rank debugger execution state structures.

## Subdirectories

- `automation/`: Scripted automation runner and test generation helpers.
- `cli/`: Headless batch runner, Lua batch scripting, and SARIF/JUnit/JSON report export.
- `core/`: Non-UI debugging backends, MPI/OpenMP analyzers, configuration, LSP, MCP, and plugin infrastructure.
- `services/`: Background editor services (formatting, tree-sitter, inline rank lens, memory-mapped file loading).
- `ui/`: Pure Qt6 Widgets views, docks, dialogs, custom editor viewport, and main window shell.

## Verification

Run the full headless test suite using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //... --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir --print-errorlogs`
