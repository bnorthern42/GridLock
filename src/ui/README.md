# Main Workstation UI (`src/ui/`)

Modular `MainWindow` workstation shell, dual-pane `EditorTabManager` container, pure Qt6 Widgets editor engine, docks, dialogs, views, styling, and input routing.

## Contents

- `EditorTabManager.hpp`, `EditorTabManager.cpp`, `EditorTabManagerTabs.cpp`, `EditorTabManagerSplits.cpp`, `EditorTabManagerActions.cpp`, `EditorTabManagerPlugins.cpp`:
  - Dual-`QTabWidget` source container routing `.csv`/`.tsv` files `>= 256 KB` to `CsvTablePreviewWidget` and files `>= 512 KB` to fast plain-text mode (`EditorTabManager.cpp`), tab queries/closing/saving/navigation/header-source switching (`EditorTabManagerTabs.cpp`), split-pane management (`EditorTabManagerSplits.cpp`), breadcrumbs/tab menus/recovery/jump history (`EditorTabManagerActions.cpp`), and ABI v2.x plugin buffer hooks (`EditorTabManagerPlugins.cpp`).
- Subdirectories:
  - [mainwindow/](mainwindow/README.md): Modular `MainWindow` shell, lazy view registry, toolbar/perspective layout, debugger/build/VCS/plugin coordinators.
  - [editor/](editor/README.md): Custom `EditorViewport`, `TextLayoutCache`, `EditorGutter`, `EditorController`, and Vim/Emacs modal input handlers.
  - [input/](input/README.md): Unified `KeySequenceDispatcher` bridging `KeyBindingManager` / `KeyBindingTrie` and `WhichKeyPopup`.
  - [views/](views/README.md): Primary domain views (`editor/`, `disassembly/`, `memory/`, `mpi/`, `threads/`, and `CodeDiagnosticsPanel`).
  - [docks/](docks/README.md): Right/bottom dock panels (`BuildDiagnostics`, `CallStack`, `Variables`, `Breakpoints`, `ExecutionControl`, `FindInFiles`, `Terminal`, `Symbols`, `Hierarchy`, `References`, `PluginReport`, and [docks/git/](docks/git/README.md)).
  - [dialogs/](dialogs/README.md): Modal/modeless dialogs (`calculator/`, `debugger/`, `graph/`, `memory/`, `plotter/`, `preferences/`, `project/`, `search/`, `tutorial/`, plus refactor preview/extract/picker dialogs).
  - [widgets/](widgets/README.md): Reusable support widgets (`caliper/`, `console/`, `debugger/`, `editor/`, `explorer/`, `mpi/`, `openmp/`, `plugins/`, plus `DetachablePaneHost`, `PaneLayoutController`, `LazyWidgetHost`, `WhichKeyPopup`, `PerfHudOverlay`).
  - [style/](style/README.md): `WorkstationProxyStyle` custom Qt6 widget style.
  - [shaders/](shaders/README.md): Optional shader/color helper definitions.
  - [utils/](utils/README.md): Shared UI utilities (`FileDialogHelper`, `DockPanelIcons`, `FileColorHighlightUi`).

## Architecture

Arrows below show top-level composition from `MainWindow` into editor, view, dock, dialog, and style subsystems.

```mermaid
flowchart TD
  MW["mainwindow/ (MainWindow + LazyRegistry)"] --> ETM["EditorTabManager"]
  ETM --> Views["views/ (SourceCodeView / Disassembly / MemView / ServerRack)"]
  Views --> EdUI["editor/ (EditorViewport / Gutter / Vim / Emacs)"]
  MW --> Docks["docks/ & docks/git/"]
  MW --> Dialogs["dialogs/ (Preferences / Plotter / Search / Project / Debugger)"]
  MW --> Widgets["widgets/ (DetachablePaneHost / Explorer / MPI / OpenMP / Caliper)"]
  MW --> Input["input/ (KeySequenceDispatcher) & style/ & utils/"]
```

## Expected Behavior & Invariants

- **Pure Qt6 Widgets (Zero QML, Zero GPU)**:
  - All workstation UI renders strictly via Qt6 Widgets and `QPainter` (no `QRhiWidget`, no QML).
- **Zero Dead GUI Controls**:
  - Every `QAction`, menu item, and toolbar button has an explicit `QObject::connect(...)` binding.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:ui_docks_and_terminal_tests //:test_git_detachable_panes //:test_mainwindow_chrome_and_lifecycle --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_helpers_and_dialogs_tests|ui_docks_and_terminal_tests|test_git_detachable_panes|test_mainwindow_chrome_and_lifecycle)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_helpers_and_dialogs_tests ui_docks_and_terminal_tests test_git_detachable_panes test_mainwindow_chrome_and_lifecycle --print-errorlogs`
