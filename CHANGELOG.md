# Changelog

All notable changes to the GridLock project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Changed
- **Separate `PointerGraphNodeItem` and `DisassemblyCfgBuilder` from View Rendering (`PointerGraphNodeItem.{hpp,cpp}`, `PointerGraphLayout.{hpp,cpp}`, `DisassemblyCfgBuilder.{hpp,cpp}`, `DisassemblyAnalysis.cpp`, `meson.build`, `docs/Stability-Audit.md`)**:
  - Extracted `PointerGraphNodeItem` (`QPainter` struct card rendering, slot/pill hit-testing, hover tooltips, `Shift+Click` expanded width, and context menus) out of `PointerGraphLayout.{hpp,cpp}` into `src/ui/dialogs/graph/PointerGraphNodeItem.{hpp,cpp}`, reducing `PointerGraphLayout.cpp` from `921` to `355` lines (leaving zero C++ files above the `800`-line ceiling across the repository).
  - Extracted stateless disassembly line normalization, balanced template symbol scanning, and basic-block/branch-arc/xref CFG partitioning out of `DisassemblyAnalysis.cpp` (`785` -> `435` lines) into `src/ui/views/DisassemblyCfgBuilder.{hpp,cpp}`.
- **Extract `ToolbarSettingsPage` and `ThemePalettes` & Route `VariableTreeModel` MI Through `GdbMiParser` (`ToolbarSettingsPage.{hpp,cpp}`, `PreferencesDialog.{hpp,cpp}`, `ThemePalettes.{hpp,cpp}`, `ThemeManager.cpp`, `GdbMiParser.{hpp,cpp}`, `IBackendCoordinator.hpp`, `GdbRankCoordinator.hpp`, `DapCoordinator.{hpp,cpp}`, `VariableFormatters.hpp`, `VariableTreeModel.{hpp,cpp}`, `meson.build`, `docs/Stability-Audit.md`)**:
  - Extracted the inline `Appearance -> Toolbar` customization page out of `PreferencesDialog.cpp` (`524` -> `383` lines) into `src/ui/dialogs/preferences/ToolbarSettingsPage.{hpp,cpp}` matching the other 10 `*SettingsPage` classes.
  - Extracted static built-in theme palettes, metadata, and workstation chrome QSS overlay templates out of `ThemeManager.cpp` (`811` -> `204` lines) into `src/core/managers/ThemePalettes.{hpp,cpp}`.
  - Added GDB/MI variable-object record parsers (`parseStackListVariableNames`, `parseVarCreateRecord`, `parseVarListChildrenRecord`, `parseTokenizedEvalAddressRecord`) in `GdbMiParser.hpp` and virtual varobj/DAP hooks and signals on `IBackendCoordinator`, plus `src/core/models/VariableFormatters.hpp`, removing `GdbRankCoordinator` and `DapCoordinator` includes and `dynamic_cast`s from `VariableTreeModel.cpp` (`759` -> `584` lines).

### Fixed
- **Clear Stale `DifferentialGrid` Rows, Exited Inspection Views, & `VariablesDockWidget::m_lastRankStates` Between Runs (`DifferentialGrid.{hpp,cpp}`, `VariablesDockWidget.{hpp,cpp}`, `MainWindowInternal.hpp`, `MainWindowCohesion.cpp`, `MainWindowDebugger.cpp`, `MainWindowExecution.cpp`, `MainWindowBuild.cpp`, `tests/ui/test_ui_viz_and_ux.cpp`, `docs/Stability-Audit.md`)**:
  - Added `DifferentialGrid::resetWatchValues(int rankCount)` to preserve configured watch expression columns while resizing/clearing rank rows and resetting column consensus buckets.
  - Updated `clearAllInspectionDocks()` to invoke `VariablesDockWidget::clear()` and `DifferentialGrid::resetWatchValues(0)`, called `clearAllInspectionDocks()` on natural `allExited` in `MainWindowExecution.cpp`, and cleared `VariablesDockWidget::m_lastRankStates` inside `setCoordinator()` and `clear()`.
  - Added headless UI regression test `TestMainWindowUI::testSessionTransitionDifferentialGridAndVariablesReset`.
- **Synchronize Execution PC Highlights, Breakpoints, Inline Ghosts, & Theme Reloads Across All Tabs and Split Panes (`EditorTabManager.{hpp,cpp}`, `SourceCodeView.hpp`, `MainWindowDebugger.cpp`, `MainWindowExecution.cpp`, `MainWindowInspection.cpp`, `MainWindowLifecycle.cpp`, `MainWindowNavigation.cpp`, `MainWindowPerspectives.cpp`, `tests/ui/test_ui_aux.cpp`, `docs/Stability-Audit.md`)**:
  - Added `EditorTabManager::viewsForFile(const QString&)`, `EditorTabManager::clearAllExecutionLines()`, and `EditorTabManager::mergeInlineVariableValue(...)`, and mirrored breakpoint toggles and metadata changes across sibling primary/split views in `EditorTabManager::wireEditorView()`.
  - Updated continue, stop, natural exit, disassembly fallback, and rank-stop handlers to clear or synchronize execution PC markers across all open tabs and `m_secondaryEditorView`, and routed `applyTypographySettings()` and `propagateThemeToAllWidgets()` through `EditorTabManager::rehighlightAllTabs()`.
  - Added headless UI regression test `TestMainWindowUI::testMultiTabSplitExecutionPcGhostsBreakpointsAndThemeSync`.
- **Fix `Alt+B` Under GDB/DAP, Register All 13 `MainWindow` Shortcuts in `ShortcutManager`, & Pass `Ctrl+A..Z` Chords to `TerminalDockWidget` (`ShortcutManager.{hpp,cpp}`, `MainWindow.cpp`, `MainWindowCohesion.cpp`, `MainWindowBinaryNav.cpp`, `MainWindowLifecycle.cpp`, `TerminalDockWidget.cpp`, `tests/ui/test_ui_capture.cpp`, `docs/Stability-Audit.md`)**:
  - Routed `debug.toggle_breakpoint` (`Alt+B`) through `ShortcutManager::EditorToggleBreakpointHook` (`SourceCodeView::toggleBreakpoint(...)`) so `Alt+B` toggles the source gutter marker, persistent breakpoint store, and active GDB/DAP backend uniformly.
  - Registered all 13 standalone `MainWindow` shortcuts (`F1`, `Alt+1..8`, `Ctrl+M`, `Alt+Left/Right`, `Ctrl+Shift+F`) in `ShortcutManager` and marked synced menu `QAction` bindings with `isMenuAction = true`.
  - Updated `TerminalDockWidget::eventFilter()`, `MainWindow::eventFilter()`, and `ShortcutManager::handleKeyPress()` to pass plain `Ctrl+A..Z` terminal control chords to `TerminalDockWidget` when focused, and changed `TerminalDockWidget::clearTerminal()` to send `"\x0c"` (`m_lastClearSentFormFeed = true`).
  - Added headless UI regression test `TestMainWindowUI::testAltBGdbBreakpointRegisteredShortcutsAndTerminalCtrlChords`.
- **Bind Mid-Session Tabs/Splits via `sourceViewCreated` & Deduplicate `CallStackDockWidget` Context Menu (`MainWindowDebugger.cpp`, `MainWindowCohesion.cpp`, `EditorTabManager.cpp`, `CallStackDockWidget.{hpp,cpp}`, `tests/ui/test_ui.cpp`, `docs/Stability-Audit.md`)**:
  - Centralized per-`SourceCodeView` debugger signal wiring in `MainWindow::bindSourceCodeViewSignals(SourceCodeView*)` connected to `EditorTabManager::sourceViewCreated` (emitted for both primary tabs and `m_secondaryEditorView` in `splitEditor()`), ensuring mid-session tabs and split panes receive `breakpointOptionsChanged`, `runToCursorRequested`, `jumpToLineRequested`, `breakpointEnabledToggled`, `temporaryBreakpointInserted`, `breakpointCommandsChanged`, and `sourceLineSelected` immediately.
  - Integrated `Force Early Return...` (`#callStackForceEarlyReturnAction`) directly into `CallStackDockWidget::createContextMenuForRow()` via `CallStackDockWidget::forceEarlyReturnRequested(int frameLevel)` and removed the duplicate external `customContextMenuRequested` handler on `#callStackTable`.
  - Added headless UI regression test `TestMainWindowUI::testMidSessionTabSplitSignalBindingAndCallStackMenu`.
- **Use Font-Metric Control Heights & Clamp Dialogs/Popups to Screen Geometry (`PreferencesDialog`, `PreferencesDialogChrome`, `ProjectWizard`, `ArrayPlotDialog`, `PointerGraphDialog`, `ConditionalBreakpointDialog`, `LspCompletionPopup`, `tests/ui/test_ui_aux.cpp`, `docs/Stability-Audit.md`)**:
  - Replaced rigid `setFixedHeight(24/26)` calls and QSS `max-height` caps across `PreferencesDialog`, `ProjectWizard`, `ConditionalBreakpointDialog`, `ArrayPlotDialog`, and `PointerGraphDialog` with font-metric-aware `setMinimumHeight(std::max(24, fontMetrics().height() + 8))`.
  - Wrapped `ProjectWizard` Page 2 (`MPI Settings`) in a frameless `QScrollArea` (`#wizardMpiScrollArea`), enabled `Qt::ScrollBarAsNeeded` horizontally in `PreferencesDialog`, balanced `ArrayPlotDialog`'s control rows, and clamped `PointerGraphDialog`, `ArrayPlotDialog`, and `LspCompletionPopup` (with above-cursor flip near the bottom screen edge) to `QScreen::availableGeometry()`.
  - Added headless UI regression test `TestMainWindowUI::testFontMetricControlHeightsAndScreenClamping`.
- **Make Multi-Rank `smaps` Profiling Async, Fix Fortran/Z-Slice Hover Indexing, & Key `VariableTreeModel` by Full Expression Path (`MemoryProfilerWidget`, `MemoryProfilerChart.cpp`, `ProcSmapsCollector`, `ArrayPlotCanvas`, `VariableTreeModel`, `tests/ui/test_ui_workflows.cpp`, `docs/Stability-Audit.md`)**:
  - Offloaded multi-rank `MemoryProfilerWidget::refreshAllRanks()` onto `QtConcurrent::run` (`ProcSmapsCollector::collectMergedEntriesForPids()`) guarded by `QPointer` and generation tokens, and batched `addr2line` lookups once per module under a thread-safe symbol cache.
  - Capped `ArrayPlotCanvas::paintRankLegend()` to `8` ranks plus a `"+N more"` summary row and routed 2D heatmap hover coordinate lookup through `TensorSliceTableModel::computeLinearIndex(...)` for Fortran column-major and `Z > 0` slices.
  - Updated `VariableTreeModel` (reducing `VariableTreeModel.cpp` below `800` lines) to parse `-stack-list-variables`, `-var-create`, and `-var-list-children` via `gridlock::mi` balanced-brace tuple helpers, key `m_previousValues` by full expression path (`buildExpressionPath(node)`), and emit scoped `dataChanged(...)` instead of bare `layoutChanged()`.
  - Added regression test `TestMainWindowUI::testAsyncProfilerFortranHoverAndVariableTreePathKeys`.
- **Bound `GdbConsoleWidget` Log Ring Buffer & Debounce Filter Rebuilds (`GdbConsoleWidget`, `tests/ui/test_ui.cpp`, `docs/Stability-Audit.md`)**:
  - Replaced unbounded `GdbConsoleWidget::m_logs` with a `std::deque<LogEntry>` ring buffer capped at `20,000` entries and `16 MiB` total footprint, truncating individual stored MI lines longer than `8,192` characters with `... [truncated]`.
  - Debounced `#gdbConsoleFilterEdit` on a `120 ms` single-shot `QTimer` and updated `applyFilter()` to scan backward and render at most the newest `5,000` matching lines inside `setUpdatesEnabled(false/true)`.
  - Added headless UI regression test `TestMainWindowUI::testGdbConsoleRingBufferCapAndDebouncedFilter`.
- **Resolve Light-Theme Contrast & Add `Q_INVOKABLE reloadStyle()` Across Console/Manual/Profiler Widgets (`MpiNetworkLogWidget`, `MpiDiagnosticsWidget`, `GdbConsoleWidget`, `ExpressionEvaluatorWidget`, `ReferenceManualWidget`, `MemoryProfilerWidget`, `MainWindowCohesion.cpp`, `MainWindowPerspectives.cpp`, `tests/ui/test_ui.cpp`, `docs/Stability-Audit.md`)**:
  - Removed hardcoded dark-slate `#16181d` / `#21252b` / `#1e222a` / `#d7dae0` widget stylesheets and resolved header, viewport, badge, and table cell colors dynamically from `ThemeManager::paletteForTheme(...)` so light themes (`daylight_light`, `catppuccin_latte`, `solarized_light`, `one_light`) maintain `>= 4.5:1` readability.
  - Exposed `Q_INVOKABLE void reloadStyle()` on `MpiNetworkLogWidget`, `MpiDiagnosticsWidget`, `GdbConsoleWidget`, `ExpressionEvaluatorWidget`, `ReferenceManualWidget` (`DocsetViewerWidget` / `ManPageViewerWidget`), and `MemoryProfilerWidget`, and wired bottom-console style propagation in `MainWindow::propagateThemeToAllWidgets()`.
  - Added headless UI regression test `TestMainWindowUI::testLightThemeContrastAndConsoleReloadStyle`.
- **Preserve `.gridlock/workspace.toml`, Fix DAP `QtConcurrent` UAF / `MemView` Reentrancy, & Harden Slurm Staging + CI (`SessionManager`, `ConfigManager`, `DapCoordinator`, `MainWindowInspection`, `LocalSlurmBackend`, `tests/hpc/fixtures/`, `.github/workflows/ci.yml`, `docs/Stability-Audit.md`)**:
  - Updated `SessionManager::saveSession()` to parse and merge `[workspace]` keys into existing `.gridlock/workspace.toml` tables (preserving `[breakpoints]`, `[appearance]`, `[debugger]`, `[ui]`, and custom sections) and write atomically via `QSaveFile`, and upgraded `ConfigManager::saveGlobalConfig()` to `QSaveFile`.
  - Unified `behavior/confirm_quit` onto `ConfigManager::confirmQuitEnabled()` / `setConfirmQuitEnabled()` (`QSettings::IniFormat`) across `BehaviorSettingsPage`, `PreferencesDialog`, and `MainWindow::closeEvent()`.
  - Replaced raw `this` capture in `DapCoordinator`'s detached `QtConcurrent::run` heatmap read with `QPointer<DapCoordinator>` + `Qt::QueuedConnection` (`dispatchAsyncHeatmapRead()`), and replaced both nested `QEventLoop::exec()` loops in `MainWindowInspection.cpp` with `QPointer<MainWindow>` + request-token guarded async continuations.
  - Added `LocalSlurmBackend::pruneOldStagingDirectories(..., 10)` and simultaneous `QTcpServer` `127.0.0.1:0` ephemeral port probing (`allocateEphemeralLocalPorts()`) for SSH `-L` forwards.
  - Added golden GDB/MI3 replay fixtures (`tests/hpc/fixtures/`) wired into `TestMiParser::testGoldenMiFixtureReplay` and a `minimal-hpc-headless` (`-Dsql=disabled -Dsvg=disabled -Dqtermwidget=disabled` + `readelf -d`) CI workflow in `.github/workflows/ci.yml`.
- **Eliminate 256-Rank `O(R^4)` Deadlock Broadcast Storm and `O((R * W)^2)` Grid/CFG Bottlenecks (`DeadlockAnalyzer`, `MpiDiagnosticsWidget`, `MpiNetworkLogWidget`, `DifferentialGrid`, `ServerRackView`, `DisassemblyView`, `tests/hpc/test_mi_parser.cpp`, `docs/Stability-Audit.md`)**:
  - Added canonical cycle rotation (`canonicalizeCycle`, `canonicalCycleSignature`, `analyzeWaitGraph`) and per-rank stall-state deduplication in `DeadlockAnalyzer` so `256`-rank wait cycles emit `1` canonical cycle and `O(R)` state transitions instead of `32,896` quadratic broadcasts.
  - Deduplicated per-rank `DEADLOCK` / `COLL_MISMATCH` log rows in `MpiDiagnosticsWidget` and updated `MpiNetworkLogWidget` with a `4,096`-row ring buffer cap (`kMaxLogRows = 4096`), `O(1)` per-row filter evaluation on insert, coalesced `scrollToBottom()`, and `50 ms`-debounced `setUpdatesEnabled(false/true)` filter refreshes.
  - Optimized `DifferentialGrid` to `O(R * W)` incremental `QHash<QString, int>` column consensus with `O(1)` column lookup and batched updates, and coalesced `ServerRackView::ranksUpdated`, `DisassemblyView::setSelectedRank()`, and `DisassemblyView::scheduleCfgRebuild()` (`16 ms`, skipping unchanged/hidden rebuilds and hoisting instruction regexes to `static const`, reducing `DisassemblyAnalysis.cpp` below `800` lines).
  - Added `256`-rank regression test `TestMiParser::testHighRankDeadlockDeduplicationGridAndCfgCoalescing`.
- **Fix Catchpoint ID Collisions, MI Quoting Safety, and 64-Bit `ArrayPlotDialog` Bounds (`SignalCatchpointDialog`, `GdbRankCoordinator`, `GdbRankCommands`, `GdbMiParser`, `ArrayPlotDialog`, `tests/hpc/test_mi_parser.cpp`, `docs/Stability-Audit.md`)**:
  - Added `GdbRankCoordinator::buildSanitizedCatchpointCommand()` and `isValidSignalName()` to validate regexes via `QRegularExpression`, reject empty syscall filter lists and control/injection characters, validate syscall tokens against `^[A-Za-z0-9_]+$`, and quote/escape MI catchpoint regex arguments safely.
  - Replaced synthetic sequential `m_nextCatchpointId` deletion with per-rank real GDB breakpoint number mapping captured from tokenized `^done,bkpt={number="N"}` and `=breakpoint-created,bkpt={number="N",type="catchpoint"}` records so `removeCatchpoint()` never deletes user breakpoint `#1`.
  - Added inline catchpoint validation error feedback in `SignalCatchpointDialog` and prevented invalid or rejected catchpoints from being appended locally.
  - Replaced unchecked 32-bit `totalBytes` multiplication in `ArrayPlotDialog::refreshPlot()` with overflow-checked 64-bit `ArrayPlotDialog::computeCheckedPlotReadBytes()` enforcing a `32 MiB` live-plot cap with status warnings, and guarded `GdbRankCoordinator::readMemory()` and `sendPluginMemoryRead()` against `length <= 0` or `> 32 MiB`.
  - Added unit tests `TestMiParser::testCatchpointSanitizationAndRealBreakpointIds` and `TestMiParser::testArrayPlot64BitOverflowAndReadMemoryCap`.
- **Stage Preferences, Breakpoint, and Remote-Attach Edits Until Apply/OK (`AppearanceSettingsPage`, `PreferencesDialog`, `KeybindingsSettingsPage`, `ShortcutItemDelegate`, `TerminalDocsetsPages`, `ConditionalBreakpointDialog`, `AttachProcessDialog`, `tests/ui/test_ui_workflows.cpp`, `docs/Stability-Audit.md`)**:
  - Snapshotted the active `ThemeManager` theme ID in `AppearanceSettingsPage` on open and on **Apply**, switched live theme preview to non-persisting `ThemeManager::applyTheme(themeId, false)`, and overrode `PreferencesDialog::reject()` to roll back previewed themes on **Cancel**.
  - Removed immediate `ShortcutManager::setShortcutForAction(..., true)` and `resetAllToDefaults(true)` writes from `ShortcutItemDelegate` and `KeybindingsSettingsPage`, staging edits, conflict clearances, **Clear Shortcut**, and **Reset Defaults** until `applyPendingChanges()` commits on **Apply**/**OK**.
  - Staged `DocsetSettingsPage` **Browse...** and **Auto-Detect Zeal Docsets** changes in UI state with read-only directory preview, committing to `DocsetManager` only in `applySettings()` on **Apply**/**OK**.
  - Deferred `ConditionalBreakpointDialog` `breakpointEnabledToggled` emission and `default_bp_suspend_scope` persistence until `accept()`, and restricted `AttachProcessDialog` `RemoteTargetDialogState` / `QSettings` persistence to `done(QDialog::Accepted)`.
  - Added headless UI regression coverage (`TestMainWindowUI::testDialogCancelRollbackAndApplyStaging`) verifying both **Cancel** rollback and **Apply**/**OK** commit behavior across all three dialogs.
- **Eliminate Synchronous GUI-Thread `QProcess::waitForFinished` Freezes & Duplicate Build Race (`MainWindow.cpp`, `MainWindowBuild.cpp`, `MainWindowNavigation.cpp`, `MpiLauncherCommandBuilder.hpp`, `ProjectWizard.cpp`, `tests/ui/test_ui_workflows.cpp`, `docs/Stability-Audit.md`)**:
  - Rendered **Help -> About GridLock** immediately from compiled `Version::getString()` instead of running blocking `git ls-remote` on the GUI thread.
  - Converted single-file target compilation (`MainWindow::ensureTargetBinaryCompiledAsync`) and tutorial launch compilation (`MainWindow::onTutorialLaunchRequested`) to parented async `QProcess*` execution with live output streaming and removed the duplicate competing compile from `buildTargetWorkflow()`.
  - Guarded `MpiLauncherCommandBuilder::detectFamilyForBinary()` so timed-out or non-zero `mpirun --version` probes never poison the cache, added `MpiLauncherCommandBuilder::warmCacheAsync()` via `QtConcurrent::run`, and wired non-blocking cache pre-warming into `ProjectWizard`.
  - Added `TestMainWindowUI::testAsyncBuildAboutDialogAndLauncherProbeCache` verifying timeout/non-zero cache immunity, async pre-warming, instant About dialog rendering, and async target compilation.
- **Flush Modified Editor Tabs Before Target Compilation (`MainWindow.hpp`, `MainWindowBuild.cpp`, `tests/ui/test_ui_workflows.cpp`, `docs/Stability-Audit.md`)**:
  - Added `MainWindow::flushModifiedEditorsBeforeBuild()` calling `EditorTabManager::saveAllModifiedTabs()` (and aborting cleanly if any untitled or read-only modified buffer cannot be saved) at the entry of `ensureTargetBinaryCompiled()`, `buildTargetWorkflow()`, and `rebuildTargetWorkflow()` before mtime comparisons or build commands run.
  - Added `TestMainWindowUI::testAutoSaveModifiedTabsBeforeCompilation` verifying dirty-tab auto-save, fresh recompilation of modified sources, and clean abort on read-only save failure.
- **Guard Unsaved Editor & Split Buffers Across Workspace Switches, Split Re-Orientation & Plugin Self-Restart (`EditorTabManager`, `MainWindowBuild`, `MainWindowPlugins`, `PluginSettingsPage`, `tests/ui/test_ui_workflows.cpp`, `docs/Stability-Audit.md`)**:
  - Gated `MainWindow::switchWorkspaceDirectory()`, the status-bar **Restart GridLock Now** button, and `PluginSettingsPage::triggerRestartNow()` with `EditorTabManager::confirmCloseAllModifiedTabs()` so unsaved edits cannot be silently discarded.
  - Updated `EditorTabManager::splitEditor()` to prompt via `promptUnsavedDecision()` before replacing a modified secondary split pane and to seed companion `.hpp`/`.cpp` splits from any already-open tab's in-memory text and modified state instead of stale disk bytes.
  - Added `TestMainWindowUI::testUnsavedBufferGuardsAcrossWorkspaceSplitAndRestart` verifying workspace switch cancellation, companion-tab seeding, split re-orientation Save/Cancel handling, and restart confirmation.
- **Prevent `Qt::WA_DeleteOnClose` + `exec()` Use-After-Free in `Manage Plugins...` and `openPreferences()` (`MainWindowPlugins.cpp`, `MainWindowNavigation.cpp`, `tests/ui/test_ui_plugins.cpp`, `docs/Stability-Audit.md`)**:
  - Replaced heap `new PreferencesDialog(this)` + `Qt::WA_DeleteOnClose` + `dlg->exec()` with stack-allocated `PreferencesDialog dlg(this); dlg.exec();` in both **Tools -> Plugins -> Manage Plugins...** and `MainWindow::openPreferences()`, eliminating dialog destruction while `exec()` is unwinding on close.
  - Added headless UI regression test `TestMainWindowUI::testManagePluginsDialogCleanCloseNoUaf` verifying clean modal close and stack destruction for both entry points.

### Added
- **GDB Reference, Cheat Sheet & Learning Directory (`docs/GDB-Reference.md`, `README.md`)**:
  - Added a concise GDB command reference mapped to GridLock's UI and console workflows (compilation flags, execution/breakpoints, call stacks/threads, memory/disassembly, reverse debugging/checkpoints, and MPI tips) alongside curated links to official GNU GDB manuals and YouTube tutorials.
- **Implementation-Aware MPI Launcher Presets & Raw-Flags Escape Hatch (`MpiLauncherCommandBuilder`, `GdbRankCoordinator`, `ProjectWizard`, `DebuggerSettingsPage`, `ConfigManager`, `tests/ui/test_ui_capture.cpp`)**:
  - Added `MpiLauncherCommandBuilder` supporting `Auto` (cached `mpirun --version` classification for OpenMPI/OpenRTE/PRRTE vs. MPICH Hydra/Intel MPI), `OpenMPI`, `MPICH / Intel MPI` (`-n`, `-f`, `-ppn 1`, `-l`, omitting `--oversubscribe`), and `Custom` (raw flags only without injected OpenMPI/Hydra switches).
  - Exposed **Launcher Family** selectors in `ProjectWizard` (with live command preview and optional hostfile) and **Preferences -> Debugger**, persisted under `debugger/mpi_launcher_family` in `QSettings`.
- **Opt-In User `.gdbinit` / Python Pretty-Printer Loading (`ConfigManager`, `DebuggerSettingsPage`, `PreferencesDialog`, `GdbRankCoordinator`, `tests/core/test_config.cpp`, `tests/ui/test_ui_capture.cpp`)**:
  - Added a persisted `DebuggerSettings::loadUserGdbInit` setting (default `false` in `QSettings` under `debugger/load_user_gdbinit`) and a **Load user .gdbinit / Python pretty-printers** checkbox in **Preferences -> Debugger** with a tooltip documenting the `--nx` safety default.
  - Routed all GDB launch and attach invocations in `GdbRankCoordinator` through `GdbRankCoordinator::buildGdbBaseArgs(bool loadUserGdbInit)` so `--nx` remains enabled by default and is omitted only when explicitly opted in.
- **Sanitized GDB/MI Session Trace Recorder & Export (`GdbMiTranscriptRecorder`, `GdbRankCoordinator`, `MainWindow`, `CliParser`, `main.cpp`, `tests/hpc/test_mi_parser.cpp`, `tests/ui/test_ui_plugins.cpp`)**:
  - Added a thread-safe bounded ring buffer (`4,096` lines / `2 MiB`) recording timestamped `[rank N] ->` / `[rank N] <-` GDB/MI traffic alongside GridLock, Qt, GDB, and MPI launcher metadata, with a deterministic sanitizer that redacts home/work/scratch user directories, usernames, hostnames, and `-gdb-set environment` values while preserving exact MI syntax for unit-test fixtures.
  - Added **Tools -> Export Sanitized GDB/MI Trace...** in `MainWindow` and `--export-mi-trace <file>` on the CLI.
- **Hybrid MPI + OpenMP Fortran Debugging Tutorial & Example (`docs/Tutorial-Fortran-OpenMP.md`, `tutorial/stencil_omp.f90`, `meson.build`, `MainWindow`, `SearchEverywhereEngine`)**:
  - Added a runnable 2D `4 x 6` column-major Fortran MPI + OpenMP stencil example (`gfortran` / `ifx`) in `tutorial/stencil_omp.f90` with an optional Meson `stencil_omp_bin` target, in-app `TARGET:` / Search Everywhere registration, coordinate-encoded state (`rank * 1000 + j * 100 + i`), and a complete tutorial covering multi-rank + OpenMP thread navigation, `set scheduler-locking on/off`, 1-based Fortran slices, and column-major `ArrayPlotDialog` inspection.
- **Fortran (`gfortran` / `ifx`) Frame Detection, 1-Based Slicing & Column-Major Inspection (`LanguageExpressionHelper`, `GdbRankCoordinator`, `GdbMiParser`, `GdbRankInspection`, `ArrayPlotDialog`, `ArrayPlotCanvas`, `TensorSliceTableModel`, `PluginHostBridge`)**:
  - Added per-rank `SourceLanguage` tracking (`Unknown`, `C`, `Cpp`, `Fortran`) resolved from GDB/MI `-gdb-show language` and frame filename extensions (`.f`, `.for`, `.f90`, `.f95`, `.f03`, `.f08`, `.F90`), automatically refreshed on stops/frame switches and cleared on resume.
  - Added `LanguageExpressionHelper.hpp` for Fortran 1-based inclusive slice formatting (`vec(1:16)`, `mat(2:5, 1:4)`), Fortran base-address evaluation (`&(arr)` without C `[0]` subscripting), GDB Fortran array type/bounds parsing (`real(kind=8) (10,20)`, `integer(kind=4) (0:9,1:5)`), generalized N-D column-major vs. row-major indexing, and contiguous-range resolution in `PluginHostBridge`.
  - Updated `ArrayPlotDialog`, `ArrayPlotCanvas`, and `TensorSliceTableModel` to display a live `Fortran (1-based, column-major)` / `C/C++ (0-based, row-major)` badge, switch offset spinboxes and table headers to 1-based bounds on Fortran frames, parse Fortran `(start:end)` and `(r1:r2, c1:c2)` slices, and render 2D heatmaps and tensor tables in column-major order.

### Changed
- **Async Debounced Breakpoint Completion & Cancellable Background Workspace Scans (`ClangdLspClient`, `ConditionalBreakpointDialog`, `LspCompletionPopup`, `SearchEverywhereEngine`, `CommandPaletteDialog`, `ProjectSettingsDialog`, `meson.build`, `tests/ui/test_ui_workflows.cpp`, `docs/Stability-Audit.md`)**:
  - Added `ClangdLspClient::cancelRequest()`, `cancelCompletionSeq()`, and non-blocking `requestVirtualCompletionAsync()`, extracted `LspCompletionPopup.cpp`, and switched `ConditionalBreakpointDialog` from synchronous per-keystroke `completeDetailedAtLine()` to `100 ms`-debounced async completion with `$/cancelRequest` cancellation.
  - Added `std::atomic<uint64_t>` generation-cancellable workspace file scanning and text grep in `SearchEverywhereEngine`, offloaded `CommandPaletteDialog` file indexing and `120 ms`-debounced `/text` scans onto `QtConcurrent::run` + `QFutureWatcher` (cancelling stale scans on keystroke or close), and moved `ProjectSettingsDialog` recursive binary discovery off the GUI thread.
  - Added `TestMainWindowUI::testAsyncSearchCancellationLspCancelAndProjectBinaries` covering generation cancellation, LSP request cancellation, and async Project Settings binary discovery.
- **Subdirectory Organization, Header Fan-Out Slimming & Dead/Spliced-File Cleanup (`src/core/lsp/`, `src/core/binary/`, `src/ui/mainwindow/`, `SpackManager`, `SourceCodeTypes.hpp`, `SourceCodeViewGutter.cpp`, `MainWindow.hpp`, `tests/ui/test_ui_workflows.cpp`, `meson.build`, `docs/Stability-Audit.md`)**:
  - Eliminated the last `#include "*.cpp"` translation-unit splices (`MainWindowWorkspace.cpp` `#include "widgets/HpcConsoleWidget.cpp"` and `tests/ui/test_ui_aux.cpp` `#include "../../src/core/utils/CliParser.cpp"`), relocated `QWidget`-derived `SpackManager.{hpp,cpp}` out of `src/core/managers/` into `src/ui/widgets/`, and removed dead `src/ui/widgets/HoverWidget.{hpp,cpp}`.
  - Organized `ClangdLsp*` into `src/core/lsp/`, `ElfBinary*` into `src/core/binary/`, and all `16` `MainWindow*` shell partials into `src/ui/mainwindow/`, and added missing module `README.md` indexes across `src/core/plugins/`, `src/core/lsp/`, `src/core/binary/`, `src/ui/mainwindow/`, `src/backend/`, `src/ui/shaders/`, `src/ui/tutorial/`, and `src/ui/utils/`.
  - Slimmed `SourceCodeView.hpp` from `880` to `651` lines via `SourceCodeTypes.hpp` and `SourceCodeViewGutter.cpp`, pruned heavy widget/ELF/`ProcessScanner` includes from `MainWindow.hpp`, and split workflow tests out of `test_ui.cpp` (`857` -> `688` lines) and `test_ui_aux.cpp` (`865` -> `742` lines) into `tests/ui/test_ui_workflows.cpp`.
- **Architectural Decomposition of Mixed-Responsibility Modules (`ProjectSettingsDialog`, `NewProjectDialog`, `AboutDialog`, `AttachProcessDialog`, `RemoteTargetConfig`, `ProcessScanner`, `ProcSmapsCollector`, `GridlockMemtrackSource`, `MemoryProfilerWidget`, `SlurmScriptBuilder`, `LocalSlurmBackend`, `meson.build`, `docs/Stability-Audit.md`)**:
  - Unbundled `NewProjectDialog`, `AboutDialog`, and shared `ProjectDialogStyle.hpp` out of `ProjectSettingsDialog.{hpp,cpp}`, deleted the superseded duplicate `AttachProcessDialog` class, and removed the `#define AttachProcessDialog proc_attach::AttachProcessDialog` ODR macro workaround from `src/ui/dialogs/debugger/AttachProcessDialog.{hpp,cpp}` (bringing `ProjectSettingsDialog.cpp` from `807` down to `423` lines).
  - Extracted `RemoteTargetSpec`, `RemoteTargetDialogState`, endpoint range expansion, and `remote.toml` preset I/O into `src/core/hpc/system/RemoteTargetConfig.{hpp,cpp}` with forwarding wrappers in `ProcessScanner.hpp`, removing `<toml++/toml.hpp>` from `ProcessScanner.cpp`.
  - Extracted the embedded C `LD_PRELOAD` allocator interposer (`GridlockMemtrackSource.hpp`) and `/proc/<pid>/smaps` + TSV + `addr2line` collector (`ProcSmapsCollector.{hpp,cpp}`) out of `MemoryProfilerWidget.cpp` into `src/core/hpc/analysis/`.
  - Extracted stateless `#SBATCH` rank inference, `gdbserver` wrapper formatting, staged batch script synthesis, and compute-node rank endpoint mapping out of `LocalSlurmBackend.cpp` into `src/core/hpc/system/SlurmScriptBuilder.{hpp,cpp}`.
- **Core/UI Decoupling, `ConfigManager` `toml++` Pimpl & Layered Meson Static Libraries (`DebugCommands`, `ShortcutManager`, `ConfigManager`, `ConfigTomlState`, `MainWindow`, `meson.build`, `tests/hpc/test_coordinator.cpp`, `tests/dap/test_dap_commands.cpp`, `docs/Stability-Audit.md`)**:
  - Replaced direct `MainWindow` / `SourceCodeView` `#include`s in `DebugCommands` and `ShortcutManager` with UI-decoupled host callbacks (`LaunchCallback`, `TerminateCallback`, and `ShortcutManager::HostHooks`), eliminating all inverted `src/core/ -> src/ui/` header dependencies and removing fake `MainWindow::startDebuggingSession` linker stubs from `test_coordinator.cpp` and `test_dap_commands.cpp`.
  - Moved `ConfigManager`'s `toml::table` storage behind a private `ConfigTomlState` Pimpl (`src/core/managers/ConfigTomlState.hpp`), removing `<toml++/toml.h>` from `ConfigManager.hpp` across all downstream translation units.
  - Refactored `meson.build` into four layered internal static libraries (`gridlock_core`, `gridlock_hpc`, `gridlock_plugins`, `gridlock_ui`) with once-per-layer Qt MOC generation so shared sources are compiled once and linked cleanly across `gridlock` and all 24 headless test suites.
- **Eliminated Out-of-Parser Raw GDB/MI Call Sites (`DeadlockAnalyzer`, `PluginHostBridge`, `DebugCommands`, `GdbRankCoordinator`, `GdbMiParser`, `tests/core/test_advanced_features.cpp`, `docs/Stability-Audit.md`)**:
  - Routed `DeadlockAnalyzer` exclusively through `GdbRankCoordinator::requestStackAndThreads` and `IBackendCoordinator::stackTraceUpdated`, removing untokenized `-stack-list-frames 0 3` writes and raw `gdbOutputReceived` frame scraping.
  - Added tokenized `GdbRankCoordinator::requestPluginTypeQuery` / `pluginTypeReady` parsed via `GdbMiParser` with automatic `-var-delete` cleanup, removing direct `-var-create`/`-var-delete` and regex scraping from `PluginHostBridge`.
  - Moved `LaunchCommand` `SIGFPE` trapping in `DebugCommands` onto polymorphic `IBackendCoordinator::setSignalDisposition("SIGFPE", true, true, false)`.
- **Beta Status Notice & `v1.0` Stabilization Focus (`README.md`)**:
  - Added a high-visibility **Beta Status (`0.9.x` / `0.10.x`)** notice near the top of `README.md` inviting cluster feedback and sanitized GDB/MI traces, and aligned the Roadmap section with the current stabilization focus toward `v1.0`.
- **Optional `Qt6::Sql` Meson Feature for Minimal Headless Cluster Builds (`meson_options.txt`, `meson.build`, `DocsetManager`, `TerminalDocsetsPages`, `tests/core/test_docset.cpp`, `docs/Stability-Audit.md`)**:
  - Added the `-Dsql=auto|enabled|disabled` Meson feature option gating `Qt6::Sql` (`GRIDLOCK_HAS_QT_SQL`) so minimal HPC builds without `qt6-qtsql` compile and pass all tests cleanly.
  - Guarded SQLite `.docset` indexing in `DocsetManager` behind `GRIDLOCK_HAS_QT_SQL` while preserving built-in offline MPI/ABI/x86_64/man-page manuals and surfacing a clear disabled-state status message in Preferences -> Docsets.
- **Unified `ClangdLspClient` Architecture & Retirement of Duplicate `LspCoordinator` (`ClangdLspClient`, `ClangdLspNavigation`, `ClangdLspTextHelpers`, `EditorTabManager`, `MainWindow`, `meson.build`, `tests/hpc/test_lsp.cpp`, `docs/Stability-Audit.md`)**:
  - Retired `src/core/hpc/lsp/LspCoordinator.{hpp,cpp}` and consolidated all `clangd` process management, `JsonRpcFramer` bounded framing, `compile_commands.json` discovery and explicit override (`setCompileCommandsDir`), `didOpen`/`didChange`/`didClose` document synchronization (wired into `EditorTabManager` tab close), async hover (`requestHoverAsync` / `hoverResultReceived`), diagnostics, completion, navigation, missing-binary pre-check (`resolveClangdExecutable`), bounded `m_completedResponses` cache eviction, and unexpected-exit crash recovery into the single canonical `ClangdLspClient`.
  - Extracted stateless path, hover Markdown, `WorkspaceEdit`, and lexical fallback helpers into `ClangdLspTextHelpers.hpp`, bringing `ClangdLspNavigation.cpp` from `854` to `686` lines (strictly below the `800`-line file ceiling) and expanding `tests/hpc/test_lsp.cpp` to verify single-process document lifecycle, missing-binary degradation, and crash recovery.
- **Streamlined `README.md` Landing Page & `docs/Gallery.md` (`README.md`, `docs/Gallery.md`)**:
  - Restructured `README.md` into a scannable 12-section landing page (~1,300 words) with compact `flat-square` badges, a 10-row user-facing capability matrix (removing internal C++ class names), 6 primary differentiating screenshots plus a collapsible secondary gallery, supported languages/backends table, collapsible source build instructions, and a 3-group categorized documentation directory, moving extended captures into `docs/Gallery.md`.
- **Contribution Standards, PR Checklist & Bug Report Trace Template (`CONTRIBUTING.md`, `.github/pull_request_template.md`, `.github/ISSUE_TEMPLATE/bug_report.yml`, `README.md`, `docs/Stability-Audit.md`)**:
  - Updated `CONTRIBUTING.md`, `.github/pull_request_template.md`, and `.github/ISSUE_TEMPLATE/bug_report.yml` to enforce the reproducer-first sanitized GDB/MI trace policy for cluster/hardware bug reports, mandatory regression tests (`QT_QPA_PLATFORM=offscreen meson test`), small auditable single-concern diffs, the `< 800`-line C++ file ceiling, and frozen C ABI (`gridlock_plugin_init_v1`) compatibility rules.
- **Pruned Qt6 Dependencies, Optional `Qt6::Svg` Feature & Optional MPI Tutorial Targets (`meson.build`, `meson_options.txt`, `PointerGraphDialog`, `docs/Stability-Audit.md`)**:
  - Removed unused `Qt6::Qml` and `Qt6::OpenGLWidgets` modules from `meson.build` and moved `Qt6::Test` strictly to the test targets so the `gridlock` binary no longer requires test or QML/OpenGL packages on minimal HPC cluster images.
  - Added the `-Dsvg=auto|enabled|disabled` Meson feature option gating `Qt6::Svg` (`GRIDLOCK_HAS_QT_SVG`) with a clean PNG-only fallback in `PointerGraphDialog`, resolved the `Qt-Advanced-Stylesheets` Meson sandbox include warning, and made the `mpicc`/`mpicxx` tutorial targets optional (`required: false`).

### Fixed
- **LSP Crash-Restart Backoff, `lldb-dap` Binary Pre-Check & DAP Request Timeouts (`ClangdLspClient`, `DapCoordinator`, `tests/hpc/test_lsp.cpp`, `tests/dap/test_dap_lifecycle.cpp`, `docs/Stability-Audit.md`)**:
  - Added rolling-window (`60 s`) exponential crash-restart backoff (`500 ms -> 1 s -> 2 s -> 4 s`), `30 s` healthy-uptime counter reset, and a 3-crash circuit breaker in `ClangdLspClient` emitting `serverStatusWarning("clangd disabled after repeated crashes; use Restart LSP to retry")` with explicit `start()` / `restart()` recovery.
  - Added `DapCoordinator::resolveAdapterExecutable` pre-launch executable verification across `startAdapter`, `validateLaunchEnvironment`, `launchParallelSession`, and `attachToProcess` so missing or non-executable `lldb-dap` binaries fail immediately without spawning a process or leaving session state half-initialized.
  - Added per-request deadline tracking and periodic timeout sweeping (`15,000 ms` default, configurable via `setRequestTimeoutMs`) in `DapCoordinator` so unanswered `initialize`, `launch`, `attach`, `stackTrace`, `variables`, or `evaluate` requests expire cleanly, invoke timeout callbacks/signals (`requestTimedOut`, `errorOccurred`, `sessionErrorOccurred`), and clear pending request maps.
- **Stripped, OpenMP, and Non-C++ Frame-Stop Filtering & `DisassemblyView` Fallback (`GdbMiParser.hpp`, `GdbMiParser.cpp`, `MainWindowExecution`, `MainWindowLifecycle`, `tests/hpc/test_mi_parser.cpp`, `tests/hpc/test_coordinator.cpp`, `tests/ui/test_ui_cohesion.cpp`)**:
  - Replaced the narrow missing-file auto-continue allowlist in `GdbMiParser` with explicit `gridlock::mi::evaluateStoppedMiRecord` / `shouldAutoContinueStop` rules: `breakpoint-hit`, `watchpoint-trigger`, `read-watchpoint-trigger`, `access-watchpoint-trigger`, `watchpoint-scope`, `signal-received`, `exception-received`, `end-stepping-range`, `function-finished`, `location-reached`, and `exited*` stops always pause even when `fullname`/`file` is empty or `"??"`, and OpenMP outlined (`_omp_fn.`, `._omp_fn`, `GOMP_`, `__kmpc_`), Fortran (`MAIN__`, `_gfortran_`), and Odin/Zig (`main.main`, `__zig_`, `runtime.`) frames are never auto-continued.
  - Scoped unmapped-frame auto-continue exclusively to internal shared-library loader trampoline events (`solib-event`) so startup does not stall, while preserving `addr` and `func` cleanly and clearing stale source paths on stripped frame transitions.
  - Added `MainWindow::focusDisassemblyFallbackForStop` wired into `onRankStateChanged`, `setFocusedRank`, and `IBackendCoordinator::rankStopped` so pausing in a frame without source info opens `DisassemblyView`, expands its splitter pane if collapsed, and seeks directly to the stopped program counter (`addr`).
- **Stale MPMD FIFO Sweep, Multi-Node FIFO Guard & PSM3 Shared-Memory Cleanup (`HpcIpcCleaner`, `GdbRankCoordinator`, `MainWindow`, `docs/MPI-Diagnostics-and-HPC-Analysis.md`, `tests/hpc/test_mi_parser.cpp`, `tests/ui/test_ui_plugins.cpp`)**:
  - Added `HpcIpcCleaner::sweepStaleFifoDirectories` (invoked on `GdbRankCoordinator` startup and pre-launch) to recursively remove `/tmp/gridlock_mi_<pid>_*` directories owned by dead PIDs (`kill(pid, 0) == -1 && errno == ESRCH`) while preserving active sessions.
  - Added multi-node hostfile (`--hostfile` / `-f` remote host detection) and multi-node Slurm (`SLURM_NNODES > 1`) checks before creating node-local MPMD FIFOs, emitting a clear diagnostic steering users to `LocalSlurmBackend` or `gdbserver --multi`.
  - Added `HpcIpcCleaner::cleanHpcFabricRemnants` and **Tools -> Clean Stale HPC Shared Memory (`/dev/shm/psm3_shm.*`)...** to safely remove stale `psm3_shm.*` files owned by `geteuid()` when no debug session is active, alongside `FI_PROVIDER=tcp` / `^psm3` troubleshooting documentation.
- **C ABI Plugin Exception Firewall, Descriptor Validation & Allocation Reclamation (`PluginManager`, `PluginHostBridge`, `tests/ui/test_ui_plugins.cpp`)**:
  - Wrapped `gridlock_plugin_init_v1`, `on_session_start`, `on_rank_stopped`, `on_session_end`, `on_theme_changed`, and `shutdown` invocations in `try/catch` boundaries so C++ exceptions inside third-party `.so` plugins never unwind across C ABI frames.
  - Enforced bounded `GridLockPluginDescriptor::struct_size` (`sizeof(GridLockPluginDescriptor)` to `+256` bytes) and `reserved_flags == 0` checks at registration, and tracked per-plugin `alloc_bytes` blocks in `PluginHostBridge` to automatically reclaim leaked host allocations on failed initialization, unload, or reload.
- **Bounded JSON-RPC Framing, `compile_commands.json` Discovery & Opt-In DAP Tracing (`JsonRpcFramer`, `ClangdLspScopeAnalyzer`, `LspCoordinator`, `ClangdLspClient`, `DapCoordinator`, `tests/hpc/test_lsp.cpp`, `tests/dap/test_dap_parser.cpp`)**:
  - Added a shared bounded `JsonRpcFramer` (`16 MiB` max frame payload, `32 MiB` max rolling receive buffer, `16 KiB` header cap) wired into `LspCoordinator`, `ClangdLspClient`, and `DapCoordinator`, advancing cleanly past `Content-Length: 0` headers without deadlocking and rejecting malformed or oversized frames without unbounded memory growth.
  - Replaced hardcoded `--compile-commands-dir=build` in `LspCoordinator` with `setCompileCommandsDir(...)` and automatic `compile_commands.json` discovery across `builddir/`, `build/`, and workspace root (omitting the flag when absent), and extracted `ClangdLspScopeAnalyzer.hpp` to bring `ClangdLspClient.cpp` below the 800-line ceiling.
  - Gated verbose `[DAP Sniffer]` TX/RX JSON `qDebug()` dumps in `DapCoordinator` behind opt-in `GRIDLOCK_DAP_TRACE=1`.
- **MPI `LD_LIBRARY_PATH` Preservation & Non-Blocking Slurm Cancellation (`GdbRankCoordinator`, `DapCoordinator`, `LocalSlurmBackend`, `tests/dap/test_dap_lifecycle.cpp`, `tests/ui/test_ui_capture.cpp`)**:
  - Replaced unconditional `/usr/lib64/openmpi/lib:/usr/lib/openmpi/lib:` prepending in `GdbRankCoordinator::launchParallelSession` with `GdbRankCoordinator::resolveMpiLdLibraryPath`, preserving Spack, MPICH, Intel MPI, Cray MPICH, and custom `mpirun` environments untouched and appending existing system OpenMPI library directories only when system OpenMPI is active.
  - Replaced synchronous `QProcess::execute("scancel", ...)` in `DapCoordinator::stopSession` with non-blocking `DapCoordinator::cancelSlurmJobDetached` (`QProcess::startDetached`), and updated `LocalSlurmBackend::~LocalSlurmBackend()` to automatically dispatch detached `scancel` for any still-active Slurm job on destructor teardown.
- **Balanced-Brace GDB/MI3 Tuple & Frame Parsing (`GdbMiParser.hpp`, `GdbMiParser.cpp`, `tests/hpc/test_mi_parser.cpp`, `tests/ui/test_ui_cohesion.cpp`)**:
  - Replaced flat-brace regexes (`\{([^{}]+)\}` and `[^}]*`) across `-stack-list-variables` / `-stack-list-locals`, `*stopped` `frame={...}`, `-var-update` `changelist=[...]`, watchpoint stops, and hover replies (`100^done`) with a quote- and escape-aware balanced-delimiter scanner (`gridlock::mi::*`), preserving GDB 14+ `libstdc++` pretty-printed `std::vector`/`std::map` values, structs with brace-quoted strings, Fortran derived types, and multi-argument `*stopped` frames with nested `args=[{...}]`.

## [0.9.1] - 2026-11-26

### Added
- **Optional `qtermwidget6` Dependency & Built-In Qt6 Fallback Terminal (`meson_options.txt`, `meson.build`, `TerminalDockWidget`)**:
  - Added a `qtermwidget` Meson feature option (`auto` by default, checking `qtermwidget6` and `qtermwidget-qt6`) that automatically falls back to a built-in Qt6 `QPlainTextEdit` + `QProcess` interactive shell terminal (`HAVE_QTERMWIDGET6 == 0`) with ANSI stripping, copy/paste/clear support, and monospace enforcement so GridLock compiles cleanly on HPC clusters (such as TACC Stampede3) where `qtermwidget6` development headers are not installed.
- **`LocalSlurmBackend` Submission, Node Discovery & Multi-Rank `gdbserver` Auto-Attach (`LocalSlurmBackend`, `MainWindow`, `MainWindowBuild`, `MainWindowDebugger`, `MainWindowToolbar`, `SpackManager`)**:
  - Added `LocalSlurmBackend` implementing real Slurm batch execution and automatic debugger attachment: stages a per-rank `gdbserver --multi` wrapper (`SLURM_PROCID` / `PMI_RANK` / `OMPI_COMM_WORLD_RANK` bound to `base_port + rank`, default `2345`) inside the shared working directory (never node-local `/tmp`), submits via `sbatch --parsable`, polls `squeue -j <job_id> -h -o "%T"` from `PENDING` / `CONFIGURING` to `RUNNING`, expands allocated hostnames via `scontrol show hostnames`, establishes optional SSH `-L` local port-forwarding tunnels when `SshSettings::host` is configured, attaches `GdbRankCoordinator` in `extended-remote` mode with ranks paused at attach, and runs `scancel <job_id>` on debug stop or teardown.
- **Offline Slurm Pipeline, `#SBATCH` Parser & `HPC Integration` Persistence Tests (`tests/core/test_config.cpp`, `tests/ui/test_ui_cohesion.cpp`)**:
  - Added offline unit and headless UI regression tests using isolated `QSettings` and temporary `sbatch`, `squeue`, `scontrol`, and `scancel` shim scripts verifying `SlurmBatchParser` directive round-tripping, full 25-field `HPC Integration` `QSettings` persistence across `PreferencesDialog` restarts, compiled binary `{FILE}` resolution, multi-node `node01:2345..node02:2348` endpoint mapping, `sbatch` stderr reporting, and `scancel` cleanup.
- **`remote.toml` Target Preset Import/Export & Schema (`AttachProcessDialog`, `ProcessScanner`, `GdbRankCoordinator`, `docs/remote.schema.json`, `examples/remote.toml`)**:
  - Added `IMPORT REMOTE.TOML...` and `EXPORT...` actions to the **Remote Target (`gdbserver` / QEMU)** dialog tab (`ProcessScanner::parseRemoteTomlFile` / `exportRemoteTomlFile`), supporting string range and array `target.endpoints`, `symbol_binary`, `gdb_binary`, `protocol_mode` (`remote` / `extended-remote`), and `[paths]` `substitute` rules (`-gdb-set substitute-path`), with inline validation diagnostics, JSON Schema Draft 2020-12 (`docs/remote.schema.json`), and a documented example (`examples/remote.toml`).
- **Remote Target Dialog `QSettings` & Session Persistence (`AttachProcessDialog`, `MainWindow`, `ProcessScanner`)**:
  - Persisted `Endpoint(s)`, `Local Symbol Binary (ELF)`, `GDB Binary`, `Protocol Mode` (`remote` vs. `extended-remote`), path substitutions, and active tab selection both in memory across dialog reopens and across GridLock restarts under `RemoteTarget/` in `QSettings` (`RemoteTargetDialogState`).
- **Headless Remote Attach, `remote.toml`, QEMU `gdbstub` & Exited-Rank Regression Coverage (`tests/ui/test_ui_debugger.cpp`)**:
  - Added headless `QtTest` regression coverage (`testRemoteTargetPersistenceAndExitedRankGuard`, `testRemoteTargetQSettingsAndQemuStubAttach`, and `testRemoteTomlImportAndValidation`) verifying `remote.toml` import/export and malformed-file error handling, isolated `QSettings` round-trip persistence across restarts, single-rank QEMU system `gdbstub` (`localhost:1234` without a local ELF symbol binary) attach/detach, initial remote attach stop retention, tutorial tab dismissal, and exited-inferior inspection guards.

### Changed
- **`HPC / Cluster` Preferences Tab Layout & Remote Attach Defaults (`HpcSettingsPage`, `PreferencesDialog`, `ConfigManager`, `LocalSlurmBackend`, `GdbMiParser`)**:
  - Reorganized **Preferences -> HPC / Cluster** into two titled sections (**MPI Runtime & Rank Placement** and **Remote & Slurm Attach Defaults**) with top-aligned spacing, placed the bold red experimental Slurm warning label tightly beneath the opt-in checkbox inside a fixed-height container, added persisted **Base GDBServer Port** (`hpc/base_gdbserver_port`, default `2345`) and **Attach Retry Timeout (s)** (`hpc/attach_retry_timeout_sec`, default `15`) spinboxes wired into `LocalSlurmBackend` and `GdbMiParser`, and added a **Configure Slurm Script & Paths...** button jumping directly to **HPC Integration**.
- **Experimental Slurm File Menu Opt-In (`MainWindow`, `HpcSettingsPage`, `PreferencesDialog`, `ConfigManager`)**:
  - Hid **Submit Slurm Job...** from the top-level **File** menu by default and gated its live visibility behind an opt-in checkbox (`hpc/enable_slurm_menu`, default `false`) in **Preferences -> HPC / Cluster** accompanied by a bold red experimental warning (`Experimental, untested, not responsible for breakage`).
- **Meson `>= 1.3.0` Build Requirement & HPC Prerequisites (`meson.build`, `README.md`)**:
  - Added `meson_version : '>= 1.3.0'` to `project('GridLock', ...)` in `meson.build` so older system Meson releases fail immediately with a clear version diagnostic rather than `cpp_std=c++23` or `icx`/`icpx` compiler errors, and documented Meson `>= 1.3.0`, C++23 compiler (GCC `13+`, Clang `17+`, Intel `icpx` `2024+`), Qt 6, and GDB `>= 10.0` prerequisites (including user-local `pip` installation on HPC clusters) in `README.md`.
- **Documentation, Security Policy & Contributor Guide (`README.md`, `docs/HPC-Remote-and-Slurm.md`, `SECURITY.md`, `CONTRIBUTING.md`)**:
  - Clarified GridLock's role as an open-source graphical frontend for GDB (`GDB/MI`), added a `Why GridLock?` overview section, and marked Slurm job-step attachment and batch launch integration as experimental and untested on multi-node production clusters.
  - Updated `SECURITY.md` for the `>= 0.9.0` support line (documenting the native C99 plugin trust boundary, SHA-256 workspace pinning, and `--verify-plugin` checks) and expanded `CONTRIBUTING.md` with Google C++ Style Guide conventions, sub-800-line file limits, Meson/CMake build and headless test commands, and GitHub Wiki links.

### Fixed
- **Recursive Fuzzy Search & Auto-Expand in `PROJECT / SYMBOLS -> FILES` (`ProjectExplorerWidget`)**:
  - Replaced shallow `QFileSystemModel::setNameFilters` filtering with recursive project indexing (skipping `.git`, `builddir`, `build`, `node_modules`, `.cache`, `__pycache__`), case-insensitive fuzzy substring and subsequence matching across filenames and project-relative paths (also applied consistently across `SYMBOLS` and `STRINGS`), automatic expansion of matching ancestor folders, and clean collapse back to the root tree when the filter bar is cleared.
- **Live Slurm / QEMU Remote Attach Reliability (`MainWindowCohesion`, `MainWindowDebugger`, `LocalSlurmBackend`, `GdbRankCoordinator`, `GdbMiParser`)**:
  - Synced `#toolbarTargetSelector` when loading an external ELF executable via `MainWindow::loadBinaryTarget()` so `activeTargetBinaryPath()` and `Submit Slurm Job...` target the loaded binary instead of the startup tutorial.
  - Updated `gridlock_gdbserver_wrap.sh` to prioritize MPI launcher rank variables (`OMPI_COMM_WORLD_RANK`, `PMIX_RANK`, `PMI_RANK`, `MV2_COMM_WORLD_RANK`) ahead of `SLURM_PROCID` and bind `0.0.0.0:${PORT}`, added whitespace-tolerant `squeue -o %N` fallback to `scontrol show job`, added bounded `-target-select` startup retries during `srun`/`mpirun` `gdbserver` bind windows, and sent RSP `monitor exit` on Slurm debug stop so `gdbserver --multi` ranks terminate cleanly alongside `scancel`.
- **Slurm `{FILE}` Target Binary Resolution, `#SBATCH` Directive Parser & `HPC Integration` Persistence (`MainWindowBuild`, `SlurmBatchParser`, `HpcSettingsPages`, `PreferencesDialog`, `ConfigManager`)**:
  - Fixed `MainWindow::onSubmitSlurmJob()` to compile and validate the active target ELF executable (or prompt for a compiled binary when none is loaded) instead of substituting `m_currentFile` (`.cpp` source path) into `{FILE}` / `%%FILE%%`.
  - Fixed `SlurmBatchParser` to distinguish `-n` / `--ntasks` from `--ntasks-per-node` without multiplying `nodes * ntasks`, parse quoted `#SBATCH` values containing spaces, preserve `--error` (`-e`), `--chdir` (`-D`), `--exclusive`, and `--mem-per-cpu`, emit `--mem` only when non-empty, and shell-quote `"{FILE}"` so paths containing spaces never split.
  - Expanded `SlurmSettings` in `ConfigManager` to persist all `HPC Integration` fields (`jobName`, `account`, `qos`, `wallTime`, `cpusPerTask`, `memory`, `gpuType`, `constraint`, `mpiLauncher`, `modules`, `outputLog`, `errorLog`, `mailType`, `mailUser`, `scriptPath`, `sbatchPath`, `squeuePath`, `scontrolPath`, plus `partition`, `nodes`, `tasksPerNode`, `requestGpus`, `gpusPerNode`, `spackRoot`, and `scriptTemplate`) in `QSettings` with bidirectional `Script Preview` synchronization.
- **Remote Debugging (`gdbserver` / QEMU) Initial Attach Stop (`GdbRankCoordinator`, `GdbMiParser`, `MainWindowBuild`)**:
  - Kept attached remote ranks paused at their initial stop frame on `-target-select remote` / `extended-remote` (including unknown-source loader frames such as `_start` in `ld-linux.so`) while applying existing user breakpoints instead of auto-resuming fast-exiting targets before inspection, and dismissed unmodified startup welcome/tutorial tabs on attach so active frames and disassembly are visible immediately.
- **Exited Inferior Diagnostics & Server Rack Retention (`GdbMiParser`, `GdbRankCoordinator`, `GdbRankCommands`, `MainWindowExecution`, `MainWindowPerspectives`)**:
  - Updated `=thread-group-exited` handling to immediately transition ranks to `Exited`, clear queued post-stop commands, and gate register, stack, and variable polling (`-data-list-register-values`, `-stack-list-frames`, `-stack-list-variables`) on `stopped` state so exited ranks no longer emit `Error: No registers.` or `Error: The program is not being run.` and remain visible as `Exited` in the Server Rack and status bar until explicitly stopped or restarted.

## [0.9.0] - 2026-11-25

### Added
- **Frozen C99 Plugin ABI (`v1.0`) & Header-Only C++23 Wrappers (`include/gridlock/plugin_api.h`, `include/gridlock/plugin_cpp_helpers.hpp`, `tests/core/test_plugin_abi.cpp`)**:
  - Added binary-stable C99 plugin ABI `v1.0` (`GRIDLOCK_PLUGIN_ABI_MAJOR = 1u`, `GRIDLOCK_PLUGIN_ABI_MINOR = 0u`) with 16-byte `(struct_size, abi_major, abi_minor, reserved_flags)` headers on all 9 standard-layout POD structs, explicit `GRIDLOCK_CALL` calling convention, forward-compatible `void* reserved[8]` expansion slots, 28 `GridLockHostApi` callbacks, and compile-time `sizeof` / `offsetof` `static_assert` layout locks.
  - Added optional header-only `noexcept` C++23 convenience wrappers (`gridlock::plugin`) providing `std::expected` expression evaluation, interactive input prompts, RAII host byte buffers, typed `readPod<T>` / `readBytes` reads, and theme queries with zero Qt dependencies.
- **Zero-Inferior-Call DWARF / MI Introspection (`PluginHostBridge`, `include/gridlock/plugin_api.h`)**:
  - Added `query_type_info` (`GridLockTypeInfo`) and `resolve_contiguous_range` (`GridLockContiguousRange`) host callbacks and C++23 helpers (`gp::queryTypeInfo`, `gp::resolveContiguousRange`) to resolve C arrays (`T[N]`), `std::array`, `std::vector`, `std::span`, and `std::valarray` across `libstdc++` and `libc++` without invoking inferior functions.
- **PluginManager & Host Bridge (`src/core/plugins/PluginManager.*`, `PluginHostBridge*.cpp`, `ConfigManager*`)**:
  - Added dual `UserGlobal` (`~/.config/gridlock/plugins/`) and `Workspace` (`<workspace>/.gridlock/plugins/`) shared-library discovery, pre-`dlopen` SHA-256 workspace trust gating (`[plugins.trusted_workspace_binaries]`), POSIX world-writable and symlink-escape checks, callback-depth unload deferral (`m_callbackDepth`), FIFO stop-event queueing (`m_pendingStops`), and local `process_vm_readv` target memory reads.
- **Decentralized Multi-Forge Installer & Manifests (`PluginInstaller`, `PluginManifest`, `PluginSettingsPage`)**:
  - Added shell-free `QProcess` plugin installation supporting `owner/repo` and `github:` / `gitlab:` (including nested subgroups) / `codeberg:` shorthand as well as custom `https://` and `git@` URLs across GitHub, GitLab, Codeberg, Gitea, and self-hosted Git servers.
  - Added declarative `plugins.toml` manifest syncing, reproducible user-global `~/.config/gridlock/plugins-lock.toml` commit and `SHA-256` binary pinning, per-row **Update** and toolbar **Update All** actions, and `Version (<commit>)` provenance display with full tooltips.
- **Live Hot-Reload, Conformance Verifier & Scaffolding Generator (`PluginManager`, `PluginVerifier`, `CliParser`, `scripts/init_plugin.lua`)**:
  - Added in-place **Hot-Reload Now** (`PluginManager::hotReloadPlugins`) with Linux `STB_GNU_UNIQUE` (`'u'`) symbol detection and active MPI session `on_session_start` replay.
  - Added sandboxed post-build conformance verification (`PluginVerifier::verifyBinary`) and the headless `gridlock --verify-plugin <path.so>` CLI flag validating dynamic symbol hygiene, ABI headers, action/regex registrations, dry-run lifecycle hooks, and zero leaked `alloc_bytes` heap blocks.
  - Added interactive and `--yes` CLI Lua plugin scaffolding generator (`scripts/init_plugin.lua`) emitting C++23 or C99 starter sources, `plugin.map` linker version scripts, and Meson, CMake, or Make build files.
- **Workstation UI Extension Surfaces (`MainWindowPlugins`, `PluginReportDockWidget`, `VariablesDockWidget`, `SourceCodeView`, `CallStackDockWidget`, `ServerRackView`)**:
  - Added hierarchical `Tools -> Plugins` submenus (up to 4 segments with shortcut collision checks), clickable status-bar badges, context-menu `Plugin Actions` across all 5 surfaces (`Variables`, `CodeEditor`, `CallStack`, `Breakpoints`, `RankList`), inline editor stop annotations, live `ThemeManager` token synchronization (`on_theme_changed`), and declarative `PluginReportDockWidget` tabs (`MARKDOWN`, `KEY_VALUE_TABLE`, `JSON_TREE`).
- **Plugin Documentation, Guides & Reference Example (`docs/`, `examples/plugins/domain_mesh_probe/`, `scripts/README.md`)**:
  - Added end-user plugin guide (`docs/Plugins.md`), three-volume C99 ABI developer encyclopedia (`docs/Plugin-Architecture-and-Lifecycle.md`, `docs/Plugin-C99-ABI-Reference.md`, `docs/Plugin-Authoring-and-UI-Surfaces.md`), `scripts/README.md`, semantic GitHub Alerts and palette swatches across `README.md` and `docs/`, and the reference out-of-tree plugin (`examples/plugins/domain_mesh_probe/`).

### Changed
- **Silent Plugin Expression Channel (`GdbRankCoordinator`, `GdbMiParser`, `PluginHostBridge`)**:
  - Routed plugin `eval_expr` queries through a dedicated silent MI token channel (`m_pendingPluginEvals` / `pluginExpressionReady`) so internal plugin probes never pollute the user's **Evaluator** tab history.
- **Preferences & Installed Plugin Table Layout (`PreferencesDialog`, `PluginSettingsPage`)**:
  - Widened `PreferencesDialog` and refined `PluginSettingsPage` so all 8 **Installed** table columns, `Version (<commit>)` cells, and `Update` / `Update All` / `Install` buttons fit cleanly without horizontal scrolling or label clipping.
- **Release Version & Post-`v0.9.0` Roadmap Alignment (`meson.build`, `README.md`, `docs/ROADMAP.md`, `scripts/sync_wiki.sh`)**:
  - Bumped GridLock's application version to `0.9.0`, aligned post-`v0.9.0` roadmap milestones (`v0.10.0`, `v0.11.0`, and pre-`v1.0.0` target framing) in `README.md` and `docs/ROADMAP.md`, and updated `scripts/sync_wiki.sh` to mirror all 14 documentation pages including the plugin guides to the GitHub Wiki.

### Fixed
- **Code-Editor Symbol Extraction & Variable Type Resolution (`SourceCodeViewInteraction`, `MainWindowPlugins`)**:
  - Excluded trailing method-call segments (`(?!\s*\()`) from code-editor hover and context-menu symbol extraction so expressions like `domain.swap(next)` resolve to `domain` rather than a member function pointer, and populated `type_utf8` from `VariableTreeModel` when available.
- **Mermaid Diagram Syntax & Wiki Sync Reliability (`docs/Plugin-Architecture-and-Lifecycle.md`, `.github/workflows/sync-wiki.yml`)**:
  - Fixed `stateDiagram-v2` Mermaid transition label syntax (replacing unescaped `->` and `::` tokens inside transition descriptions) and hardened `.github/workflows/sync-wiki.yml` with workflow concurrency and pull-rebase retries before pushing wiki updates.

## [0.8.81] - 2026-11-23

### Fixed
- **Floating Desktop Window Decorations (`MainWindow`, `main.cpp`)**:
  - Restored native OS and window-manager decorations by default (stopping unconditional `QT_WAYLAND_DISABLE_WINDOWDECORATION=1` export on Wayland and keeping `Qt::FramelessWindowHint` unset on `MainWindow`) so floating desktop environments (GNOME, KDE Plasma, X11, and Windows) render standard titlebars, drag-to-move handles, edge resize borders, and window buttons by default while keeping tiling Wayland compositors such as Niri unaffected.

### Added
- **Menu-Bar Window Controls Option (`PreferencesDialog`, `ConfigManager`, `MainWindow`)**:
  - Added **Show Window Controls in Menu Bar** in `Preferences -> Appearance` (`ConfigManager::showMenuBarWindowControls`, default `true`, persisted under `[ui] show_menubar_window_controls` in `~/.config/gridlock/config.toml`), mounting compact `Minimize`, `Maximize/Restore`, and `Close` corner buttons alongside empty-space `startSystemMove()` drag and double-click maximize support on `menuBar()`.

## [0.8.8] - 2026-11-22

### Added
- **Customizable Top Toolbar & Hierarchical Preferences (`PreferencesDialog`, `ConfigManager`, `MainWindowToolbar`)**:
  - Added a hierarchical `QTreeWidget` category selector in `PreferencesDialog` (`Appearance -> Toolbar` expanded by default) and moved UI chrome sizing options under `Appearance`.
  - Added `Preferences -> Appearance -> Toolbar` (`Main Toolbar Layout & Spacing`) to reorder toolbar controls, hide or restore optional items, insert fixed `24px` gaps (`spacer`), insert right-aligning springs (`flex_spacer`, ignored when trailing), insert vertical dividers (`separator`), and reset to the default `< 1,040 px` layout.
  - Added `Config` (inline `Launch Options` popover for `--args`, working directory, and `Stop at main()`) and `Cont` (`Continue`) text labels, split build/step dropdown compartments, source-level stepping (`Step Over F10`, `Step Into F11`, `Step Out Shift+F11`), and a vector Search Everywhere trigger icon.
- **Multi-Scope Search Everywhere & Popup Scale Presets (`CommandPaletteDialog`, `SearchEverywhereEngine`, `ConfigManager`)**:
  - Upgraded global search to Search Everywhere (`Double Shift` for `All`, `Ctrl+P` for `Files`, `Ctrl+Shift+P` for `Actions`) with tabbed scopes (`All | Files | Symbols | Text | Actions | Ranks` via click or `Tab` / `Shift+Tab`), CamelCase and acronym fuzzy ranking, empty-query Recent Files & Actions, an `ESC` close button, and `Enter` / `Ctrl+Enter` split-editor opening.
  - Separated the top tab and control bar cleanly above the search input, rendered 2-line result rows with workspace-relative sub-labels, expanded the preview pane to 35 numbered context lines (capped at `250` lines / `32 KB` for mega-files), and added persisted `Small` (`760x440`), `Medium` (`840x500`), `Large` (`940x560`, default), and `X-Large` (`1080x640`) size presets with a live `S/M/L/XL` header toggle.
- **Topological Pointer & Struct Graph Enhancements (`PointerGraphDialog`)**:
  - Added layered Sugiyama DAG auto-layout preserving manual drag positions across stops, incremental multi-root pinning and unpinning, mouse-wheel zoom (`0.25x` to `2.5x`), an interactive corner minimap, per-node field suppression (`+N hidden`), horizontal/vertical card orientation toggles, `/x` `/d` `/b` scalar format overrides, dynamic alias splitting/merging, and `2x` PNG / vector SVG export.
  - Added `Shift+Click` node width expansion (up to `900px`), un-elided full-value hover tooltips, working double-click pointer dereference expansion, and `SourceCodeView` right-click graph handoff.
- **Multi-Rank & Scientific Array Plotter Extensions (`ArrayPlotDialog`)**:
  - Added multi-rank 1D overlay curves for halo/ghost-cell comparison, `start:end:stride` slicing, `Log10` Y and colorbar scaling, interactive drag-box zoom, scalar time-series history across stops, `Complex64` / `Complex128` decoding (`Magnitude`, `Phase`, `Real`, `Imaginary`), validated 2D `splot` / `pm3d` `gnuplot` export with stderr reporting, and virtualized 2D/3D tensor tables (`[Nx, Ny, Nz]` C row-major vs. Fortran column-major).
- **Progressive Disclosure, Unified Multi-Rank Scope & Live Editing (`MainWindowPerspectives`, `MainWindowExecution`, `VariablesDockWidget`, `RegisterView`, `ServerRackView`)**:
  - Added non-destructive `SOURCE | DEBUG | BINARY | MPI` perspectives without force-redocking floating panels, automatic collapsing of multi-rank chrome when `ranks == 1`, an explicit `All Ranks` vs. `Rank k` execution scope toggle, `Pause All Ranks` (`F6`), a master `setFocusedRank()` sync hub across all docks and dialogs, `All Ranks` expression evaluation broadcast, and `ServerRackView` `DEADLOCK` / `EXITED` badges with state filtering.
  - Added live in-place variable and register editing (`-gdb-set`), a copyable `Inspect Full Value...` popover, live expression autocomplete, a `CodeMinimap` visibility toggle in `Preferences -> Editing` with a rebindable shortcut in `Keybindings`, proportional UI typography and multi-language vector icons in `ProjectExplorerWidget`, and CLI positional target plus `-- <program_args...>` parsing.
- **Developer E2E Suite, Architectural Guides & Screenshots (`scripts/e2e_cli_suite.mjs`, `docs/`, `src/**/README.md`, `tests/**/README.md`)**:
  - Added a zero-dependency Node.js CLI and tutorial end-to-end test runner (`scripts/e2e_cli_suite.mjs`, manual developer-only), per-subdirectory `README.md` guides across `src/` and `tests/`, Graphify AST knowledge graph integration, and refreshed `v0.8.8` workstation, Search Everywhere, Pointer Graph, and Toolbar Preferences screenshots.

### Performance
- **Fast Binary Launch & Virtualized Large-Data Editor (`MainWindowExecution`, `ElfBinaryInspector`, `SourceCodeView`)**:
  - Eliminated synchronous startup stalls when launching target binaries and added a virtualized large-CSV viewer that bypasses heavy syntax highlighting and word-wrapping on multi-megabyte data files.

### Fixed
- **Per-Target Arguments, Terminal PTY Cleanup & Editor Indentation (`ConfigManager`, `TerminalDockWidget`, `SourceCodeView`, `MainWindow`)**:
  - Unified configuration storage under `~/.config/gridlock/` with persistent `Recent Sessions`, scoped `programArgs` per target and per workspace instead of leaking globally across binaries, and isolated unit test binaries into temporary config directories.
  - Fixed `Clear Terminal` in `TerminalDockWidget` to wipe scrollback and print a clean prompt without triggering Zsh `Ctrl+L` variable-expansion messages, fixed oversized right-click terminal context menus (`Copy`, `Paste`, `Select All`, `Clear Terminal`), added `Ctrl+Shift+C`/`V` and smart `Ctrl+C`/`V`, and cleanly reaped embedded PTYs on exit.
  - Enforced exact 4-column soft `Tab` / `Shift+Tab` (`Backtab`) indentation and monospace pixel `setTabStopDistance()` in `SourceCodeView`, bound `Ctrl+F` to the inline editor find bar, and switched split editors to a real `QSplitter`.
  - Ensured extensionless targets compile with `+x` permissions and pre-launch executability checks, blocked stale-binary launches on build errors, validated hex/NOP instruction patches with `Revert All Patches`, replaced persistent `QKeySequenceEdit` cells in `Keybindings` with an opaque `KeySequenceRecorderWidget` (`ShortcutItemDelegate`) with light-theme contrast, removed the accidental checkable checkbox on `Debug -> Run Target`, fixed `DisassemblyView` double context menus and `MemView` cursor offsets, and cleanly reaped active debug sessions and orphaned `/dev/shm/psm3_shm` segments on exit.

### Changed
- **Sub-500-Line Modular Refactoring (`src/`, `tests/`)**:
  - Reorganized `src/core/hpc/` (`gdb/`, `dap/`, `lsp/`, `memory/`, `analysis/`, `system/`), `src/ui/dialogs/` (`plotter/`, `graph/`, `calculator/`, `debugger/`, `project/`, `search/`, `preferences/`), and `tests/` (`ui/`, `dap/`, `hpc/`, `core/`), splitting large UI and core manager translation units (`MainWindow*`, `ConfigManager*`, `SourceCodeView*`, `MemView*`, `MemoryProfilerWidget*`, `Disassembly*`, `ProjectExplorer*`, `HpcConsole*`, `DocsetManager*`, `DapCoordinator*`, `ElfBinaryInspector*`) under 500 lines.

## [0.8.7] - 2026-11-20

### Added
- **Execution Power Tools & Non-Linear Control** (`MainWindowDebugger`, `SourceCodeView`, `DisassemblyView`, `GdbRankCoordinator`, `DapCoordinator`):
  - Instruction step-over (`nexti` / `Ctrl+Shift+F10` / `-exec-next-instruction`).
  - Run to Cursor (`Ctrl+F10` / `-exec-until`) from both source lines and disassembly addresses.
  - Draggable gutter PC arrow and `Set Next Statement / Jump...` (`-exec-jump`) guarded by lexical scope hazard checks.
  - `Force Early Return...` (`-exec-return`) from the `Debug` menu and `CALL STACK` context menu.
- **Non-Destructive Breakpoint Lifecycle, Temporary/Regex Breakpoints & Command Lists** (`ConditionalBreakpointDialog`, `SourceCodeView`, `GdbRankCoordinator`):
  - Non-destructive enable/disable toggling (`-break-enable` / `-break-disable`) rendered as hollow gutter rings while preserving condition, ignore count, rank filter, and hit commands.
  - Temporary one-shot breakpoints (`tbreak` / `-break-insert -t`) with dashed cyan `T` markers that auto-clear on hit.
  - Function-symbol regex breakpoints (`Debug -> Break on Function Regex (rbreak)...`).
  - Multi-line GDB hit command scripts (`-break-commands`).
- **Signal Disposition Matrix & Catchpoints** (`SignalCatchpointDialog`, `GdbRankCoordinator`, `tutorial/catchpoint_exceptions.cpp`):
  - `Debug -> Signals & Catchpoints...` (`Ctrl+Alt+S`) with a filterable POSIX/HPC signal `Stop` / `Print` / `Pass` disposition matrix (`handle <SIG>`) and `HPC Quiet Defaults` / `Trap Faults` presets.
  - C++ `throw`, `rethrow`, and `catch` regex catchpoints, Linux syscall catchpoints (`mmap`, `openat`, `clone3`, `ioctl`), and `dlopen` / `dlclose` catchpoints.
  - New 4-rank C++ MPI tutorial showcase (`tutorial/catchpoint_exceptions.cpp`).
- **Copy-on-Write Fork Checkpoints** (`CheckpointDialog`, `GdbRankCoordinator`):
  - `Debug -> Process Checkpoints...` (`Ctrl+Alt+K`) supporting GDB `checkpoint`, `info checkpoints`, `restart <id>`, and `delete checkpoint <id>`.
  - Pre-fork `/proc/[pid]/fd` and `/proc/[pid]/maps` safety scanner (`Safe`, `Warning`, and `BlockedOrUnsafe`) with expandable diagnostics and explicit confirmation prompts for active IPC sockets, pipes, shared memory, RDMA verbs, and GPU device mappings.
- **Productivity, Visualization & Console Ergonomics** (`CommandPaletteDialog`, `ProgrammerCalculatorDialog`, `ArrayPlotDialog`, `PointerGraphDialog`, `GdbConsoleWidget`):
  - Unified fuzzy Command Palette (`Ctrl+Shift+P` / `Ctrl+P` with `>`, `@`, and `#` prefixes).
  - Floating Programmer's Calculator (`Ctrl+Alt+C`) with synchronized `HEX` / `DEC` / `OCT` / `BIN`, IEEE-754 `float` / `double`, `8/16/32/64-bit` width, `BSWAP`, interactive 64-bit bit-toggle grid, radix-aware keypad, and right-click handoff across views.
  - Live auto-refreshing 1D/2D Array & Field Plotter (`Ctrl+Alt+G`) with `Viridis` / `Plasma` / `Cool-Warm` / `Grayscale` colormaps, `NaN` / `Inf` flags, previous-stop ghost curve overlay, and CSV / PNG / `gnuplot` export.
  - Persistent auto-updating Pointer Graph roots with `"old -> new"` field-level mutation diffs.
  - GDB console readline ergonomics (`~/.config/gridlock/gdb_history`, `Up` / `Down` draft preservation, `Ctrl+R` incremental reverse search, and `Tab` `complete` popup).
- **Documentation, Screenshots & Quick Reference** (`docs/Keyboard-Shortcuts-and-Reference.md`, `docs/screenshots/v087_*.png`, `scripts/sync_wiki.sh`):
  - Dedicated Keyboard Shortcuts and Quick Reference guide, Tutorial 8 (`catchpoint_exceptions.cpp`), five `v0.8.7` tool screenshots, and updated Wiki sync metadata.

### Performance
- **Startup Latency Optimization** (`ThemeManager`, `ClangdLspClient`, `MainWindowWorkspace`, `MainWindowDocks`, `HpcConsoleWidget`, `TerminalDockWidget`, `ReferenceManualWidget`):
  - On-disk QSS stylesheet caching under `AppConfigLocation/acss` and single-pass theme initialization.
  - Asynchronous package manager probing and `clangd` launch moved off the synchronous startup path.
  - Deferred initialization of inactive `Terminal`, `Package Manager`, and `Reference Manual` bottom tabs until first activation.

### Fixed
- **Dialog Visual Polish & Layout** (`ArrayPlotDialog`, `ProgrammerCalculatorDialog`, `CheckpointDialog`):
  - Reset `QPainter` brush to `Qt::NoBrush` before drawing 1D plot curves so `NaN` anomaly markers no longer flood-fill the plot interior, and widened `ArrayPlotDialog` toolbar controls to prevent checkbox clipping.
  - Escaped literal `&` mnemonics in `ProgrammerCalculatorDialog` (`Bitwise && Arithmetic Expression Evaluator`) and `CheckpointDialog` (`Rescan && Refresh`).
  - Disabled table word-wrapping and adjusted column widths in `CheckpointDialog` so file locations, timestamps, notes, and `Restore` / `Delete` buttons render without truncation.

## [0.8.66] - 2026-11-19

### Fixed
- **AppImage Qt6 Platform Plugins (`wayland` & `xcb`):** Bundled `libqwayland*.so` (`wayland-decoration-client`, `wayland-graphics-integration-client`, `wayland-shell-integration`), `xcbglintegrations`, `qt.conf`, and `libxcb-cursor.so.0` (with fixed-point recursive `ldd` plugin dependency collection and a build-time verification gate) so `GridLock-0.8.66-x86_64.AppImage` launches cleanly on both native Wayland compositors and X11/XWayland systems without requiring `libxcb-cursor0` on the host.

### Added
- **Documentation:** Added sanitized screenshots and usage documentation in `README.md` and `docs/USER_GUIDE.md` for **Attach to Running Process (`/proc` MPI job grouping)** and **Remote GDB Target (`target remote` / `extended-remote` for `qemu-user -g` and `gdbserver`)**.

## [0.8.65] - 2026-11-18

### Added
- **Attach to Running Process (`Ctrl+Alt+P`, `ProcessScanner`, `AttachProcessDialog`):** Added a Linux `/proc` process scanner with automatic OpenMPI, MPICH/PMI, PMIx, and SLURM MPI world-rank grouping (`MPI Job (N ranks)`), `kernel.yama.ptrace_scope` permission diagnostics with a 1-click `sysctl` clipboard fix, and single-PID or full-MPI-job attach via GDB/MI3 (`-target-attach`) and DAP (`attach`).
- **Remote Target (`target remote` / `extended-remote`) Support (`ProcessScanner`, `GdbRankCoordinator`, `AttachProcessDialog`):** Added a `Remote Target (gdbserver / QEMU)` tab supporting direct connections to `qemu-user -g <port>` stubs, `gdbserver` instances inside VMs, and multi-rank `host:port..port` ranges or comma-separated `host:port` endpoints with local ELF DWARF symbol loading (`-file-exec-and-symbols`) and `gdb-multiarch` selection.
- **GitHub Community Standards & Automated Wiki Sync (`ACCESSIBILITY.md`, `.github/`, `scripts/sync_wiki.sh`):** Added `ACCESSIBILITY.md`, structured YAML issue forms (`bug_report.yml`, `feature_request.yml`, `accessibility.yml`, `config.yml`), a standardized pull request template, and an automated GitHub Wiki sync workflow with generated `_Sidebar.md` and `_Footer.md`.

### Changed & Fixed
- **Documentation Screenshots (`MainWindowCohesion`, `scripts/capture_ui.sh`, `docs/screenshots/`):** Refreshed all 19 workstation, dialog, and theme screenshots to reflect current UI state with real MPI tutorial source files (`tutorial/deadlock_ring.cpp`) and line-anchored breakpoint popovers, while keeping normal `meson test` runs side-effect-free.
- **Repository & Test Suite Cleanup (`tests/`, `.gitignore`):** Removed obsolete top-level directories (`docker/`, `assets/`, `scratch/`, `.jules/`, `packaging/`), untracked runtime `.gridlock/` state in `.gitignore`, consolidated redundant and meta-linting test targets (`26 -> 22` Meson suites), and stripped leftover `if constexpr (requires ...)` test scaffolding.

## [0.8.6] - 2026-11-15

### Added
- **Visual Library & Heap Memory Profiler (`MemoryProfilerWidget`, `MemView`):** Added a `LIBRARY MEMORY MAP` view inside `MemView` combining `/proc/<pid>/smaps` virtual memory region attribution with a lightweight `LD_PRELOAD` caller-attribution tracker (`malloc`/`calloc`/`realloc`/`free` unwinding past `libstdc++` `operator new` with `addr2line` symbol resolution), an interactive 2D treemap and proportional stacked bar, a sortable and filterable breakdown table, a `⤢ POP OUT` / `⤡ DOCK` standalone window toggle, and five configurable color schemes (`Distinct`, `Viridis`, `Plasma`, `Ocean`, `HighContrast`) in `Preferences -> Appearance` and the profiler toolbar.
- **Inline Variable Ghost Values (`SourceCodeView`, `EditorTabManager`, `ConfigManager`):** Added muted italic inline variable values at the end of visible source lines when paused at a breakpoint or stack frame, resolving both local scalar variables and dotted/arrow member chains (such as `domain_cfg.solver.rel_tolerance`) while suppressing opaque `{...}` placeholders, with a toggle in `Preferences -> Editing`.
- **Non-Suspending Logpoints & Breakpoint Hit Ignore Counts (`ConditionalBreakpointDialog`, `GdbRankCoordinator`, `DapCoordinator`):** Added breakpoint log messages (`{expr}` expression evaluation streamed directly to `PROGRAM OUTPUT` without pausing ranks or stalling MPI barriers, rendered with an amber/cyan diamond gutter marker) and hit ignore counts (`-break-insert -i N` / `-break-after` and DAP `hitCondition`).
- **Interactive Pointer & Struct Graph Visualizer (`PointerGraphDialog`, `VariablesDockWidget`):** Added an interactive 2D pointer and struct graph canvas (`Variables` context menu and `Tools -> Pointer & Struct Graph Visualizer...`) with draggable struct cards, automatic 1-hop composite and pointer expansion, directed cubic Bezier edges, layered DAG auto-layout, null-pointer (`0x0`) guards, and cycle/shared-alias detection.
- **Reverse Debugging / Time-Travel Execution (`GdbRankCoordinator`, `DapCoordinator`, `MainWindow`):** Added GDB Process Record (`record full` with scheduler-locking support) and DAP reverse execution (`stepBack` / `reverseContinue`), exposing `⏺ Record`, `↶ Step Back`, and `⏮ Rev Continue` controls in the main execution toolbar.

### Changed
- **Incremental Output Streaming & Lazy Memory Map Refreshes (`MainWindowDocks`, `GdbConsoleWidget`, `MainWindowExecution`, `MemView`):** Kept `PROGRAM OUTPUT` and `GDB CONSOLE` flushes strictly incremental by filtering incoming rank output on arrival, debounced dotted inline variable evaluations, and deferred `/proc/<pid>/smaps` refreshes until `LIBRARY MEMORY MAP` is active and visible on the focused rank.

### Fixed
- **Clean Shutdown Lifecycle (`ClangdLspClient`, `MainWindow`, `MemView`, `TerminalDockWidget`):** Fixed an exit segmentation fault on window close by shutting down `ClangdLspClient` on `QCoreApplication::aboutToQuit`, guarding signal teardown during destruction, and re-docking popped-out `MemView` windows before teardown.
- **Wayland Splitter Resize Warnings:** Eliminated Wayland non-popup mouse-grab warnings when dragging dock and panel splitters by enabling `setOpaqueResize(true)` across all `QSplitter` instances.
- **Variable Deduplication & Access-Specifier Unwrapping (`VariableTreeModel`, `GdbRankCoordinator`, `GdbRankInspection`):** Fixed duplicate variable rows (`{...}` vs `{...} @ 0x...` and `@entry` parameter shadows), unwrapped C++ `public`/`protected`/`private` access-specifier pseudo-nodes at all tree depths, and restricted `VariablesDockWidget` live updates to the focused rank.
- **Toolbar Layout & Tiling Window Controls (`MemView`, `PointerGraphDialog`):** Fixed button and source badge overlap in `MemView`'s toolbar when switching modes, and added an explicit `✕ CLOSE` toolbar button to `PointerGraphDialog` for frameless and tiling Wayland compositors.

## [0.8.5] - 2026-11-15

### Added
- **Live Multi-Rank Orchestration (`GdbRankCoordinator`, `DapCoordinator`):** Added live GDB/MI3 MPMD multi-rank process launching and stepping (`GdbRankCoordinator`) alongside Debug Adapter Protocol coordination (`DapCoordinator`), replacing the static `objdump` stepping simulation.
- **Per-Rank PID Capture, `/proc` Attach & Cross-Rank Memory Diffing (`AttachProcessDialog`, `MemView`, `MemoryDiffer`):** Captured live inferior OS PIDs (`=thread-group-started` / `systemProcessId`), added a live `/proc` process scanner in `AttachProcessDialog`, and implemented cross-rank memory reads (`process_vm_readv` with GDB/DAP memory-read fallback) with byte diff highlighting in `MemView`.
- **Call Stack Unwinding & Thread Switching (`CallStackDockWidget`):** Added the `CALL STACK` dock supporting 64-frame backtrace unwinding, OS/OpenMP thread selection, and caller-frame local variable, register, and source synchronization.
- **Expandable Composite Variables & Live Table Filtering/Sorting (`VariablesDockWidget`, `VariableTreeModel`, `RegisterView`, `ProjectExplorerWidget`):** Added recursive GDB/MI3 and DAP `{...}` struct, class, and vector child expansion, plus live search inputs and click-to-sort interactive column headers across `VARIABLES`, `REGISTERS`, `SYMBOLS`, and `STRINGS`.
- **Rank-Coded Breakpoint Gutter Badges (`SourceCodeView`):** Added crimson All-Ranks badges with a white ring alongside deterministic per-rank accordion colors, rank index labels, and gutter context-menu actions.
- **Live Deadlock Analysis, REPL Console & Data Watchpoints (`DeadlockAnalyzer`, `MpiNetworkLogWidget`, `GdbConsoleWidget`, `MiSanitizer`):** Wired real rank call stacks into `DeadlockAnalyzer` for circular wait and collective divergence detection (`MPI_Bcast` vs `MPI_Barrier`), streamed live events to `MpiNetworkLogWidget`, enabled `MiSanitizer`-validated interactive commands in `GdbConsoleWidget`, and added hardware data watchpoints (`Write`, `Read`, `ReadWrite`).
- **Dedicated Program Output Dock (`MainWindowExecution`, `MainWindowDocks`):** Added a `PROGRAM OUTPUT` bottom dock tab displaying a read-only launch command and working directory header bar above 60 FPS coalesced inferior stdout/stderr output with rank filtering.
- **Cross-File `clangd` Navigation & Build Database Discovery (`ClangdLspClient`):** Enabled workspace-scoped JSON-RPC 2.0 `F12` Go-to-Definition, `findReferences`, AST-safe `WorkspaceEdit` symbol rename, live `publishDiagnostics` editor squiggles, and automatic `compile_commands.json` discovery across `builddir`, `build`, `build_meson`, and `build_cmake`.
- **Session Persistence, Dirty Close Prompts & Syntax Modes (`SessionManager`, `EditorTabManager`, `SourceCodeView`):** Added live background Git diff gutter refreshes, `Save` / `Discard` / `Cancel` prompts on dirty tab and window close, `File -> Save Session` with workspace auto-save to `.gridlock/workspace.toml`, persistent `File -> Recent Sessions` in `~/.config/gridlock/debugger.conf`, syntax highlighters for `TOML`, `YAML`, `Markdown`, and `CSV`/`TSV`, and stateful Rainbow Brackets in `Preferences -> Editing`.
- **Upgraded Project Settings, `MemView` Source Mode & Dual AppImages (`ProjectSettingsDialog`, `FileDialogHelper`, `scripts/build_appimage.sh`):** Added workspace ELF auto-discovery, file/folder browsers, `Program Arguments`, and `Working Directory` terminal synchronization in `ProjectSettingsDialog`; added explicit `MemView` source mode indicators (`IDLE (NO BINARY)`, `STATIC ELF (READ-ONLY)`, `LIVE RANK N (PID M)`); and packaged both Lite (`GridLock-<version>-x86_64.AppImage`) and Tutorials (`GridLock-<version>-Tutorials-x86_64.AppImage`) AppImage editions.

### Changed
- **Clean Idle & Unbuilt Workspace State:** Removed startup constructor mock fixtures across `VariablesDockWidget`, `RegisterView`, `MemView`, `MpiDiagnosticsWidget`, `MpiNetworkLogWidget`, `ProjectExplorerWidget`, `DisassemblyView`, `ServerRackView`, the section navigation ribbon, and status bar telemetry so idle and unbuilt workspaces start clean.
- **Non-Blocking Asynchronous Pipelines:** Moved `clangd` document completion, Git diff gutter refreshes, and 8-rank `PROGRAM OUTPUT` / `GDB CONSOLE` batch insertion off synchronous GUI blocking paths.

### Fixed
- **Multi-Rank MPI + OpenMP Stalls (`GdbRankCoordinator`):** Guarded running-state MI inspection queries, resumed all stopped ranks on `Continue`, allowed dynamic breakpoint updates while ranks execute, and tuned `OMP_NUM_THREADS` / `OMP_WAIT_POLICY=PASSIVE` for responsive hybrid debugging.
- **Secondary-Tab Breakpoint Focus Jump:** Prevented toggling a breakpoint in another source file tab from snapping focus back to the stopped execution file.
- **Atomic Workspace Switching (`MainWindowWorkspace`):** Synchronized `ProjectExplorerWidget` (`FILES`), `TARGET:`, and `TerminalDockWidget` working directory together when opening external workspaces or `.gridlock/workspace.toml` sessions.
- **Control Flow Graph & Decompiler Polish (`DisassemblyView`):** Clamped wide demangled C++ template signatures in CFG basic blocks, left-anchored wide blocks in the viewport, cleared the stuck hand-pan cursor, and honored the `"Show Pseudo-C Decompiler when Source Editor is visible"` preference consistently whenever any source tab is open.
- **File Dialogs & Diagnostics Table Layout (`FileDialogHelper`, `MpiDiagnosticsWidget`, `MpiNetworkLogWidget`):** Defaulted `QFileDialog` to the active workspace, pruned non-existent ghost bookmarks from `sidebarUrls()`, and enabled interactive column resizing without PID truncation in `MPI DIAGNOSTICS` and `NETWORK LOG`.

## [0.8.0] - 2026-11-08

### Added
- **File Tree CRUD Operations & Build Registration (`ProjectExplorerWidget`):** Added context-menu and programmatic operations for creating source/header files, creating folders, renaming (`F2`), and deleting entries, with external filesystem synchronization and 1-click source registration in `meson.build` and `CMakeLists.txt`.
- **Split Source Editors & Dirty Buffer Tracking (`EditorTabManager`, `SourceCodeView`):** Added horizontal (`Split Right`) and vertical (`Split Down`) split editor views, unsaved buffer markers (`*` / `●`) with save/discard prompts, `Ctrl+Shift+S` (*Save All*), Header/Source switching (`F10`), and a scope breadcrumb bar.
- **`clangd` Diagnostics, Hover & AST Navigation (`ClangdLspClient`):** Added inline compiler error and warning underlines (`textDocument/publishDiagnostics`), hover type and Doxygen tooltips (`textDocument/hover`), `F12` go-to-definition (`textDocument/definition`), `Shift+F12` find references (`textDocument/references`), `Shift+F6` AST symbol rename (`textDocument/rename`), and `Ctrl+Space` auto-completion.
- **Git Diff Gutter Indicators (`SourceCodeView`):** Added gutter line markers for added, modified, and deleted lines parsed from unified `git diff` hunks.
- **Configurable Debugger Backend Engine (`PreferencesDialog`, `ConfigManager`):** Added debugger backend selection (`gdb`, `lldb-dap`, `cuda-gdb`, `rocgdb`), custom binary path configuration, and `mpirun` launch argument settings in `Preferences -> Debugger`.
- **12-Theme Palette Catalog (`ThemePalette`, `ThemeManager`):** Expanded the theme engine to 12 built-in themes (8 Dark, 4 Light), adding `Nord`, `One Dark Pro`, `Dracula`, and `One Light`.
- **Live Status Bar Resource Telemetry (`ElfBinaryInspector`, `MainWindow`):** Added real-time per-rank `STACK` and `HEAP` memory usage alongside system `RAM` (in GB/total or `%`) and `CPU %` in the bottom status bar ribbon, with a configurable display format in `Preferences`.
- **5 New MPI Debugging Showcase Examples & Expanded Tutorial (`tutorial/`, `docs/TUTORIAL.md`):** Added `collective_mismatch.cpp`, `ghost_cell_drift.cpp`, `heap_imbalance.cpp`, `tag_mismatch_stall.cpp`, and `simd_struct_watch.cpp` (bringing the suite to 7 runnable examples registered in the `TARGET:` selector) and expanded `docs/TUTORIAL.md` with step-by-step walkthroughs.
- **Static Analysis & Compiler Quality Gates (`sonar-project.properties`, `meson.build`):** Added `sonar-project.properties` for complexity and coverage tracking, ran `cppcheck` and `clang-tidy` sweeps across `src/` and `tests/`, and enforced `-Wall -Wextra -Wpedantic` with zero compiler warnings.

### Changed
- **Default Control Flow Graph & Conditional Decompiler Visibility (`DisassemblyView`):** Defaulted `DisassemblyView` to the multi-block Control Flow Graph (`MAP (CFG)`) view and hid the redundant pseudo-C decompiler pane when the C++ source editor is visible (configurable in `Preferences -> Debugger`).
- **Right-Sidebar Dock Consolidation & Movable Toolbars (`MainWindow`):** Tabified `Watch` into the top-right `VARIABLES | REGISTERS | WATCH` dock tab group above `SERVER RACK` and enabled movable main toolbars (`setMovable(true)`).
- **Documentation Overhaul (`README.md`, `ROADMAP.md`, `docs/*.md`):** Rewrote project documentation, architecture guides, and user manuals in concise developer prose.

### Fixed
- **Live GDB Disassembly CFG Splitting (`DisassemblyView`):** Fixed the `BB:1 E:0` Control Flow Graph collapse when stepping through live GDB disassembly containing `<symbol+offset>xjmp` annotations.
- **Light-Theme Contrast (`ThemeManager`, `MemView`, `ProjectExplorerWidget`):** Fixed light-theme contrast across the `Preferences` category sidebar, binary section ribbon, `FILES | SYMBOLS | STRINGS` toggles, `CODE | REVERSE | MPI` switches, and non-zero `MemView` hex bytes.
- **Main Toolbar Control Sizing (`MainWindowWorkspace`):** Fixed clipped digits in the `RANKS (-np)` spinbox, truncated text in the `TARGET:` dropdown, and oversized `Run Target` button height.
- **Subprocess Pipe Guards (`DapCoordinator`, `LspCoordinator`, `GdbRankCoordinator`, `ClangdLspClient`, `TerminalDockWidget`):** Guarded `QProcess::write` and `closeWriteChannel` calls against closed or unstarted pipes.

## [0.7.0] - 2026-10-30

### Added
- **On-Demand ELF64 Compilation & DWARF `.debug_line` Disassembly Mapping (`ElfBinaryInspector::disassembleSymbolWithDwarf`):** Compiles C/C++ MPI targets on demand with `-g -O0` (`mpicxx` / `mpicc` / `g++`) and parses `.debug_line` and `.text` disassembly via `objdump`, `nm`, and `readelf` for exact bidirectional source-line to instruction-address synchronization.
- **`ClangdLspClient` Virtual-Buffer JSON-RPC 2.0 Expression Autocomplete:** Real `clangd` Language Server Protocol client splicing breakpoint condition expressions into an in-memory C++ translation unit at target line `N` to provide context-aware struct, vector, and local variable completions inside `ConditionalBreakpointDialog` and `SourceCodeView`.
- **Cursor-Anchored `Qt::Popup` Conditional Breakpoint Popover (`ConditionalBreakpointDialog`):** Frameless popover anchored directly beneath the gutter badge displaying target line context, an `Enabled` toggle, `Suspend: All | Rank` radio scope buttons, MPI condition preset pills, and live `clangd` completion.
- **Two-Lane Antialiased Vector Gutter (`SourceCodeView`):** Dedicated `20px` left badge lane rendering `QPainterPath` vector indicators (`Breakpoint` circle, `ConditionalBreakpoint` amber diamond, `ExecutionPc` emerald chevron, and combined ring+chevron) isolated from right-aligned line numbers and editor context menus.
- **36px Left Vertical Tool-Window Icon Rail (`#bottomToolWindowRail`):** Organizes the bottom dock into four linked contextual tool groups (`Debug`, `MPI`, `Terminal`, `Docs`) with a flattened single-row `MPI Diagnostics` header (`Deadlock Analyzer` and `Network Log`).
- **Multi-Distro HPC & System Package Manager (`HpcConsoleWidget`):** Automatic backend discovery (`spack`, `pacman`, `dnf4`/`dnf5`, `apt`, `zypper`, `rpm`, `dpkg-query`, `eb`) with live two-stage local/repository querying and switchable `Table`, `List`, and `Raw` views.
- **16-Directive SLURM `#SBATCH` Auto-Detector (`PreferencesDialogSlurm`):** Parses `.sbatch` / `.sh` job scripts to auto-populate 16 SLURM directives (`--job-name`, `--partition`, `--account`, `--qos`, `--nodes`, `--ntasks`, `--ntasks-per-node`, `--cpus-per-task`, `--gres`, `--mem`, `--time`, `--constraint`, `--reservation`, `--chdir`, `--output`, `--error`) and `module load` toolchains.
- **8 Curated Dark & Light Workstation Themes (`ThemeManager`):** Full palette and QSS propagation across 5 dark themes (`GridLock Slate`, `Obsidian Teal`, `Tokyo Night`, `Catppuccin Mocha`, `Gruvbox Industrial`) and 3 high-contrast light themes (`Daylight Paper`, `Solarized Warm`, `Catppuccin Latte`) with live UI and code font scaling.
- **Splitter-Aware Dock Pop-Out & Redocking:** Supports popping out `Variables`, `Registers`, `Server Rack`, and `Project Explorer` into floating windows with translucent drop-zone overlays and 1-click/double-click redocking across X11 and Wayland.

## [0.6.0] - 2026-06-30

### Added
- **Integrated Interactive Terminal:** Real embedded terminal leveraging `qtermwidget`, providing a full PTY-backed interactive shell inside the IDE as `TerminalDockWidget`.
- **Centralized `VersionManager`:** The `meson.build` file is now the single source of truth for the project version. A `VersionConfig.hpp.in` template is configured at build time, exposing `GRIDLOCK_VERSION_MAJOR`, `GRIDLOCK_VERSION_MINOR`, and `GRIDLOCK_VERSION_PATCH` constants to all C++ translation units via the `VersionManager` API.
- **DAP Exception Handling:** The DAP lifecycle now catches fatal target exceptions (e.g., `SIGFPE`, segfaults). When `DapCoordinator` receives a stopped event with `reason: "exception"`, it emits a `targetCrashed(QString reason)` signal. `MainWindow` connects this signal to display a clean, non-blocking warning dialog rather than leaving the UI in a hung state.
- **Project-Local Configuration Overrides:** `ConfigManager` now implements a two-tier resolution hierarchy. On startup and session load, it checks for `<project_root>/.gridlock/workspace.toml` first. If present, values in that file override global XDG settings (`~/.config/gridlock/config.toml`), enabling fully reproducible, project-portable debug configurations.
- **Automated Stylesheet Asset Bundling:** `Qt-Advanced-Stylesheets` theme assets are now compiled directly into a Qt Resource (`.qrc`) file via a Meson `custom_target`. The generated `acss_resources.qrc` is processed by `qt.compile_resources()`, embedding all style assets into the binary for flawless zero-dependency deployment.
- **Persistent Layout Restoration:** `MainWindow` now saves and restores `QMainWindow::saveGeometry()`, `QMainWindow::saveState()`, and individual dock widget positions between sessions using `QSettings`. The layout is persisted on close and fully restored on the next launch.

### Changed
- **Terminal Architecture Separation:** The old monolithic pseudo-terminal was split into two distinct docks: `MpiNetworkLogWidget` (read-only, captures DAP/GDB stdout streams for MPI Diagnostics) and `TerminalDockWidget` (a live, fully interactive shell via `qtermwidget`).
- **`BreakpointManager` Scoping:** The `BreakpointManager` is now scoped to the active Workspace Directory. All breakpoint paths are stored as absolute paths relative to the project root. This prevents global breakpoint accumulation across projects and eliminates the flood of `<PENDING>` GDB/MI traffic that occurred when stale paths from other workspaces were sent to the debugger on session load.
- **`ProjectWizardDialog` Persistent Memory:** The Project Wizard now automatically re-populates all fields (binary path, arguments, MPI rank count, working directory) with the values from the last session. Fields are persisted via `QSettings` and restored on the next time the wizard is opened.
- **CI Pipeline Overhaul:** The GitHub Actions `release.yml` pipeline was updated to build all Qt6-native subproject dependencies from source on older Ubuntu runners. This includes `lxqt-build-tools`, `qtermwidget`, and `Qt-Advanced-Stylesheets` (pinned to their `2.0.0` tags), ensuring a reproducible and hermetic build environment.

### Fixed
- **Wayland/Niri Dock Regressions:** Resolved compositor-specific regressions affecting dock widget dragging and floating window management under Wayland compositors, specifically the Niri tiling compositor.
- **`mpi_mm.c` Divide-by-Zero Crash:** Fixed a fatal divide-by-zero crash in the MPI matrix multiplication tutorial (`tutorial/mpi_mm.c`) that occurred when the program was executed in singleton mode (rank count of 1) without any worker ranks, causing an integer division by zero when computing the row distribution.

## [0.5.3] - 2026-06-28

### Changed
- **Tooltip Rendering**: Removed heavy LSP Markdown tooltips and the `HoverWidget` to improve UI performance and stability. Reverted to a lightweight, custom `QLabel` plain-jane tooltip for GDB variable evaluations.
- **Tutorial Subsystem**: Decoupled tutorial E2E tests from the main build pipeline, removing them from `meson.build` to migrate to a separate repository.

### Fixed
- **Wayland Tooltip Glitches**: Fixed tooltips rendering as blank white boxes on Wayland compositors by refactoring them to use `Qt::ToolTip | Qt::FramelessWindowHint` without translucent background attributes.
- **Hover Jitter**: Implemented debouncing on `SourceCodeView` to eliminate rapid-fire GDB requests and UI flickering when moving the mouse cursor over the same variable.
- **Variable Tree Performance**: Eliminated eager DAP variable fetches, significantly improving responsiveness and eliminating I/O bottlenecks when stepping through code.

## [0.5.2] - 2026-06-27

### Added
- **Tutorial Mode**: Initial scaffolding for `--tutorial-mode` (Note: This feature is currently a Work In Progress / WIP).

### Fixed
- **DAP Execution**: Fixed DAP `stopOnEntry` stalling the debugger on the assembly entry point instead of hitting user code.
- **LSP Handshake**: Fixed Clangd LSP handshake failing due to a missing `initialized` notification.
- **UI Lifecycle**: Fixed application windowing lifecycle duplicating windows at startup when launching dialogs.

## [0.5.1] - 2026-06-24
- **Global Configuration Engine:** Implemented a new TOML-based `ConfigManager` that persistently stores toolchain paths (`lldb-dap`, `gdb`, `clangd`) and default MPI launch arguments in `~/.config/gridlock/config.toml`.
- **Unified Preferences UI:** Added a multi-page Kate/KDevelop-style sidebar `PreferencesDialog` (Edit -> Preferences) to manage Appearance, Editing, Behavior, Debugger tools, HPC/Cluster settings, SLURM integration, and Docsets.
- **Project Creation Wizard:** Replaced the disjointed "New Project" menu with a linear, multi-page `QWizard`. Includes dynamic MPI launch string generation with quick-toggles for common OpenMPI flags (e.g., `--bind-to core`, `--map-by node`, `--oversubscribe`).
- **Recent Sessions (MRU):** Added a "Recent Sessions" submenu under the File menu, tracking the last 5 loaded workspaces dynamically.
- **Headless CI Support:** Added `xvfb` (X Virtual FrameBuffer) to the GitHub Actions pipeline to allow Qt GUI and DAP parser tests to run successfully on headless Ubuntu runners.

### Changed
- **LSP Toolchain:** `LspCoordinator` now dynamically resolves the `clangd` binary path from the user's global configuration rather than relying on the system `PATH`.
- **Architecture:** Moved away from hardcoded configuration values; MPI execution flags and debugger paths are now injected directly from the `ConfigManager` singleton into the backend coordinators.

### Fixed
- **Workspace State Refresh:** Fixed a critical state bug where loading a new session or workspace failed to visually update the `ProjectExplorerWidget`. The file tree now correctly re-roots upon the `sessionLoaded` signal.
- **Vulkan CI Crash:** Completely purged lingering `QVulkanInstance` boilerplate from `src/main.cpp` that was causing `SIGABRT` compilation failures in environments lacking Vulkan headers.
- **Test Suite Linker Errors:** Fixed a Meson dependency issue where `gridlock_lsp_tests` failed to link against the newly implemented `ConfigManager.cpp`.

[Unreleased]: https://github.com/bnorthern42/GridLock/compare/v0.9.1...HEAD
[0.9.1]: https://github.com/bnorthern42/GridLock/compare/v0.9.0...v0.9.1
[0.9.0]: https://github.com/bnorthern42/GridLock/releases/tag/v0.9.0
