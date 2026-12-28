# Workstation Dock Widgets (`src/ui/docks/`)

Dockable debugger, build, search, LSP navigation, execution-control, Git, and terminal panels integrated into `MainWindow`'s right and bottom workstation zones.

## Contents

### Debugger, Execution Control & Inspection Docks
- `ExecutionControlDock.hpp`, `ExecutionControlDock.cpp`, `ExecutionControlDockPages.cpp`, `ExecutionControlDockMenus.cpp`, `ExecutionControlDockPresets.cpp`, `ExecutionControlDockCaliperPage.cpp`:
  - Unified Execution Control Center (ECC) dock managing breakpoints/watchpoints/catchpoints/timepoints (`ExecutionControlDock.cpp`), 5-tab event-point properties (`ExecutionControlDockPages.cpp`), Timing Metrics & Hit History tables (`ExecutionControlDockMenus.cpp`), named Groups & Presets (`ExecutionControlDockPresets.cpp`), and the dedicated Caliper Profiler sidebar page (`ExecutionControlDockCaliperPage.cpp`).
- `BreakpointsDockWidget.hpp`, `BreakpointsDockWidget.cpp`:
  - Breakpoints dock pane supporting file:line, address, and symbolic pending function breakpoints.
- `CallStackDockWidget.hpp`, `CallStackDockWidget.cpp`, `CallStackDockModel.cpp`:
  - OS/OpenMP thread selector, 64-frame unwound call stack table, STAT-style merged parallel call-stack trie, communicator filtering, and OpenMP runtime frame collapsing.
- `VariablesDockWidget.hpp`, `VariablesDockWidget.cpp`:
  - Hierarchical local/watch tree wrapping `VariableTreeModel` and `QSortFilterProxyModel` with inline editing, lazy expansion, and plugin variable actions.
- `SymbolsDockWidget.hpp`, `SymbolsDockWidget.cpp`:
  - Right-side inspection widget hosting sortable ELF Symbols and Strings tables.

### Build, Search, LSP, Terminal & Plugin Docks
- `BuildDiagnosticsDockWidget.hpp`, `BuildDiagnosticsDockWidget.cpp`, `BuildDiagnosticsStyling.hpp`, `BuildDiagnosticsStyling.cpp`:
  - Non-blocking argv-only build queue runner (`BuildCommandSpec` chains) mounted in `BottomConsoleTabs` with Build Profile selector, `CompilerDiagnosticParser` table (including diagnostic `[code]` filtering, theme-aware severity icons/tints, and click-to-jump), trust-gated build color env injection, and ANSI-colorized raw build output view.
- `FindInFilesDockWidget.hpp`, `FindInFilesDockWidget.cpp`:
  - Workspace Find & Replace dock (`Ctrl+Shift+F` / `Ctrl+Shift+H`) backed by `WorkspaceReplaceEngine` with glob filters, tri-state match tree, and atomic commits.
- `HierarchyExplorerWidget.hpp`, `HierarchyExplorerWidget.cpp`:
  - Lazy-loading LSP Call Hierarchy and Type Hierarchy explorer (`HierarchyTreeModel`).
- `ReferencesResultsWidget.hpp`, `ReferencesResultsWidget.cpp`:
  - Docked bottom-panel widget displaying LSP `textDocument/references` matches grouped by file with click-to-jump navigation.
- `PluginReportDockWidget.hpp`, `PluginReportDockWidget.cpp`:
  - Host-owned closable `QTabWidget` dock rendering C99 plugin Markdown, key-value table, and JSON tree panels.
- `TerminalDockWidget.hpp`, `TerminalDockWidget.cpp`, `TerminalThemeBridge.cpp`, `TerminalSessionContainer.hpp`, `TerminalSessionContainer.cpp`:
  - Embedded VT100/truecolor PTY terminal emulator wrapping `QTermWidget` (with interactive Qt6 fallback when `HAVE_QTERMWIDGET6 == 0`), theme bridge (`TerminalThemeBridge.cpp`), and multi-tab `TerminalSessionContainer`.

### Subdirectories
- [git/](git/README.md): `GitDockWidget` shell, 8 focused Git workflow tabs (`Changes`, `Graph`, `Branches`, `Stashes`, `Reflog`, `Bisect`, `Worktrees`, `Notes`), `GitDiffHighlighter`, and standalone VCS dialogs.

## Architecture

Arrows below show how `MainWindow` hosts right-rail and bottom-rail docks backed by core coordinators and services.

```mermaid
flowchart TD
  MW["MainWindow & MainWindowLazyRegistry"] --> DebugDocks["ExecutionControl / Breakpoints / CallStack / Variables / Symbols"]
  MW --> BuildDocks["BuildDiagnostics / FindInFiles / References / Hierarchy"]
  MW --> TermDock["TerminalSessionContainer -> TerminalDockWidget"]
  MW --> GitDock["git/ (GitDockWidget & 8 Tabs)"]
  MW --> PlugDock["PluginReportDockWidget"]
  DebugDocks --> Coord["IBackendCoordinator & EventPointRegistry"]
  BuildDocks --> CoreSvc["BuildSystemRegistry / CompilerDiagnosticParser / LspClientRegistry"]
```

## Expected Behavior & Invariants

- **Coordinator Decoupling**:
  - Dock widgets consume `IBackendCoordinator` signals wired via `src/ui/mainwindow/MainWindowDocks.cpp`, `src/ui/mainwindow/MainWindowInspection.cpp`, and `src/ui/mainwindow/MainWindowLazyRegistry.cpp` without concrete backend downcasts.
- **Deterministic PTY Lifecycle**:
  - `TerminalDockWidget` cleanly closes its child PTY shell prior to destruction so offscreen tests never hang on orphaned shell processes.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_docks_and_terminal_tests //:test_execution_control_ui //:test_lsp_find_references //:test_git_dock_ui //:test_git_diff_and_conflicts //:test_git_detachable_panes //:test_ui_bottom_dock_rail --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_docks_and_terminal_tests|test_execution_control_ui|test_lsp_find_references|test_git_dock_ui|test_git_diff_and_conflicts|test_git_detachable_panes|test_ui_bottom_dock_rail)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_docks_and_terminal_tests test_execution_control_ui test_lsp_find_references test_git_dock_ui test_git_diff_and_conflicts test_git_detachable_panes test_ui_bottom_dock_rail --print-errorlogs`
