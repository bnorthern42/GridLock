# Headless UI & UX Test Suite (`tests/ui/`)

Headless QtWidgets integration and UX regression suite (`gridlock_ui_tests` / CMake & Meson targets `ui_tests_part1`..`4`, 52 substantive test slots) verifying multi-rank debugging, binary/CFG inspection, split views, build/launch workflows, find/replace, editor ergonomics, session persistence, and crash/security safety.

## Contents

- `test_ui.hpp`:
  - `TestMainWindowUI` QTest fixture declaring all private test slots alongside shared `gridlock::tests` `MainWindow` reuse and screenshot-gating helpers.
- `test_ui_main.cpp`:
  - Isolated `GRIDLOCK_TEST_CONFIG_DIR` / `QSettings` test-mode bootstrap (`main()`), shared `MainWindow` reuse (`acquireSharedMainWindow()`, `releaseSharedMainWindow()`), and `GRIDLOCK_UPDATE_SCREENSHOTS` helpers (`shouldUpdateTrackedScreenshots()`, `saveScreenshotOrVerifyInTemp()`).
- `test_ui.cpp`:
  - Core `MainWindow` bootstrapping, splitter/docking geometry, source gutter/bookmarks, CFG minimap, rank badges, and code-style checks.
- `test_ui_aux.cpp`:
  - Preferences, `ThemeManager`, unified `XDG_CONFIG_HOME` persistence, `ProjectExplorerWidget`, `TerminalDockWidget` clipboard shortcuts (`Ctrl+Shift+C`/`Ctrl+Shift+V`), and large CSV/file regression checks.
- `test_ui_workflows.cpp`:
  - Progressive disclosure across `Source`/`Debug`/`Binary`/`MPI` perspectives, unsaved buffer guards, async search/LSP cancellation, and dialog `Cancel` rollback vs `Apply` staging.
- `test_ui_plugins.cpp`:
  - `Preferences -> Plugins` dual `Global` / `Workspace` checkbox staging (`Cancel` vs `Apply`), workspace SHA-256 trust approval, hot-reload/restart flows, `Install from Git` diagnostics, and 5-surface context actions.
- `test_ui_cohesion.cpp`:
  - Two-tier console chrome consistency, F1 docset routing, toolbar/dock theme alignment, and Slurm File-menu opt-in toggles.
- `test_ui_debugger.cpp`:
  - Live DWARF target debugging, execution scope toggling, reverse recording, COW checkpoints, `/proc` safety checks, and remote `gdbserver` / `remote.toml` workflows.
- `test_ui_viz_and_ux.cpp`:
  - Search Everywhere (`Double-Shift`, `Ctrl+P`, `Tab` cycling, `Esc` dismissal), `KeySequenceRecorderWidget`, `ProgrammerCalculatorDialog`, `ArrayPlotDialog`, and `PointerGraphDialog` tests.
- `test_ui_splits.cpp`:
  - Independent secondary split `QTabWidget` lifecycle, tab-header Move/Split/Close context actions, and coordinator-switch dialog safety.
- `test_ui_docks_dialogs.cpp`, `test_ui_dialog_chrome.cpp`:
  - `StructLayoutDialog` + `MemView` typed overlays, STAT-style Merged Parallel Stack tree, `OpenMpInspectorWidget`, `ProjectWizard` onboarding, and MPI communicator filter / Cartesian overlay (`test_ui_docks_dialogs.cpp`), plus modal dialog chrome, autocomplete, live theme polarity, responsive `QScrollArea`, and `QDialogButtonBox` footer coverage across 14 dialogs (`test_ui_dialog_chrome.cpp`).
- `test_ui_showcase.cpp`:
  - `WorkstationProxyStyle` vector indicators, `--ui-showcase` (`UiShowcaseDialog`), `ProjectWizard` layout, Search Everywhere inline filter pills (`Aa`, `W`, `.*`), and `LspCompletionPopup` column widths.
- `test_ui_terminal_tabs.cpp`, `test_ui_code_folding.cpp`, `test_ui_launch_configs.cpp`, `test_ui_build_diagnostics.cpp`:
  - Focused coverage for multi-tab `TerminalSessionContainer`, C/C++/Fortran structural code folding, named `LaunchConfigDialog` profiles (`Ctrl+F5`), and `BuildDiagnosticsDockWidget` (`Reconfigure Build Directory`).
- `test_ui_workstation_polish.cpp`:
  - Simultaneous split Source + Disassembly view coexistence (`Ctrl+Alt+D`), orientation adaptation, and DWARF file-aware bidirectional synchronization across split panes.
- `test_ui_find_replace.cpp`:
  - `InlineFindBar` Whole Word (`W`), Regex (`.*`), and collapsible Replace row (`Ctrl+H`) with single-undo `Replace All`, plus `FindInFilesDockWidget` (`Ctrl+Shift+F` / `Ctrl+Shift+H`) glob filtering, checked-match replacement, and open-buffer synchronization.
- `test_ui_editor_ergonomics.cpp`:
  - Smart `Enter`/`Return` auto-indentation (C/C++ `{` and `{|}` expansion, Fortran `subroutine`/`if ... then` blocks), bracket/quote auto-closing, closing-delimiter skip-over, paired `Backspace`, matching-bracket `ExtraSelection` highlights, and interactive `EditorBreadcrumbBar` navigation.
- `test_appearance_and_terminal_theme.cpp`, `test_light_themes_and_importer.cpp`:
  - Deferred `PreferencesDialog` theme Apply/Reject, swatch overrides + Reset, `WorkstationProxyStyle` ComboBox/SpinBox arrow rendering, lazy theme sync, and live `TerminalDockWidget` theme synchronization (`test_appearance_and_terminal_theme.cpp`), plus WCAG contrast checks across all light palettes, `FindInFilesDockWidget` and `DisassemblyView` light-mode retheming, and Base16/Vim/Emacs `ThemeImporter` persistence (`test_light_themes_and_importer.cpp`).

## UI Testing Scope Policy

- **Only write tests for substantive features, multi-component workflows, and crash/data-loss/security regressions.**
- **Do NOT add UI or unit tests for version-number bumps (`AboutDialog` version strings), static labels, individual button widths/margins, or minor cosmetic tweaks.**
- **Keep `ui_tests` fast (`< 35s` headless)** by testing cohesive workflows rather than booting a full `MainWindow` per minor UI adjustment.

## Expected Behavior & Invariants

- **Opt-In Screenshot Regeneration (`GRIDLOCK_UPDATE_SCREENSHOTS=1`)**:
  - Routine `meson test` runs **never** write to tracked `docs/screenshots/*.png` files, keeping `git status` clean while still executing all offscreen rendering, pixel/contrast assertions, and fast `QTemporaryDir` serialization checks in memory.
  - To regenerate tracked documentation screenshots intentionally, pass `GRIDLOCK_UPDATE_SCREENSHOTS=1`:
    ```bash
    QT_QPA_PLATFORM=offscreen GRIDLOCK_UPDATE_SCREENSHOTS=1 ./builddir/gridlock_ui_tests
    ```
  - Optional ad-hoc diagnostic env vars (`GRIDLOCK_CAPTURE_SCREENSHOTS=1`, `GRIDLOCK_SAVE_TOOLBAR_SHOT=1`, `GRIDLOCK_VERIFY_TOOLBAR_PNG`, `GRIDLOCK_VERIFY_KEYBINDS_RECORDER_PNG`, `GRIDLOCK_VERIFY_PROJECT_TREE_PNG`, `GRIDLOCK_VERIFY_KEYBINDINGS_PNG`) also remain unset during normal test runs.
- **Fast-Fixture & Event-Driven Wait Guidelines**:
  - When testing an isolated dialog or widget (`PreferencesDialog`, `AppearanceSettingsPage`, `DebuggerSettingsPage`, `EditingSettingsPage`, `ProjectWizard`, `LaunchConfigDialog`, `ConditionalBreakpointDialog`, `CommandPaletteDialog`, `ArrayPlotDialog`, `PointerGraphDialog`, `ProgrammerCalculatorDialog`, `AttachProcessDialog`), instantiate that widget directly instead of booting a full `MainWindow`. For multi-dock, perspective, menu, toolbar, and live session integration tests, prefer `gridlock::tests::acquireSharedMainWindow(width, height)` over cold-constructing a new `MainWindow` unless testing constructor-time `State_v9` restoration.
  - Never add blind `QTest::qWait(100..500)` sleeps; use `QCoreApplication::processEvents()`, `QSignalSpy`, or tight `QTRY_VERIFY_WITH_TIMEOUT(..., 1000)` predicates on observable state.
- **Config Isolation Hygiene**:
  - Any slot modifying `ConfigManager` or `ShortcutManager` must guard/restore `XDG_CONFIG_HOME` and `GRIDLOCK_TEST_CONFIG_DIR`.

## Maintainer & Agent Notes

- **Strict `< 800`-Line File Ceiling**:
  - Every `.hpp` and `.cpp` file in `tests/ui/` must remain strictly `< 800` lines (`test_ui_aux.cpp`, `test_ui_debugger.cpp`, and `test_ui_workflows.cpp` are right near the ceiling). Add new UI tests to a focused `test_ui_*.cpp` translation unit registered in `meson.build`.
- **Include & CWD Rules**:
  - `#include` directives inside `tests/ui/` use `../../src/...` (or `src/` include root), whereas runtime `QFile` checks execute from the repository root (`meson test`) or `builddir/`.
- **Artifact & Workspace Cleanup**:
  - Remove any temporary tutorial executables compiled during manual runs before committing, and verify `git status --short` shows zero modified PNGs under `docs/screenshots/` after `meson test`.

## Verification

Run the relevant headless test target(s) using any of the supported build systems:

- **Bazel:** `QT_QPA_PLATFORM=offscreen bazel test //:ui_helpers_and_dialogs_tests //:ui_docks_and_terminal_tests //:caliper_report_tests //:html_doc_browser_tests //:automation_harness_tests //:pointer_graph_and_decompiler_tests //:mem_reg_watch_hardening_tests //:test_theme_importer_and_prefs_rollback //:test_appearance_and_terminal_theme //:test_light_themes_and_importer //:test_git_dock_ui //:test_git_diff_and_conflicts //:test_git_detachable_panes //:test_refactor_editor_integration //:test_refactor_dialogs //:test_refactor_e2e //:editor_vim_correctness_tests //:test_emacs_mode //:test_plugin_buf_engine_bridge //:mpi_diagnostics_timestamp_tests //:perf_hud_tests //:test_qtawesome_icons //:test_split_syntax_highlighting //:test_theme_icon_search_path //:test_source_code_view_cutover //:test_editor_ui_suite //:test_vim_suite //:test_execution_control_ui //:test_mainwindow_chrome_and_lifecycle //:test_models_and_teardown //:test_ui_bottom_dock_rail //:test_view_modes //:test_disasm_breakpoint_gutter //:plugin_playground_tests --test_output=errors` (`ui_tests_part1`..`4` are registered in CMake and Meson)
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4|ui_helpers_and_dialogs_tests|ui_docks_and_terminal_tests|test_appearance_and_terminal_theme|test_light_themes_and_importer)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 ui_helpers_and_dialogs_tests ui_docks_and_terminal_tests test_appearance_and_terminal_theme test_light_themes_and_importer --print-errorlogs`
