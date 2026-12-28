# MainWindow Shell (`src/ui/mainwindow/`)

Modular `MainWindow` workstation shell split by domain concern, sharing internal state structs, forward declarations, and collaborator interfaces across focused translation units.

## Contents

### Core Shell, State, Chrome & Collaborators
- `MainWindow.hpp`, `MainWindowFwd.hpp`, `MainWindowTypes.hpp`, `MainWindowState.hpp`, `MainWindowInternal.hpp`, `MainWindowChromeStyles.hpp`:
  - Public `MainWindow` interface, canonical forward declarations (`MainWindowFwd.hpp`), standalone enums/value types (`MainWindowTypes.hpp`), private grouped state structs (`MainWindowState.hpp`), cross-TU helpers (`MainWindowInternal.hpp`), and `ThemeManager`-backed QSS builders (`MainWindowChromeStyles.hpp`).
- `MainWindow.cpp`, `MainWindowActions.cpp`, `MainWindowLifecycle.cpp`, `MainWindowSessionRestore.cpp`:
  - Core shell construction and menu bar setup (`MainWindow.cpp`), diagnostic trace export, IPC cleanup, and shortcut hook binding (`MainWindowActions.cpp`), coordinator binding, teardown, and telemetry (`MainWindowLifecycle.cpp`), plus screen-bounds clamping, global event filtering, and test-reuse reset (`MainWindowSessionRestore.cpp`).
- `MainWindowZenController.hpp`, `MainWindowZenController.cpp`:
  - Non-`QObject` collaborator managing Suckless ZEN Editing Mode layout snapshotting and restoration.

### Lazy Materialization, Workspace Docks, Menus & Perspectives
- `MainWindowLazyRegistry.hpp`, `MainWindowLazyRegistry.cpp`, `MainWindowLazyViews.cpp`, `MainWindowLazyBinaryViews.cpp`:
  - Unified `MainWindowLazyRegistry` orchestrating on-demand materialization and one-shot signal/state hydration for inactive docks and bottom tabs (`materializeAndBindBottomTab()`), HPC/console factories (`MainWindowLazyViews.cpp`), and binary/disassembly/register/symbol/hierarchy factories (`MainWindowLazyBinaryViews.cpp`).
- `DockOwnershipGuard.hpp`, `DockOwnershipGuard.cpp`:
  - Enforces originating `QMainWindow` ownership on floating `QDockWidget`s and detached popouts across multiple open windows, rejects foreign cross-window dock adoption asynchronously (avoiding re-entrant layout crashes), tags floating titles with `[project]` when multiple windows are open, and closes owned popouts cleanly on window close.
- `MainWindowWorkspace.cpp`, `MainWindowDocks.cpp`, `MainWindowBottomTabs.cpp`, `MainWindowDockHeaders.cpp`, `MainWindowDocksPanelsMenu.cpp`, `MainWindowPanelVisibility.cpp`:
  - Four-zone docking choreography (`MainWindowWorkspace.cpp`), right-sidebar dock stack (`MainWindowDocks.cpp`), detachable bottom-tab host coordination (`MainWindowBottomTabs.cpp`), custom collapsible dock headers (`MainWindowDockHeaders.cpp`), 3-column `View -> Docks & Panels` grid menu (`MainWindowDocksPanelsMenu.cpp`), and active-group bottom-tab/panel visibility (`MainWindowPanelVisibility.cpp`).
- `DisasmHeaderFormatter.hpp`, `MainWindowPerspectives.cpp`, `MainWindowPerspectiveLayout.cpp`, `MainWindowToolbar.cpp`, `MainWindowToolbarLayout.cpp`, `MainWindowViewMenu.cpp`, `MainWindowWindowMenus.cpp`, `MainWindowVcsMenu.cpp`:
  - Pure status-bar disassembly/execution telemetry header formatting (`DisasmHeaderFormatter.hpp`), Code/Debug/Binary perspectives and theme propagation (`MainWindowPerspectives.cpp`, `MainWindowPerspectiveLayout.cpp`), `#MainToolbar` construction and dynamic layout rebuilding (`MainWindowToolbar.cpp`, `MainWindowToolbarLayout.cpp`), View/Refactor/Window menus (`MainWindowViewMenu.cpp`, `MainWindowWindowMenus.cpp`), and top-level VCS dropdown menu (`MainWindowVcsMenu.cpp`).

### Navigation, Build, Debugger, Inspection & Sessions
- `MainWindowNavigation.cpp`, `MainWindowSessions.cpp`, `MainWindowBinaryNav.cpp`, `MainWindowAddressNavBar.cpp`, `MainWindowStatusAndConsole.cpp`:
  - File I/O and dialog launchers (`MainWindowNavigation.cpp`), TOML session persistence and CLI `--attach`/`--remote`/`--core` workflows (`MainWindowSessions.cpp`), binary seek/CFG/patch navigation (`MainWindowBinaryNav.cpp`), `AddressSpaceNavBar` ribbon (`MainWindowAddressNavBar.cpp`), and status bar, editor+binary back/forward history, bottom tool rail, and Program Output console (`MainWindowStatusAndConsole.cpp`).
- `MainWindowBuild.cpp`, `MainWindowBuildLauncher.hpp`, `MainWindowBuildLauncher.cpp`, `MainWindowLaunch.cpp`:
  - Workspace target discovery and attach flows (`MainWindowBuild.cpp`), shell-free argv `BuildCommandSpec` build/clean/rebuild/reconfigure collaborator (`MainWindowBuildLauncher.{hpp,cpp}`), and named Launch Configuration selector and non-debugger execution (`MainWindowLaunch.cpp`).
- `MainWindowExecution.cpp`, `MainWindowDebugger.cpp`, `MainWindowRankSync.cpp`, `MainWindowEventPoints.cpp`, `MainWindowInspection.cpp`, `MainWindowCohesion.cpp`:
  - Execution scope and stepping (`MainWindowExecution.cpp`), statement-to-instruction mapping and debug lifecycle (`MainWindowDebugger.cpp`), live MPI rank focus and breakpoint sync (`MainWindowRankSync.cpp`), Breakpoints/ECC/ActionPipeline sync (`MainWindowEventPoints.cpp`), cross-view inspection pivots (`MainWindowInspection.cpp`), and F1 documentation lookup / cohesion utilities (`MainWindowCohesion.cpp`).

### Plugin Bridge & Offscreen Documentation Capture
- `MainWindowPlugins.cpp`, `MainWindowPluginLifecycle.cpp`, `MainWindowPluginMenuBuilder.cpp`, `MainWindowPluginSurfaces.cpp`, `MainWindowPluginPanels.cpp`:
  - Native plugin subsystem initialization, session/theme/MCP notifications, dynamic plugin menus, and ABI v2.x declarative panels, popups, status segments, and prompts.
- `MainWindowDocCapture.cpp`, `MainWindowDocCaptureDialogs.hpp`, `MainWindowDocCaptureHelpers.hpp`, `MainWindowDocCapturePrefs.hpp`, `MainWindowDocCaptureV17.hpp`:
  - Offscreen 2x HiDPI Light & Dark documentation screenshot capture helpers (`GRIDLOCK_UPDATE_SCREENSHOTS=1`).

## Architecture

Arrows below show how `MainWindow` delegates domain responsibilities to focused collaborators and lazy view factories.

```mermaid
flowchart TD
  MW["MainWindow (MainWindowState)"] --> Lazy["MainWindowLazyRegistry (LazyViews & LazyBinaryViews)"]
  MW --> Build["MainWindowBuildLauncher & MainWindowLaunch"]
  MW --> Dbg["MainWindowExecution / Debugger / RankSync / EventPoints"]
  MW --> Chrome["MainWindowToolbar / Perspectives / BottomTabs / ZenController"]
  MW --> Plug["MainWindowPlugins / PluginLifecycle / PluginSurfaces / PluginPanels"]
  MW --> Nav["MainWindowNavigation / BinaryNav / Sessions / VcsMenu"]
  Dbg --> IBC["IBackendCoordinator (Zero Concrete Downcasts)"]
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:ui_docks_and_terminal_tests //:test_lazy_view_binding_contracts //:test_ui_lazy_startup //:test_mainwindow_chrome_and_lifecycle --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(test_mainwindow_chrome_and_lifecycle|test_lazy_view_binding_contracts|test_ui_lazy_startup)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir test_mainwindow_chrome_and_lifecycle test_lazy_view_binding_contracts test_ui_lazy_startup --print-errorlogs`
