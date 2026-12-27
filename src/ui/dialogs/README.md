# UI Dialog Modules (`src/ui/dialogs/`)

Domain-organized modal, modeless, and anchored popover dialogs serving debugging configuration, refactoring previews, scientific visualization, DWARF layout inspection, search, project setup, and workstation preferences.

## Contents

### Shared Refactoring Dialogs
- `ExtractDialog.hpp`, `ExtractDialog.cpp`:
  - Compact themed modal dialog for `ExtractRefactorEngine` with live C/C++ identifier validation and parameter/placement controls.
- `FieldMethodPickerDialog.hpp`, `FieldMethodPickerDialog.cpp`:
  - Reusable themed modal checklist dialog for `ConstructorGenerator`, `SpecialMembersGenerator`, and `ComparisonOperatorGenerator`.
- `RefactorPreviewDialog.hpp`, `RefactorPreviewDialog.cpp`:
  - Lightweight modal diff preview dialog displaying affected files, safety diagnostics, and unified patch hunks prior to applying a `RefactorPlan`.

### Domain Subdirectories
- [calculator/](calculator/README.md): `ProgrammerCalculatorDialog` and `CalculatorEngine`.
- [debugger/](debugger/README.md): `AttachProcessDialog`, `CheckpointDialog`, `ConditionalBreakpointDialog`, `EventPointEditorDialog`, `LspCompletionPopup`, `CompletionDocFormatter`, `SignalCatchpointDialog`, and `XrefInspectorDialog`.
- [graph/](graph/README.md): `PointerGraphDialog`, `PointerGraphLayout`, and `PointerGraphEvaluator`.
- [memory/](memory/README.md): `StructLayoutDialog` (pahole-style DWARF struct padding and 64-byte cache-line inspector).
- [plotter/](plotter/README.md): `ArrayPlotDialog`, `ArrayPlotCanvas`, `ArrayPlotExport`, `TensorSliceTableModel`, `TimingPlotterDialog`, `TimingPlotCanvasWidget`, and `TimingPlotDataset`.
- [preferences/](preferences/README.md): `PreferencesDialog` shell and modular per-category settings pages.
- [project/](project/README.md): `ProjectWizard`, `ProjectSettingsDialog`, unified `LaunchConfigDialog` (with embeddable `NativeProviderSettingsWidget`, `ToolchainProviderSettingsWidget`, `MakeAutotoolsProviderSettingsWidget`, `BeforeLaunchStepsWidget`, and `WorkspaceTrustBannerWidget`), `EnvVarsEditorWidget`, `AboutDialog`, and `UiShowcaseDialog`.
- [search/](search/README.md): `CommandPaletteDialog` and `CommandPaletteMatcher` for Double-Shift / `Ctrl+P` / `Ctrl+Shift+P` Search Everywhere.
- [tutorial/](tutorial/README.md): `TutorialDialog` onboarding launcher for bundled `tutorial/` MPI showcase programs.

## Expected Behavior & Invariants

- **Theme & `objectName()` Stability**:
  - All dialogs source colors and font metrics dynamically from `ThemeManager` and preserve stable `QWidget::objectName()` identifiers verified by `tests/ui/`.
- **Offscreen Headless Execution**:
  - Dialog constructors, show events, and layouts run cleanly under `QT_QPA_PLATFORM=offscreen` without hanging on native platform dialogs.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:test_dap_suite //:test_refactor_dialogs --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_helpers_and_dialogs_tests|test_dap_suite|test_refactor_dialogs)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_helpers_and_dialogs_tests test_dap_suite test_refactor_dialogs --print-errorlogs`
