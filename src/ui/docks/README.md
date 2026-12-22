# Workstation Dock Widgets (`src/ui/docks/`)

Dockable debugger and terminal panels integrated into `MainWindow`'s right and bottom workstation zones.

## Contents

- `BuildDiagnosticsDockWidget.hpp`, `BuildDiagnosticsDockWidget.cpp`:
  - Non-blocking `QProcess` build runner (`#BuildDiagnosticsDock`) mounted natively in `BottomConsoleTabs` (`Build` / `Build (N)` live diagnostic count badge) and used as the single destination for all project builds, rebuilds, cleans, reconfigures, single-file MPI compiles, and pre-run builds.
  - Features a Build Profile selector (`#buildProfileCombo`), `Build`/`Rebuild`/`Reconfigure`/`Clean`/`Cancel` actions, severity/text diagnostic filtering (`#buildFilterErrorsBtn`, `#buildFilterWarningsBtn`, `#buildFilterAllBtn`, `#buildFilterEdit`), and a dynamic side-by-side `QSplitter(Qt::Horizontal)` (`#buildContentSplitter`) separating the click-to-jump diagnostic table (`#buildDiagnosticsTable`, left) and streaming monospace raw build output (`#buildRawLogView`, right, toggleable via `#buildToggleRawLogBtn`) with preserved manual splitter resizing.
- `CallStackDockWidget.hpp`, `CallStackDockWidget.cpp`, `CallStackDockModel.cpp`:
  - Combines an OS/OpenMP thread selector (`threadSelectorCombo`) with a 64-frame unwound call stack table (`callStackTable`), STAT-style merged parallel call-stack trie (`mergedCallStackTree`), and **Plugin Actions** context menus (`GRIDLOCK_SURFACE_CALL_STACK`). `CallStackDockWidget.cpp` owns UI setup, theme styling, and responsive header/column layout; `CallStackDockModel.cpp` owns thread/frame population, row interaction, communicator filtering, OpenMP runtime frame collapsing, and merged tree rendering.
  - Clicking any caller frame or switching active threads synchronizes `SourceCodeView`, `DisassemblyView`, `VariablesDockWidget`, and `RegisterView`.
- `FindInFilesDockWidget.hpp`, `FindInFilesDockWidget.cpp`:
  - Workspace Find & Replace tab (`#FindInFilesDock`, `Ctrl+Shift+F` / `Ctrl+Shift+H`) mounted natively inside `BottomConsoleTabs` and backed by `WorkspaceReplaceEngine`, featuring `Aa` / `W` / `.*` toggles, include/exclude file globs, tri-state file/match checkboxes, click-to-jump navigation, `EditorTabManager::syncFilesFromDisk()` synchronization, and direct handoff from Search Everywhere (`CommandPaletteDialog` `Text` mode via `#paletteOpenInFindDockBtn`, `Ctrl+Shift+H`, or `Alt+Return`).
- `PluginReportDockWidget.hpp` (`96` lines), `PluginReportDockWidget.cpp`:
  - Host-owned closable `QTabWidget` dock (`PluginReportDock`) rendering C99 plugin report panels in `MARKDOWN` (`QTextBrowser`), `KEY_VALUE_TABLE` (`QTableWidget`), and `JSON_TREE` (`QTreeWidget`) formats.
- `VariablesDockWidget.hpp` (`170` lines), `VariablesDockWidget.cpp`:
  - Hierarchical local/watch tree wrapping `VariableTreeModel` and `QSortFilterProxyModel`, exposing **Plugin Actions** context menus for both `register_variable_action` and `GRIDLOCK_SURFACE_VARIABLES`.
  - Supports MPI rank switching, substring filtering, inline value editing, and lazy struct/pointer child expansion.
- `TerminalDockWidget.hpp`, `TerminalDockWidget.cpp`:
  - Embedded VT100/truecolor PTY terminal emulator wrapping `QTermWidget` (with built-in Qt6 fallback).
  - Manages shell startup/teardown, monospace font sizing, and color-scheme updates.
  - Implements `sendCommand()` automation, scrollback buffers, compact `QMenu#terminalContextMenu` (`Copy`, `Paste`, `Select All`, `Clear Terminal` with clean newline prompt redraw), and clipboard `Ctrl+Shift+C` / `Ctrl+Shift+V` shortcuts.
- `TerminalSessionContainer.hpp`, `TerminalSessionContainer.cpp`:
  - Multi-tab terminal dock container (`#terminalTabWidget`, `#terminalNewTabBtn`) managing independent concurrent `TerminalDockWidget` PTY sessions with tab creation, switching, double-click/context-menu renaming, safe tab closing/PTY reaping, workspace working-directory inheritance, and `ThemeManager` palette propagation.

## Expected Behavior & Invariants

- **Valid Frame Context Switching**:
  - `CallStackDockWidget` validates frame rows and instruction addresses before emitting frame/thread change signals so views never jump to unmapped `0x0` locations.
- **Deterministic PTY Lifecycle & Teardown**:
  - `TerminalDockWidget` cleanly closes its child PTY shell prior to widget destruction so offscreen tests and app shutdown never hang on orphaned shell processes.
- **Clipboard & Compact Context Menu Reliability**:
  - `Ctrl+Shift+C` and `Ctrl+Shift+V` intercept key events cleanly and interact directly with `QGuiApplication::clipboard()` without shell escape swallowing (`tests/ui/test_ui_aux.cpp`).
  - `clearTerminal()` clears scrollback/output, writes `\n` (never `\x0c`) when the PTY shell is active so `zsh`/`bash` prints a fresh prompt without triggering Zsh `Ctrl+L` variable-expansion widgets, and retains keyboard focus (`tests/ui/test_ui_aux.cpp`).
  - `enforceMonospaceOnChildren()` and `eventFilter()` skip `QMenu` and `isWindow()` popups so `#terminalContextMenu` preserves its compact `Qt::Popup` `sizeHint()` and renders `Copy`, `Paste`, `Select All`, and `Clear Terminal` with legible disabled contrast (`tests/ui/test_ui_viz_and_ux.cpp`).

## Maintainer & Agent Notes

- Coordinator Decoupling:
  - Keep GDB/MI and DAP parsing out of dock widgets; wire docks to `IBackendCoordinator` signals cleanly inside `MainWindowDocks.cpp` and `MainWindowInspection.cpp`.
- Terminal PTY & Clipboard Testing:
  - Test both keyboard clipboard shortcuts (`Ctrl+Shift+C`/`Ctrl+Shift+V`) and non-blocking PTY shutdown under `QT_QPA_PLATFORM=offscreen` whenever modifying `TerminalDockWidget`.
  - Guard optional `QTermWidget` feature flags cleanly so builds remain portable across supported Linux toolchains.
- Visual Metrics & File Ceiling:
  - Preserve `ThemeManager` font and dock-header palette propagation across every dock panel.
  - Keep all frame and variable selections bounds-checked against active coordinator lists.
  - Maintain strict `< 950` lines per file and keep Google C++ conventions (`#pragma once`, `override`, `m_camelCase`).
  - Update `meson.build` and this `README.md` whenever adding or splitting dock panels.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_docks_and_terminal_tests //:test_git_dock_ui //:test_git_diff_and_conflicts //:test_git_detachable_panes --test_output=errors` (`test_ui_bottom_dock_rail` and `ui_tests_part1`..`4` are also registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_docks_and_terminal_tests|test_git_dock_ui|test_git_diff_and_conflicts|test_git_detachable_panes|test_ui_bottom_dock_rail)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_docks_and_terminal_tests test_git_dock_ui test_git_diff_and_conflicts test_git_detachable_panes test_ui_bottom_dock_rail --print-errorlogs`
