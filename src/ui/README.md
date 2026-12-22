# Main Workstation UI (`src/ui/`)

Modular `MainWindow` workstation shell, multi-pane editor tab container, MI console widget, and domain UI subdirectories.

## Contents

- `mainwindow/`:
  - Modular `MainWindow` workstation shell (`MainWindow.hpp`, `MainWindowInternal.hpp`, and 14 domain-focused `MainWindow*.cpp` splits). See `src/ui/mainwindow/README.md`.
- `EditorTabManager.hpp`, `EditorTabManager.cpp`, `EditorTabManagerTabs.cpp`, `EditorTabManagerSplits.cpp`, `EditorTabManagerActions.cpp`, `EditorTabManagerPlugins.cpp`:
  - Split `QTabWidget` source container routing `.csv`/`.tsv` files `>= 256 KB` to `CsvTablePreviewWidget` and files `>= 512 KB` to fast plain-text mode (`EditorTabManager.cpp`), tab queries, closing, saving, navigation, header/source switching, and inline value sync (`EditorTabManagerTabs.cpp`), split-pane management (`EditorTabManagerSplits.cpp`), breadcrumbs/tab menus/recovery/jump history (`EditorTabManagerActions.cpp`), and plugin hooks (`EditorTabManagerPlugins.cpp`).
- Subdirectories: `mainwindow/`, `dialogs/`, `docks/`, `views/` (`editor/`, `disassembly/`, `memory/`, `mpi/`), `widgets/` (`mpi/`, `console/`, `explorer/`), `shaders/`, `utils/`.

## Expected Behavior & Invariants

- **Translation Unit Line Budget**:
  - Core shell and navigation units (`MainWindow.cpp`, `MainWindowLifecycle.cpp`, `MainWindowNavigation.cpp`, `MainWindowBinaryNav.cpp`) sit strictly `< 500` lines; `MainWindowDocks.cpp` (`652`) is the largest unit in `src/ui/` and all files must stay well below `< 950` lines.
  - Route new slots to the matching domain `MainWindow*.cpp` unit or extract a cohesive helper file rather than growing existing units past `550` lines.
- **Contextual Toolbar Width Budget**:
  - `#MainToolbar` hides/collapses specialized HPC (`ranks <= 1`) and reverse-engineering (outside `Binary`) controls so visible widgets fit comfortably under `1,040 px` (`tests/ui/test_ui_viz_and_ux.cpp`).
- **Zero Dead GUI Controls**:
  - Every `QAction`, menu item, and toolbar button must have an explicit `QObject::connect(...)` binding.

## Maintainer & Agent Notes

- Split Architecture & Build Sync:
  - Check `MainWindowInternal.hpp` before adding shared widget pointers, timers, or helper functions across `MainWindow*.cpp` splits.
  - Register new `.cpp` splits or `Q_OBJECT` headers in both `src_files` / `moc_headers` and `ui_test_src` / `ui_test_moc_headers` in `meson.build`.
- Layering & Performance Guards:
  - Keep protocol parsing and numeric scoring inside `src/core/`; keep `MainWindow*.cpp` focused on Qt coordination and view updates.
  - Preserve large-file routing in `EditorTabManager` (`>= 256 KB` CSV/TSV preview, `>= 512 KB` raw plain text without highlighter or `clangd`).
- Ongoing Maintenance:
  - Update this `README.md` whenever adding, moving, or splitting top-level `src/ui/` modules or subdirectories.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:ui_docks_and_terminal_tests //:test_git_detachable_panes --test_output=errors` (`ui_tests_part1`..`4` and `test_mainwindow_chrome_and_lifecycle` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4|ui_helpers_and_dialogs_tests|ui_docks_and_terminal_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 ui_helpers_and_dialogs_tests ui_docks_and_terminal_tests --print-errorlogs`
