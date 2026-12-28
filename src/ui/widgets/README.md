# Workstation Support Widgets (`src/ui/widgets/`)

Reusable docked, detachable, lazy-host, documentation, overlay, and domain-grouped Qt6 Widgets (`caliper/`, `console/`, `debugger/`, `editor/`, `explorer/`, `mpi/`, `openmp/`, `plugins/`).

## Contents

### Detachable Pane, Lazy Host & Overlay Infrastructure
- `IDetachablePane.hpp`, `DetachablePaneHost.hpp`, `DetachablePaneHost.cpp`, `DetachablePaneHostChrome.cpp`:
  - Composition-based detachable pane contract and host (`Pop Out` / `Redock`, dock-area movement, floating window geometry persistence, and chrome button/menu builders).
- `PaneLayoutController.hpp`, `PaneLayoutController.cpp`:
  - Central registry and `Q_INVOKABLE` bridge coordinating detachable GridLock panes and Lua `gl.layout.*` queries/moves.
- `LazyWidgetHost.hpp`:
  - On-demand materialization wrappers (`LazyWidgetHost`) for inactive bottom tabs and hidden docks.
- `DocksAndPanelsGridWidget.hpp`, `DocksAndPanelsGridWidget.cpp`:
  - Multi-column checkable icon-button grid hosted inside `View -> Docks & Panels` via `QWidgetAction`.
- `EmptyStateItemView.hpp`:
  - Header-only `QAbstractItemView` wrapper painting centered muted empty-state guidance.
- `WhichKeyPopup.hpp`, `WhichKeyPopup.cpp` (with `WhatKeyPopup.hpp` compatibility alias):
  - Non-activating theme-aware multi-column Which-Key overlay anchored inside `MainWindow`, rendering sequence badges, breadcrumbs, category indicators, and optional action descriptions straight from `WhichKeyPreferences`.
- `PerfHudOverlay.hpp`, `PerfHudOverlay.cpp`:
  - Developer frame-time and render-stats overlay HUD widget.

### Inspection, Profiling & Offline Reference Widgets
- `ExpressionEvaluatorWidget.hpp`, `ExpressionEvaluatorWidget.cpp`:
  - Interactive C/C++ expression evaluator console across active cluster ranks.
- `OpenMpInspectorWidget.hpp`, `OpenMpInspectorWidget.cpp`:
  - Interactive OpenMP logical region, nested team, task lineage, barrier, multi-scope ICV, and CPU/NUMA inspector panel.
- `CaliperReportWidget.hpp`, `CaliperReportWidget.cpp`:
  - Asynchronous `cali-query` report viewer widget styled via `ThemeManager`.
- `ReferenceManualWidget.hpp`, `ReferenceManualWidget.cpp`, `DocsetViewerWidget.cpp`, `ManPageViewerWidget.cpp`, `HtmlDocBrowser.hpp`, `HtmlDocBrowser.cpp`:
  - Embedded offline reference manual (`F1`), Dash/Zeal docset viewer, Unix `man -Thtml` viewer, and native `QTextBrowser` HTML documentation reader.

### Domain Subdirectories
- [caliper/](caliper/README.md): Caliper timeline, flamegraph, and trace visualization widgets.
- [console/](console/README.md): `HpcConsoleWidget`, `HpcConsoleFormatting`, and `GdbConsoleWidget`.
- [debugger/](debugger/README.md): Debugger-specific compact toolbar/control widgets.
- [editor/](editor/README.md): `VimExCommandBar` floating command-line bar.
- [explorer/](explorer/README.md): `ProjectExplorerWidget`, `ProjectLanguageDetector`, `FileIconProvider`, `InlineFindBar`, and `SpackManager`.
- [mpi/](mpi/README.md): `DifferentialGrid`, `MpiDiagnosticsWidget`, `MpiNetworkLogWidget`, `CollectiveAlignmentWidget`, `MpiMessageQueueWidget`, and `MpiRmaAuditWidget`.
- [openmp/](openmp/README.md): OpenMP sub-widgets (thread/task/affinity visualizers).
- [plugins/](plugins/README.md): Opt-in `PluginPlaygroundSidebarWidget`.

## Architecture

Arrows below show how `MainWindow` mounts lazy/detachable panes and routes layout queries through `PaneLayoutController`.

```mermaid
flowchart LR
  MW["MainWindow"] --> PLC["PaneLayoutController"]
  PLC --> DPH["DetachablePaneHost (IDetachablePane)"]
  DPH --> Lazy["LazyWidgetHost"]
  Lazy --> Panels["Explorer / MPI / OpenMP / Caliper / Console / ReferenceManual"]
  MW --> Overlays["WhichKeyPopup / PerfHudOverlay / DocksAndPanelsGridWidget"]
```

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:caliper_report_tests //:html_doc_browser_tests //:ui_helpers_and_dialogs_tests //:perf_hud_tests //:mi_parser_tests --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(caliper_report_tests|html_doc_browser_tests|ui_helpers_and_dialogs_tests|mi_parser_tests|perf_hud_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir caliper_report_tests html_doc_browser_tests ui_helpers_and_dialogs_tests mi_parser_tests perf_hud_tests --print-errorlogs`
