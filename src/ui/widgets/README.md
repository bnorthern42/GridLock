# Workstation Support Widgets (`src/ui/widgets/`)

Reusable docked and overlay widgets organized by feature domain (`mpi/`, `console/`, `explorer/`) alongside standalone utility widgets.

## Subdirectories & Contents

- `mpi/`:
  - `DifferentialGrid.{hpp,cpp}`, `MpiDiagnosticsWidget.{hpp,cpp}`, and `MpiNetworkLogWidget.{hpp,cpp}`.
- `console/`:
  - `HpcConsoleWidget.{hpp,cpp}`, `HpcConsoleFormatting.cpp`, and `GdbConsoleWidget.{hpp,cpp}`.
- `explorer/`:
  - `ProjectExplorerWidget.{hpp,cpp}`, `ProjectExplorerActions.cpp`, `FileIconProvider.{hpp,cpp}`, `InlineFindBar.{hpp,cpp}`, and `SpackManager.{hpp,cpp}`.
- Standalone widgets:
  - `ExpressionEvaluatorWidget.{hpp,cpp}`: Interactive C/C++ expression evaluator across active cluster ranks.
  - `OpenMpInspectorWidget.{hpp,cpp}`: OpenMP logical region, task lineage, and barrier wait-state inspector backed by `libompd`.
  - `ReferenceManualWidget.{hpp,cpp}`, `DocsetViewerWidget.cpp`, `ManPageViewerWidget.cpp`: Embedded `DocsetViewerWidget`, `ManPageViewerWidget`, and `F1` reference browser.

## Expected Behavior & Invariants

- **Translation Unit Line Budget**:
  - Keep all widget headers and sources strictly `< 800` lines (`agent.md`).
- **Uniform Header Chrome**:
  - Custom header strips (`MpiNetworkLogWidget`, `DifferentialGrid`, `ProjectExplorerWidget`) synchronize height and palette colors via `ThemeManager`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:caliper_report_tests //:html_doc_browser_tests //:ui_helpers_and_dialogs_tests --test_output=errors` (`mi_parser_tests`, `perf_hud_tests`, and `ui_tests_part1`..`4` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(caliper_report_tests|html_doc_browser_tests|ui_helpers_and_dialogs_tests|mi_parser_tests|perf_hud_tests)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir caliper_report_tests html_doc_browser_tests ui_helpers_and_dialogs_tests mi_parser_tests perf_hud_tests --print-errorlogs`
