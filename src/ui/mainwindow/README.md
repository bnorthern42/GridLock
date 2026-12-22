# MainWindow Shell (`src/ui/mainwindow/`)

Modular `MainWindow` workstation shell split by domain concern, sharing internal declarations via `MainWindowInternal.hpp`.

## Contents

- `MainWindow.hpp`, `MainWindowInternal.hpp`, `MainWindow.cpp`:
  - Core `QMainWindow` shell construction, menu bar setup, window controls, sanitized MI trace export, and stale HPC shared memory cleanup.
- `MainWindowLifecycle.cpp`:
  - Backend coordinator binding (`setCoordinator`), status telemetry, session/geometry save on `closeEvent()`, teardown, and global `eventFilter()`.
- `MainWindowNavigation.cpp`, `MainWindowSessions.cpp`, `MainWindowBinaryNav.cpp`, `MainWindowAddressNavBar.cpp`:
  - Source file I/O, dialog/search launchers, workspace snapshot capture, and tutorial launches (`MainWindowNavigation.cpp`), TOML session persistence, periodic auto-save, recent sessions, named snapshots, and CLI automation options (`MainWindowSessions.cpp`), address seek/history routing, CFG/decompiler sync, binary patches, and `F12` symbol jumps (`MainWindowBinaryNav.cpp`), plus the interactive `AddressSpaceNavBar` ribbon widget (`MainWindowAddressNavBar.cpp`).
- `MainWindowWorkspace.cpp`, `MainWindowDocks.cpp`, `MainWindowStatusAndConsole.cpp`, `MainWindowDockHeaders.cpp`, `MainWindowEventPoints.cpp`, `MainWindowDocksPanelsMenu.cpp`, `MainWindowPanelVisibility.cpp`, `MainWindowPerspectives.cpp`:
  - Dock/splitter layout choreography, float/redock behavior, status bar telemetry, bottom tool rail routing, Program Output console, custom collapsible dock headers and tab-bar context menus (`MainWindowDockHeaders.cpp`), Breakpoints Dock, Execution Control Center, and EventPoint/Timepoint registry sync (`MainWindowEventPoints.cpp`), `View -> Docks & Panels` grid menu registration (`MainWindowDocksPanelsMenu.cpp`), panel/bottom-tab visibility, layout persistence, and Zen Mode snapshot/restore (`MainWindowPanelVisibility.cpp`), Code/Debug/Binary perspectives, typography scaling, and theme propagation.
- `MainWindowLazyViews.cpp`, `MainWindowLazyBinaryViews.cpp`:
  - On-demand lazy view materialization plumbing, accessors, and HPC/console view factories (`MainWindowLazyViews.cpp`) alongside binary, disassembly, register, symbol, and hierarchy view factories (`MainWindowLazyBinaryViews.cpp`).
- `MainWindowToolbar.cpp`, `MainWindowToolbarLayout.cpp`, `MainWindowViewMenu.cpp`, `MainWindowExecution.cpp`, `MainWindowRankSync.cpp`, `MainWindowDebugger.cpp`:
  - `#MainToolbar` creation, HiDPI vector toolbar icons, Launch Options popover, dynamic toolbar layout rebuilding and metric sizing (`MainWindowToolbarLayout.cpp`), View-menu toolbar/split/dock registration and Vim/Emacs mode status sync (`MainWindowViewMenu.cpp`), launch validation, execution scope, and stepping workflows (`MainWindowExecution.cpp`), live rank state dispatch, master rank-focus sync, per-rank breakpoint metadata, and teardown (`MainWindowRankSync.cpp`), and debugger session control.
- `MainWindowBuild.cpp`, `MainWindowInspection.cpp`, `MainWindowCohesion.cpp`, `MainWindowPlugins.cpp`, `MainWindowPluginLifecycle.cpp`, `MainWindowPluginMenuBuilder.cpp`, `MainWindowPluginSurfaces.cpp`, `MainWindowPluginPanels.cpp`:
  - Pre-flight builds, process attach flows, inspection pivots, ELF loading, cohesion audits, native C99 plugin UI bridge wiring (`MainWindowPlugins.cpp`), restart banner, session notifications, Tools -> Plugins menu rebuild, and MCP SSE server lifecycle (`MainWindowPluginLifecycle.cpp`), plus declarative plugin menus, surface lifecycle/host sinks (`MainWindowPluginSurfaces.cpp`), and declarative panel/popup/prompt widget builders (`MainWindowPluginPanels.cpp`).

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:ui_docks_and_terminal_tests //:test_git_detachable_panes --test_output=errors` (`test_mainwindow_chrome_and_lifecycle` and `ui_tests_part1`..`4` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_mainwindow_chrome_and_lifecycle|ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_mainwindow_chrome_and_lifecycle ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 --print-errorlogs`
