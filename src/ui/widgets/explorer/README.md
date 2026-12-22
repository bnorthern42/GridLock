# Project Explorer, Search & Spack Widgets (`src/ui/widgets/explorer/`)

Workspace navigation, vector file icons, inline editor search, and Spack controller widgets.

## Contents

- `ProjectExplorerWidget.hpp`, `ProjectExplorerWidget.cpp`, `ProjectExplorerActions.cpp`, `ProjectExplorerFiltering.cpp`: Tri-mode explorer dock (`FILES | SYMBOLS | STRINGS`), directory tree, Git status badges, and ELF symbol/string extraction (`ProjectExplorerWidget.cpp`), theme styling, workspace root/CRUD operations, and context menus (`ProjectExplorerActions.cpp`), plus mode switching, background file indexing, and fuzzy filtering (`ProjectExplorerFiltering.cpp`).
- `FileIconProvider.hpp`, `FileIconProvider.cpp`: High-DPI `@2x` theme-aware `QPainter` vector file and folder icon provider.
- `InlineFindBar.hpp`, `InlineFindBar.cpp`: Compact `Ctrl+F` inline search bar attached to `QPlainTextEdit` viewports with `Esc` focus return.
- `SpackManager.hpp`, `SpackManager.cpp`: `QWidget` controller binding `HpcBackend` into Spack/Slurm console views.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:test_file_color_highlight //:ui_docks_and_terminal_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_file_color_highlight|ui_docks_and_terminal_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_file_color_highlight ui_docks_and_terminal_tests --print-errorlogs`
