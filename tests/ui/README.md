# Headless UI & UX Test Suite (`tests/ui/`)

Headless Qt Widgets integration and UX regression suites covering `MainWindow` lifecycle, lazy view contracts, modal editor engines, LSP and refactoring UI, Execution Control Center, Git dock and detachable panes, themes/accessibility, and `gridlock_ui_tests` (`ui_tests_part1`..`4`).

## Contents

### Shared Harness & `gridlock_ui_tests` (`TestMainWindowUI`)

- `ScopedEnvGuard.hpp`: RAII environment variable guard shared by `tests/ui/` offscreen test suites to restore `XDG_CONFIG_HOME` / `GRIDLOCK_TEST_CONFIG_DIR` cleanly.
- `test_ui.hpp`: `TestMainWindowUI` QTest fixture declaring integration slots alongside shared `gridlock::tests` `MainWindow` reuse and screenshot-gating helpers.
- `test_ui_main.cpp`: Isolated `GRIDLOCK_TEST_CONFIG_DIR` / `QSettings` test-mode bootstrap (`main()`), shared `MainWindow` reuse (`acquireSharedMainWindow()`, `releaseSharedMainWindow()`), and `GRIDLOCK_UPDATE_SCREENSHOTS` helpers (`shouldUpdateTrackedScreenshots()`, `saveScreenshotOrVerifyInTemp()`).
- `test_ui.cpp`: Core `MainWindow` bootstrapping, breakpoint gutter, CFG/disassembly, hexdump/register sync, rank badges, and layout invariants.
- `test_ui_aux.cpp`, `test_ui_aux_ext.cpp`: Navigation/bookmarks, CFG rank divergence, Preferences, `ThemeManager`, unified `XDG_CONFIG_HOME` persistence, `ProjectExplorerWidget`, `TerminalDockWidget` shortcuts, and large CSV/file regression checks.
- `test_ui_workflows.cpp`: Build preflight, toolbar stepping, progressive disclosure across `Source`/`Debug`/`Binary`/`MPI` perspectives, unsaved buffer guards, and async search/LSP cancellation.
- `test_ui_cohesion.cpp`, `test_ui_cohesion_ext.cpp`: End-to-end step debugging, Slurm batch parsing/attach, two-tier console chrome consistency, F1 docset routing, and toolbar/dock theme alignment.
- `test_ui_debugger.cpp`: Live DWARF target debugging, stepping, execution scope toggling, reverse recording, CoW checkpoints, `/proc` safety checks, and remote `gdbserver` workflows.
- `test_ui_viz_and_ux.cpp`, `test_ui_viz_and_ux_ext.cpp`: Scientific visualization, editor UX, Search Everywhere, Command Palette, `KeySequenceRecorderWidget`, `ProgrammerCalculatorDialog`, `ArrayPlotDialog`, and `PointerGraphDialog` tests.
- `test_ui_splits.cpp`: Dual-`QTabWidget` split panes, active-pane focus highlights, tab-header Move/Split/Close actions, and coordinator-switch dialog safety.
- `test_ui_docks_dialogs.cpp`, `test_ui_dialog_chrome.cpp`: `StructLayoutDialog` + `MemView` typed overlays, STAT-style Merged Parallel Stack tree, `OpenMpInspectorWidget`, `ProjectWizard`, and MPI communicator/Cartesian overlay (`test_ui_docks_dialogs.cpp`), plus modal dialog chrome, autocomplete, live theme polarity, responsive `QScrollArea`, and `QDialogButtonBox` footer coverage (`test_ui_dialog_chrome.cpp`).
- `test_ui_showcase.cpp`: `WorkstationProxyStyle` vector indicators, `--ui-showcase` (`UiShowcaseDialog`), Search Everywhere inline filter pills, and `LspCompletionPopup` column widths.
- `test_ui_terminal_tabs.cpp`, `test_ui_launch_configs.cpp`, `test_ui_build_diagnostics.cpp`: Multi-tab `TerminalSessionContainer` lifecycle/theming, `LaunchConfigDialog` named profiles (`Ctrl+F5`), and `BuildDiagnosticsDockWidget` jump-to-source and editor squiggles.
- `test_ui_workstation_polish.cpp`: Simultaneous split Source + Disassembly view coexistence (`Ctrl+Alt+D`) and DWARF file-aware bidirectional synchronization.
- `test_ui_find_replace.cpp`: `InlineFindBar` Replace + Whole Word/Regex toggles with single-undo `Replace All`, plus `FindInFilesDockWidget` glob filtering and open-buffer sync.
- `test_ui_editor_ergonomics.cpp`: Smart auto-indent, bracket/quote auto-closing, paired `Backspace`, matching-bracket highlights, and `EditorBreadcrumbBar` navigation.
- `test_ui_plugins.cpp`: Live UI integration tests for GridLock C99 plugins: virtual buffers (`gridlock://...`), `Preferences -> Plugins` Global/Workspace staging, SHA-256 trust approval, and 5-surface context actions.

### MainWindow Chrome, Lazy Views, Models & Teardown

- `test_ui_lazy_startup.cpp`: Offscreen regression tests for lazy dock interiors and lazy bottom-console tab materialization.
- `test_lazy_view_binding_contracts.cpp`: Regression tests for `MainWindowLazy*` view binding, pre-materialization hydration, hidden-tab sync, and signal idempotency.
- `test_ui_mainwindow_chrome_and_lifecycle.cpp` (`test_mainwindow_chrome_and_lifecycle`): Regression tests for `MainWindow` teardown safety and optional-feature chrome contracts.
- `test_ui_models_and_teardown.cpp` (`test_models_and_teardown`): Regression tests for tree model invariants (`D-001`, `D-002`, `D-003`) and safe widget/model teardown.
- `test_ui_bottom_dock_rail.cpp` (`test_ui_bottom_dock_rail`): Behavioral tests verifying bottom dock vertical rail group separation and visibility contracts.
- `test_view_modes.cpp` (`test_view_modes`): State-machine tests for `MainWindow::EditorViewMode` (`SourceOnly`, split, and binary modes).
- `test_perf_hud.cpp` (`perf_hud_tests`): Unit tests for `PerfHudOverlay` gating, auto-suppression, CLI flags, and rolling metrics.
- `test_automation_harness.cpp` (`automation_harness_tests`): Hermetic unit and offscreen UI tests for `GridLockAutomationRunner` and `TestGenerator`.

### Editor Viewport, Modal Input (Vim & Emacs) & Syntax/Icon Registries

- `test_editor_ui_suite_main.cpp` (`test_editor_ui_suite`): Consolidated `QApplication` entry point running viewport, controller, gutter, box-selection, and virtual-line tests.
- `test_editor_viewport.cpp`: Offscreen Qt6 tests for `TextLayoutCache` and `EditorViewport`.
- `test_editor_controller.cpp`: Offscreen Qt6 tests for `EditorController` keyboard, mouse, multi-cursor, and clipboard operations.
- `test_editor_gutter.cpp`: Offscreen Qt6 tests for `EditorGutter` breakpoints, `AnchorStore` shifts, and marker painting.
- `test_anchor_virt_lines.cpp`: Unit, viewport/gutter, C99 ABI v2.0, and LuaJIT `gl.marks` tests for virtual lines (`virt_lines`).
- `test_source_code_view_cutover.cpp` (`test_source_code_view_cutover`): Cutover tests verifying `SourceCodeView` runs on `BufferEngine` and `EditorViewport`.
- `test_split_syntax_highlighting.cpp` (`test_split_syntax_highlighting`): Regression tests ensuring per-buffer syntax highlighting across split panes.
- `test_lexer_registry_and_open_closed.cpp`: Tests verifying `LexerLanguageRegistry` parity (including `.nasm`, `.org`, and polyglot languages).
- `test_file_icon_registry.cpp`: Tests for `FileIconProvider`'s declarative icon registry and compound/exact filename precedence.
- `test_vim_suite_main.cpp` (`test_vim_suite`): Consolidated entry point for Vim modal suites (`test_vim_motions.cpp`, `test_vim_operators_textobjects.cpp`, `test_vim_repeat_macros_ex.cpp`).
- `test_vim_motions.cpp`: Unit and offscreen UI tests for Vim modal editing modes and counted UTF-8 motions.
- `test_vim_operators_textobjects.cpp`: Unit and offscreen UI tests for Vim composable operators (`[count1][op][count2][motion|textobj]`).
- `test_vim_repeat_macros_ex.cpp`: Unit and offscreen UI tests for Vim `.` dot-repeat, `q`/`@`/`@@` macros, and Ex commands.
- `test_editor_vim_correctness.cpp` (`editor_vim_correctness_tests`): Regression tests for multi-cursor `BufferEngine` delta ordering and `BufferExtensionStoreOps`.
- `test_emacs_mode.cpp` (`test_emacs_mode`): Headless unit tests for Emacs editing mode: movement chords, mark/region, kill ring, and `Ctrl+*` shortcut routing.

### LSP, Refactoring & Plugin UI Integration

- `test_lsp_symbol_hover.cpp`: Tests for LSP symbol hover tooltips via `ILspClient` and `LspSymbolHoverCard`.
- `test_lsp_find_references.cpp`: Behavioral UI tests for Find References discoverability, `ILspClient` dispatch, and `FindInFilesDockWidget` results.
- `test_refactor_editor_integration.cpp` (`test_refactor_editor_integration`): Tests for `WorkspaceEditTransaction`, `RefactorPreviewDialog`, and editor refactor controller routing.
- `test_refactor_dialogs.cpp` (`test_refactor_dialogs`): Offscreen UI smoke tests for `FieldMethodPickerDialog` and `ExtractDialog`.
- `test_refactor_e2e.cpp` (`test_refactor_e2e`): End-to-end headless integration tests for the GridLock refactoring suite.
- `test_plugin_buf_engine_bridge.cpp` (`test_plugin_buf_engine_bridge`): Tests verifying direct `BufferEngine` and `AnchorStore` binding for C99/Lua plugins.
- `test_plugin_lang_providers.cpp`: Tests for ABI v2.2 (`0x00020002u`) plugin highlight, nested language injection, folding, and outline providers.
- `test_plugin_settings_page.cpp`: Focused Qt Widgets tests for `PluginSettingsPage` install/update/cancel button state guards.
- `test_ui_plugin_playground.cpp` (`plugin_playground_tests`): Live UI and integration tests for the opt-in `-Dplugin_playground=true` plugin playground.

### Execution Control, Binary/Memory Views, MPI & Git Docks

- `test_execution_control_ui_main.cpp` (`test_execution_control_ui`): Consolidated entry point for Execution Control Center UI suites.
- `test_execution_control_dock.cpp`: Offscreen widget tests for `ExecutionControlDock` and gutter breakpoint actions.
- `test_event_point_dialog.cpp`: Offscreen UI tests for `EventPointEditorDialog` dynamic type target fields and validation.
- `test_event_point_actions_ui.cpp`: Offscreen tests for EventPoint action rules, live hit dispatch, and UI feedback.
- `test_timepoints.cpp`: Unit and offscreen UI tests for Execution Control Center Timepoints.
- `test_execution_control_integration.cpp`: Integration tests for checkpoint safety state (`Not Evaluated`) and ECC/coordinator synchronization.
- `test_disasm_breakpoint_gutter.cpp` (`test_disasm_breakpoint_gutter`): Regression tests verifying assembly/disassembly gutter breakpoint toggling and painting.
- `test_mem_reg_watch_hardening.cpp` (`mem_reg_watch_hardening_tests`): Offscreen hardening tests for `MemView` and `RegisterViewSimdTree`.
- `test_simd_register_view_layout.cpp` (`test_simd_register_view_layout`): Headless responsive layout regression tests verifying `RegisterView` stays visible, non-collapsing, wrapped, scrollable, and WCAG-accessible at `1280x720`, `1024x768`, `420px`, `320px`, and `14 pt` font scaling across dark/light themes.
- `test_pointer_graph_and_decompiler.cpp` (`pointer_graph_and_decompiler_tests`): Offscreen hardening tests for `PointerGraphEvaluator`/`Layout` and decompiler pseudo-C passes.
- `test_mpi_diagnostics_timestamps.cpp` (`mpi_diagnostics_timestamp_tests`): Focused tests for MPI Diagnostics timestamps, lazy replay-mode wiring, and `ServerRackView` rank ordering.
- `test_caliper_report_widget.cpp` (`caliper_report_tests`): Focused tests for `CaliperQueryParser`, `CaliperReportWidget`, and `.cali` Explorer context menu.
- `test_git_dock_ui.cpp` (`test_git_dock_ui`): Offscreen UI tests for `GitDockWidget` tabs (Staging, Notes, Branches, Stashes, Worktrees) and `GitBlameCommitCard` note badges.
- `test_git_diff_and_conflicts.cpp` (`test_git_diff_and_conflicts`): Unit and UI tests for `GitDiffHighlighter`, Open-in-Editor, and Merge Conflict Resolution.
- `test_git_detachable_panes.cpp` (`test_git_detachable_panes`): Offscreen UI and Lua tests for `DetachablePaneHost` and `IDetachablePane`.

### Dialogs, Docs, Security, Terminal & Themes

- `test_ui_helpers_and_dialogs.cpp` (`ui_helpers_and_dialogs_tests`): Offscreen UI tests for `FileDialogHelper`, `FileIconProvider`, and shared dialog utilities.
- `test_project_wizard_templates_and_lsp_log.cpp` (`project_wizard_templates_and_lsp_log_tests`): Verifies `ProjectScaffolder` build-system/template matrix + `spack.yaml` overlay, dynamic `ProjectWizard` build-system filtering and non-MPI execution UI adaptation, and per-root untrusted-workspace LSP warning deduplication.
- `test_refactor_menu_submenus.cpp` (`test_refactor_menu_submenus`): Verifies `RefactorMenuBuilder` flat-vs-grouped thresholds, 1-level submenu invariants across real C/C++/Fortran/ASM/Rust/Odin/Zig providers, `[LSP]`+`[AST]` canonical dedup, custom plugin categories, and submenu shortcut activation before menu open.
- `test_context_menu_submenus.cpp` (`test_context_menu_submenus`): Verifies depth-1 submenu hygiene (`<= 12` direct items, max depth 1, zero empty/singleton submenus, recursive `triggerContextActionAtLine` lookup) across `SourceCodeView`, `VariablesDockWidget`, and `EditorTabManager` context menus.
- `test_code_minimap.cpp` (`test_code_minimap`): Verifies `CodeMinimapWidget` visibility sync across `View` menu, editor context menu, and open editors, Preferences master disable removing both menu toggles while preserving `editor.minimap_visible`, click/drag proportional scrolling, dark/light theme sync, 50,000-line cached paint performance, and `config.toml` persistence.
- `test_menu_bar_submenus.cpp` (`test_menu_bar_submenus`): Verifies depth-1 submenu hygiene (`<= 12` direct items, max depth 1, zero empty/singleton submenus), File/VCS and View/Window deduplication, zero `Ctrl+Shift+R` shortcut collisions, and recursive `refreshVcsMenuActionStates()` behavior across all top-level menu-bar menus.
- `test_dynamic_menu_caps.cpp` (`test_dynamic_menu_caps`): Verifies bounded caps and depth-1 clamping for `EditorBreadcrumbBar` popups (20 + overflow), `MainWindowPluginMenuBuilder` (`Tools/MyPlugin/Sub/Deep` flattened to depth 1) + `Tools -> Plugins` (8 plugin entries + overflow + 3 core host items), and `File -> Session Snapshots` (10 most-recent + overflow).
- `test_file_trust_workspace.cpp` (`test_file_trust_workspace`): Verifies `File -> Project & Config -> Trust Workspace...` / `Manage Workspace Trust...` (`actionFileTrustWorkspace`) disabled state, explicit confirmation/revocation dialog, `trusted_workspaces` persistence, and live `WorkspaceTrustBannerWidget` propagation.
- `test_execution_target_ui.cpp` (`test_execution_target_ui`): Verifies the `Run On:` execution target selector, contextual Container / LXD-LXC / Remote settings widgets, automatic Before Launch step sync, trust-gated probes/Test Connection, and TOML persistence inside `LaunchConfigDialog`.
- `test_open_source_file_filters.cpp` (`test_open_source_file_filters`): Verifies `SourceFileDialogFilters` coverage across built-in/plugin languages and build/config files, dynamic plugin unload cleanup, and opening non-C/C++ and arbitrary plain-text files via `MainWindow::loadSourceFile()`.
- `test_open_project_from_build_file.cpp` (`test_open_project_from_build_file`): Verifies `ProjectBuildFileResolver` dynamic filter generation (including ABI v2.2 plugin markers), project-root resolution (nested `BUILD.bazel`, `.gridlock/workspace.toml`, invalid paths), `File` menu hygiene, workspace trust preservation, recent-workspace deduplication, and in-workspace drag-and-drop safety.
- `test_run_config_parallel_templates.cpp` (`test_run_config_parallel_templates`): Verifies the theme-aware `Paste Environment Variables` popup (border, focus ring, readable width, placeholder, multi-line `KEY=VALUE` parsing) and `MPI` / `OpenMP` / `Hybrid MPI + OpenMP` / `Pthreads` templates, TOML round-trip, effective argv/env synthesis, oversubscription hints, and workspace trust gates.
- `test_launch_config_style_and_a11y.cpp` (`test_launch_config_style_and_a11y`): Verifies Run / Debug Configurations keyboard focus rings (`QToolButton`, `QCheckBox`, `QTableWidget`), footer error indicator semantics (`[isError="true"]` + `"Error: "` prefix), trust banner warning styling, `config.status` outline, font-scaled compact buttons/sidebar widths, and the themed `Edit Before Launch Step` popup.
- `test_launch_config_async_probes_and_a11y.cpp` (`test_launch_config_async_probes_and_a11y`): Verifies non-blocking async Container & LXD/LXC probes (busy state, cancel, fallback, destructor safety via `MockProcessRunner`) and complete WCAG 4.1.2 `accessibleName()` coverage across all Run / Debug Configurations panels.
- `test_launch_config_workflow_fixes.cpp` (`test_launch_config_workflow_fixes`): Verifies parallel template `Build System:` selector and `build_system` override wiring, default-collapsed secondary drawers, deduplicated MPI fields, inline delete Undo, and primary OK / top-level Debug footer CTAs.
- `test_launch_config_ux_upgrades.cpp` (`test_launch_config_ux_upgrades`): Verifies keyboard template picker handoff, live inline validation badges, parallel Reset to Template Defaults, tabbed secondary sections, and grouped sidebar filtering/Undo.
- `test_alt_b_shortcut_collision.cpp` (`test_alt_b_shortcut_collision`): Verifies `debug.toggle_breakpoint` (`F9`) vs `git.toggle_blame` (`Alt+B`) single-source-of-truth dispatch, auto-repeat and non-editor focus isolation, and dynamic Git context menu shortcut synchronization.
- `test_testbed_e2e_regressions.cpp` (`test_testbed_e2e_regressions`): Verifies CSV-only workspace `clangd` auto-launch gating, `BufferRecoveryJournal` startup restore & `markSessionActive()`, `SnippetSession` live UTF-8 byte-offset shifting, and `Go to Address or Symbol` input validation.
- `test_recovery_journal_discard_and_virtual.cpp` (`test_recovery_journal_discard_and_virtual`): Verifies `BufferRecoveryJournal` snapshot deletion on discard/close, shutdown timer-race guards, virtual/plugin buffer exclusion and legacy virtual pruning, canonical key deduplication, and `SIGKILL` crash recovery.
- `test_multiwindow_popout_ownership.cpp` (`test_multiwindow_popout_ownership`): Verifies `DockOwnershipGuard` rejects cross-window `QDockWidget` adoption across multiple `MainWindow` instances, redocks floating popouts back into their originating owner, tags floating titles with the owning project when multiple windows are open, and isolates window teardown.
- `test_tutorial_breakpoint_injection.cpp` (`test_tutorial_breakpoint_injection`): Verifies tutorial breakpoints are injected into `tutorial/.gridlock/workspace.toml` after `setRootPath()` switches workspaces (never leaking into the previous workspace), loaded into the Breakpoints dock and editor gutter, and remain idempotent across relaunches.
- `test_ui_docks_and_terminal.cpp` (`ui_docks_and_terminal_tests`): Offscreen UI tests for `SpackManager` and `TerminalDockWidget`.
- `test_rust_odin_zig_dialog_security.cpp`: Headless UI security and regression tests for the unified `LaunchConfigDialog` hub (zero-click ACE prevention, template picker, Before Launch step persistence, and workspace trust enforcement).
- `test_html_doc_browser.cpp` (`html_doc_browser_tests`): Unit tests for native `QTextBrowser`-based `HtmlDocBrowser` and `ReferenceManualWidget`.
- `test_tldr_viewer.cpp` (`test_tldr_viewer`): Verifies `TldrProvider` command sanitization, local cache/platform/subcommand priority, placeholder and escape parsing, HTML escaping, `MockProcessRunner` CLI fallback (`NO_COLOR=1`, zero shell, zero `-m`/`--markdown`), `man` / `tldr (Fallback to man)` / `tldr Only` Preferences routing and persistence, dark/light re-rendering, example copy, and accessible controls.
- `test_keybind_whatkey_preferences.cpp` (`test_keybind_whatkey_preferences`): Verifies categorized `KeybindingsSettingsPage` tree coverage (including plugin actions under `Plugins`), interactive `What-Key` capture with `ShortcutManager` global dispatch suppression, `KeyCaptureDialog` conflict resolution (`Replace Conflicting` / `Keep Both`), Preferences `Apply`/`Cancel` staging, status/text filters, per-action resets, and dark/light theme accessibility.
- `test_open_project_window_choice.cpp` (`test_open_project_window_choice`): Verifies `OpenProjectWindowDialog` UI/theme/accessibility, `This Window` / `New Window` / `Cancel` routing, `Do not ask again` persistence (never saving on `Cancel`), Preferences `workspace.open_project_mode` round-trip and invalid TOML fallback, empty/same-workspace and live sibling-window handling, and untrusted workspace preservation.
- `test_output_colorization.cpp` (`test_output_colorization`): Verifies linear-time `AnsiColorParser` SGR/256/24-bit parsing, stripping, contrast adjustment, and HTML-injection immunity, `CompilerDiagnosticParser` ANSI immunity, `BuildDiagnosticsDockWidget` raw log & table live color toggles and trust/`NO_COLOR`-gated env injection, `GdbConsoleWidget` dark/light ANSI + semantic colorization and safe MI token `214` style probing, and `ConfigManager` / `PreferencesDialog` round-trip persistence.
- `test_new_project_wizard_ux.cpp` (`test_new_project_wizard_ux`): Verifies the redesigned `ProjectWizard` searchable categorized template rail, collapsed-by-default `Advanced Options` progressive disclosure, zero overflow at `860x560` and `1280x720`, inline validation with explicit `"Error:"` prefix, scaffolding round-trip, and dark/light theme focus rings and accessibility names.
- `test_appearance_and_terminal_theme.cpp` (`test_appearance_and_terminal_theme`): Tests for deferred Apply/OK theme application, interactive palette swatch overrides, `WorkstationProxyStyle` arrows, and live `TerminalDockWidget` theme sync.
- `test_light_themes_and_importer.cpp` (`test_light_themes_and_importer`): WCAG contrast checks across built-in themes (including `QComboBox::item:selected`), light-mode retheming, and Base16/Vim/Emacs `ThemeImporter` persistence.
- `test_theme_importer_and_prefs_rollback.cpp` (`test_theme_importer_and_prefs_rollback`): Hardening tests for `ThemeImporter` adversarial inputs and active-imported-theme deletion rollback.
- `test_layout_profile_state_persistence.cpp` (`test_layout_profile_state_persistence`): Verifies `DocksPanelsSettingsPage` and `PreferencesDialog` capture and persist `QMainWindow::saveState()` base64 into `state.toml`'s `[layout_profile_states]`, preserve existing saved states across metadata-only updates/renames, restore dock geometry on profile switch, honor Cancel rollback, and stay safe without a host window.
- `test_disasm_header_arch_and_symbol.cpp` (`test_disasm_header_arch_and_symbol`): Verifies dynamic architecture and frame/seek symbol resolution in `#cutterStatusTelemetry` (`DisasmHeaderFormatter`), `%`-safe symbol formatting, ELF binary arch switching, Call Stack frame switching, idle/active `StepI`/`NextI` enablement, and objdump CFG/decompiler branch target parsing.
- `test_explorer_build_reg_and_highlight_root.cpp` (`test_explorer_build_reg_and_highlight_root`): Verifies initial CWD `FileColorHighlightService` root initialization (without eager `.gridlock/` creation), **Project Explorer** context-menu and inline-creation `CMakeLists.txt` / `meson.build` source registration, path confinement, idempotence, and unsaved build-file buffer protection.
- `test_chrome_button_weights.cpp` (`test_chrome_button_weights`): Verifies typography hierarchy across `SOURCE`/`DEBUG`/`BINARY` perspective buttons, `Raw Log`, and sibling bottom-panel tabs/buttons (normal `400` inactive, `500`-`600` active, zero `700`/`bold`, zero horizontal clipping at `1280x720` across dark and light themes).
- `test_memview_theme_colors.cpp` (`test_memview_theme_colors`): Verifies `MemView`, cross-rank diff tabs, and standalone `MemoryProfilerWidget` resolve all semantic colors from `ThemeManager::activePalette()`, preserve mutated-byte highlights across live theme switches, and meet WCAG contrast thresholds across dark and light themes.
- `test_input_vertical_alignment.cpp` (`test_input_vertical_alignment`): Verifies vertical text centering (rendered ink top-vs-bottom gap balance and zero descender clipping) inside `QSpinBox`, `QDoubleSpinBox`, `QComboBox`, and `QLineEdit` across dark/light themes and `10pt`/`14pt` fonts, escaped literal ampersands on Preferences controls, and zero left-edge label clipping at `1280x720` and minimum dialog width.
- `test_minimap_scrollbar_modes.cpp` (`test_minimap_scrollbar_modes`): Verifies `editor.minimap_scrollbar_mode` (`"both"` vs `"replace_scrollbar"`), immediate native vertical scrollbar fallback when minimap is hidden/disabled/narrow or on CSV preview tabs, wheel/drag/PageDown scroll parity and `>= 18px` slider height on 50,000-line files, viewport width reclamation without horizontal scrollbar overlap, TOML persistence with invalid-value fallback, and Preferences Cancel safety.
- `test_keybindings_ux_polish.cpp` (`test_keybindings_ux_polish`): Verifies simplified `KeybindingsSettingsPage` layout (unified sidebar/page heading, collapsed `Advanced Key Options` drawer with `Key-Chord Popup Delay`, honest action-button/context-menu enable states, `Reset All...` confirmation, font-scaled unclipped row heights at `10pt`/`14pt`, assigned-first sorting, and `Press Key to Find...` `Alt+B` suppression).
- `test_which_key_dispatcher.cpp` (`test_which_key_dispatcher`): Verifies `KeySequenceDispatcher` and `WhichKeyPopup` runtime behavior across all 8 sequence types, modifier-only leader arm/taint/release handling, `Editor Emacs` `Ctrl+K`/`Ctrl+A`/`Ctrl+Y` deferral and explicit overrides, fast-typist suppression, `Esc`/`Backspace`/`Enter` navigation, timeouts, and focus-loss cancellation.
- `test_which_key_preferences_page.cpp` (`test_which_key_preferences_page`): Verifies the nested `Keybindings -> Which-Key` Preferences page (`Hierarchy` + `Behavior & Defaults` tabs), 5-column drag-and-drop model, `KeySequenceRecorder` pause/resume hooks, `AddKeyBindingDialog` conflict handling and live plugin commands, bidirectional `whatKeyDelaySpin` <-> `[which_key].popup_delay_ms` sync, JSON import/export, and Cancel rollback.
- `test_review_724_fixes.cpp` (`test_review_724_fixes`): Regression coverage for `qt-cpp-review` and `qt-ui-design` fixes across Prompts 715-723 (MI token `214`/`217` separation, double-quoted single-pass `TldrProvider` HTML rendering, ANSI dim contrast on explicit light background, `ConfigManager` minimap-scrollbar reload broadcast, scoped `ProjectScaffolder` C/Fortran standards, workspace-scoped untitled recovery journals, `BuildDiagnosticsDockWidget` failure-line retention across retheme, `KeyCaptureDialog` suspend lifecycle & Tab traversal, `.gridlock/sessions/` stripping & quiet Cancel in `openWorkspaceWithWindowChoice`, and `DockOwnershipGuard` splitter protection & cleanup).
- `test_preferences_icons.cpp` (`test_preferences_icons`): Verifies all Preferences sidebar categories, sub-tabs, and footer buttons render distinct, non-duplicated icons with zero double-population across dark/light theme switches.
- `test_theme_icon_search_path.cpp` (`test_theme_icon_search_path`): Regression tests verifying `ThemeManager` registers the `"icon"` search path.
- `test_qtawesome_icons.cpp` (`test_qtawesome_icons`): Tests verifying Font Awesome 7 resource loading and HiDPI pixmap rendering.

## UI Testing Scope Policy

- **Only write tests for substantive features, multi-component workflows, and crash/data-loss/security regressions.**
- **Do NOT add UI or unit tests for version-number bumps (`AboutDialog` version strings), static labels, individual button widths/margins, or minor cosmetic tweaks.**
- **Keep `ui_tests` fast (`< 35s` headless)** by testing cohesive workflows rather than booting a full `MainWindow` per minor UI adjustment.

## Expected Behavior & Invariants

- **Opt-In Screenshot Regeneration (`GRIDLOCK_UPDATE_SCREENSHOTS=1`)**:
  - Routine test runs never write to tracked `docs/screenshots/*.png` files, keeping `git status` clean while still executing all offscreen rendering and contrast assertions in memory.
  - To regenerate tracked documentation screenshots intentionally, pass `GRIDLOCK_UPDATE_SCREENSHOTS=1`:
    ```bash
    QT_QPA_PLATFORM=offscreen GRIDLOCK_UPDATE_SCREENSHOTS=1 ./builddir/gridlock_ui_tests
    ```
- **Fast-Fixture & Event-Driven Wait Guidelines**:
  - Instantiate isolated dialogs/widgets directly when possible; for multi-dock or perspective tests, prefer `gridlock::tests::acquireSharedMainWindow(width, height)` over cold-constructing `MainWindow`.
  - Never add blind `QTest::qWait(100..500)` sleeps; use `QCoreApplication::processEvents()`, `QSignalSpy`, or tight `QTRY_VERIFY_WITH_TIMEOUT(..., 1000)` predicates on observable state.
- **Config Isolation Hygiene**:
  - Any slot modifying `ConfigManager` or `ShortcutManager` must guard/restore `XDG_CONFIG_HOME` and `GRIDLOCK_TEST_CONFIG_DIR` via `ScopedEnvGuard.hpp`.

## Maintainer & Agent Notes

- Keep every `.hpp` and `.cpp` file in `tests/ui/` strictly under `< 950` lines (prefer `< 800` lines for shared `test_ui_*.cpp` units).
- Register new UI test files across Bazel (`BUILD.bazel` / `bazel/tests_ui.bzl`), `CMakeLists.txt`, and `meson.build`.
- Update this `README.md` whenever adding, splitting, or removing UI test files.

## Verification

Run the headless UI test suites using any supported build system:

- **Bazel:** `bazel test //... --test_env=QT_QPA_PLATFORM=offscreen --test_output=errors`
- **CMake (CTest):** `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -R '^(ui_tests_part1|ui_tests_part2|ui_tests_part3|ui_tests_part4|ui_helpers_and_dialogs_tests|ui_docks_and_terminal_tests|test_appearance_and_terminal_theme|test_light_themes_and_importer)$'`
- **Meson:** `QT_QPA_PLATFORM=offscreen meson test -C builddir ui_tests_part1 ui_tests_part2 ui_tests_part3 ui_tests_part4 ui_helpers_and_dialogs_tests ui_docks_and_terminal_tests test_appearance_and_terminal_theme test_light_themes_and_importer --print-errorlogs`
