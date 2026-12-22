# Main Workstation UI (`src/ui/`)

Modular `MainWindow` workstation shell, multi-pane editor tab container, MI console widget, and domain UI subdirectories.

## Contents

- `mainwindow/`:
  - Modular `MainWindow` workstation shell (`MainWindow.hpp`, `MainWindowInternal.hpp`, and 14 domain-focused `MainWindow*.cpp` splits). See `src/ui/mainwindow/README.md`.
- `EditorTabManager.hpp`, `EditorTabManager.cpp`, `EditorTabManagerSplits.cpp`, `EditorTabManagerActions.cpp`, `EditorTabManagerPlugins.cpp`:
  - Split `QTabWidget` source container routing `.csv`/`.tsv` files `>= 256 KB` to `CsvTablePreviewWidget` and files `>= 512 KB` to fast plain-text mode, with split-pane management (`EditorTabManagerSplits.cpp`), breadcrumbs/tab menus/recovery/jump history (`EditorTabManagerActions.cpp`), and plugin hooks (`EditorTabManagerPlugins.cpp`).
- Subdirectories: `mainwindow/`, `dialogs/`, `docks/`, `views/` (`editor/`, `disassembly/`, `memory/`, `mpi/`), `widgets/` (`mpi/`, `console/`, `explorer/`), `shaders/`, `utils/`.

## Expected Behavior & Invariants

- **Translation Unit Line Budget**:
  - Core shell and navigation units (`MainWindow.cpp`, `MainWindowLifecycle.cpp`, `MainWindowNavigation.cpp`, `MainWindowBinaryNav.cpp`) sit strictly `< 500` lines; `MainWindowDocks.cpp` (`652`) is the largest unit in `src/ui/` and all files must stay well below `< 950` lines.
  - Route new slots to the matching domain `MainWindow*.cpp` unit or extract a cohesive helper file rather than growing existing units past `550` lines.
- **Contextual Toolbar Width Budget**:
  - `#MainToolbar` hides/collapses specialized HPC (`ranks <= 1`) and reverse-engineering (outside `Binary`) controls so visible widgets fit comfortably under `1,040 px` (`tests/ui/test_ui_viz_and_ux.cpp`).
- **Zero Dead GUI Controls**:
  - Every `QAction`, menu item, and toolbar button must have an explicit `QObject::connect(...)` binding.
- **Verification**:
  - Run `ninja -C builddir gridlock_ui_tests && QT_QPA_PLATFORM=offscreen ./builddir/gridlock_ui_tests`.

## Maintainer & Agent Notes

- Split Architecture & Build Sync:
  - Check `MainWindowInternal.hpp` before adding shared widget pointers, timers, or helper functions across `MainWindow*.cpp` splits.
  - Register new `.cpp` splits or `Q_OBJECT` headers in both `src_files` / `moc_headers` and `ui_test_src` / `ui_test_moc_headers` in `meson.build`.
- Layering & Performance Guards:
  - Keep protocol parsing and numeric scoring inside `src/core/`; keep `MainWindow*.cpp` focused on Qt coordination and view updates.
  - Preserve large-file routing in `EditorTabManager` (`>= 256 KB` CSV/TSV preview, `>= 512 KB` raw plain text without highlighter or `clangd`).
- Ongoing Maintenance:
  - Update this `README.md` whenever adding, moving, or splitting top-level `src/ui/` modules or subdirectories.
