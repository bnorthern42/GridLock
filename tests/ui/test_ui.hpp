/**
 * @file test_ui.hpp
 * @brief End-to-end integration test suite for GridLock UI workflows and subsystems.
 *
 * Verifies main window docking layout, editor margins, CFG minimap overlays,
 * rank occupancy badges, decompiler syncing, and repository-wide code style audit.
 */

#pragma once

#include <QObject>
#include <QtTest/QtTest>

namespace gridlock::ui {
class MainWindow;
}  // namespace gridlock::ui

/**
 * @class TestMainWindowUI
 * @brief Comprehensive UI integration test harness for MainWindow and all child views.
 */
class TestMainWindowUI : public QObject {
    Q_OBJECT

private slots:
    /** @brief Hides and sanitizes the shared MainWindow after each UI test slot. */
    void cleanup();
    /** @brief Releases shared MainWindow resources after all UI test slots finish. */
    void cleanupTestCase();
    /** @brief Verifies source file loading into the editor. */
    void testSourceFileLoading();

    /** @brief Verifies text editor viewport margin geometry. */
    void testSourceCodeViewportMargins();

    /** @brief Verifies ServerRackView telemetry card updates. */
    void testServerRackStateUpdate();

    /** @brief Verifies assembly syntax highlighting token coloring. */
    void testAsmSyntaxHighlighter();

    /** @brief Verifies source code line highlighting bounds safety. */
    void testSourceCodeHighlightBounds();

    /** @brief Verifies differential memory grid cell expansion. */
    void testDifferentialGridExpansion();

    /** @brief Verifies differential memory grid signal emissions. */
    void testDifferentialGridEmits();

    /** @brief Verifies GDB console log filtering and output formatting. */
    void testGdbConsoleFiltering();

    /** @brief Verifies gutter breakpoint click propagation. */
    void testGutterBreakpointPropagation();

    /** @brief Verifies MIME type and filename icon resolution. */
    void testFileIconProvider();

    /** @brief Verifies cutter dock density and headless snapshot output. */
    void testCutterDockDensityAndSnapshot();

    /** @brief Verifies interactive tutorial breakpoint insertion. */
    void testTutorialBreakpointInjection();

    /** @brief Verifies memory zone grouping and seek bar synchronization. */
    void testCutterZoneGroupingAndSeekBar();

    /** @brief Verifies CFG basic-block layout and branch edge drawing. */
    void testCutterDisassemblyCfgAndBranchFlow();

    /** @brief Verifies hexdump difference tracking and register seek sync. */
    void testCutterHexdumpDiffAndRegisterSeekSync();

    /** @brief Verifies symbol tree sidebar and address space nav ribbon. */
    void testSymbolSidebarAndNavRibbon();

    /** @brief Verifies dock resizability constraints and xref decompiler sync. */
    void testDockResizabilityAndXrefDecompiler();

    /** @brief Verifies memory view toolbar layout without text truncation. */
    void testMemViewToolbarNoTruncationAndDisassemblyLayout();

    /** @brief Verifies offscreen launch mode and preferred screen selection. */
    void testOffscreenDefaultAndPreferredScreenRouting();

    /** @brief Verifies address history back/forward navigation and bookmarks. */
    void testNavigationHistoryStringsAndBookmarks();

    /** @brief Verifies multi-language decompiler and source code fallback. */
    void testCfgGraphDecompilerLanguagesAndSourceFallback();

    /** @brief Verifies CFG rank divergence badges, minimap, and rack sync. */
    void testCfgRankDivergenceMinimapAndRackSync();

    /** @brief Verifies dynamic rank telemetry without constructor mocks. */
    void testDynamicRankSyncWithoutHardcodedConstructorMocks();

    /** @brief Verifies native ELF64 binary parsing, symbols, .rodata strings, and target loading. */
    void testElfBinaryInspectorAndStaticTargetLoad();

    /** @brief Verifies interactive Xref extraction, incoming/outgoing call graph analysis, and inspector dialog sync. */
    void testInteractiveXrefInspectorAndCallGraphSync();

    /** @brief Verifies patched ELF export to disk, unified multi-domain workspace search, and deadlock propagation. */
    void testPatchedElfExportWorkspaceSearchAndDeadlockPropagation();

    /** @brief Verifies workstation UI cohesion across all bottom tabs and F1 docset lookup. */
    void testWorkstationUiCohesionAndIntegratedDocViewer();

    /** @brief Verifies cross-pane workflow bridges (Evaluator/Variables -> Watch, Disassembly context actions -> Reference Manual). */
    void testCrossPaneWorkflowBridgesAndContextActions();

    /** @brief Verifies toolbar target/rank controls, state-aware debugger action enablement, and synchronized Run -> Step -> Register/Source/Rack -> Stop workflow. */
    void testEndToEndStepDebuggingWorkflowAndToolbarState();

    /** @brief Verifies bidirectional SourceCodeView <-> DisassemblyView line/address sync and Code/Reverse/MPI workspace perspective switching. */
    void testSourceToAssemblySyncAndWorkspacePerspectives();

    /** @brief Verifies breakpoint-aware Run Target / Continue execution, granular source-to-RIP line mapping, and CFG active instruction markers. */
    void testBreakpointAwareRunContinueAndActiveCfgInstructionMarker();

    /** @brief Verifies dynamic statement-based source line mapping, loop back-edge/branch control-flow stepping, and active rank context. */
    void testDynamicSourceMappingLoopBranchSteppingAndRankContext();

    /** @brief Verifies Seek in Memory View tab switching, base address update, and mnemonic F1 doc lookup. */
    void testSeekInMemoryViewAndMnemonicDocLookup();

    /** @brief Verifies smart Meson/CMake/Make/SingleFileMPI build system detection and Terminal build/clean/rebuild workflow. */
    void testSmartBuildSystemDetectionAndTerminalBuildCleanWorkflow();

    /** @brief Verifies TerminalDockWidget eventFilter font/geometry lock during PreferencesDialog, Light Mode contrast, and ReferenceManualWidget docset auto-preview. */
    void testTerminalDialogEventFilterLightModeContrastAndDocsetAutoDetect();

    /** @brief Verifies selecting a target in #toolbarTargetSelector switches SourceCodeView, DisassemblyView, and Build/Clean target paths. */
    void testTargetSelectorSwitchesSourceDisassemblyAndBuildCommands();

    /** @brief Verifies Edit menu actions, dynamic UI/Code font scaling across QSS and editors, and 6 curated themes with human-readable titles. */
    void testEditMenuActionsDynamicFontScalingAndCuratedThemes();

    /** @brief Verifies two-lane vector gutter geometry, distinct breakpoint/conditional/PC marker states, and non-overlapping antialiased rendering. */
    void testModernVectorGutterIconsAndCombinedBreakpointPcState();

    /** @brief Verifies on-demand real ELF compilation, DWARF line mapping, breakpoint-first Run/Continue, and latched toolbar state. */
    void testRealCompiledTargetDwarfMappingBreakpointRunAndLatchedToolbar();

    /** @brief Verifies gutter hover ghost preview tracking and cursor-anchored breakpoint popover controls/positioning. */
    void testAnchoredBreakpointPopoverAndGutterHover();

    /** @brief Verifies gutter QContextMenuEvent isolation from editor viewport menu and clean rollback of canceled breakpoints. */
    void testGutterRightClickSuppressesEditorContextMenuAndCancelsCleanly();

    /** @brief Verifies floating dock pop-out, drag-back redocking via drop zone, and 1-click/double-click restore. */
    void testFloatingDockPopOutAndDragBackRedock();

    /** @brief Verifies Preferences sidebar inactive contrast, luminance palette swatches, 15+ terminal fonts, and SLURM script auto-detection. */
    void testPreferencesSidebarContrastTerminalFontsAndSlurmAutoDetect();

    /** @brief Verifies multi-distro package manager auto-detection, Spack/Pacman/DNF/APT/Zypper CLI output parsing, and Table/List/Raw display views. */
    void testMultiDistroPackageManagerParsingAndViewModes();

    /** @brief Verifies ClangdLspClient virtual-buffer splicing, JSON-RPC framing, and nested struct/vector expression completion in ConditionalBreakpointDialog. */
    void testClangdLspBreakpointExpressionCompletion();

    /** @brief Verifies full workstation light theme propagation, non-colliding palette swatches, and theme switching. */
    void testFullWorkstationLightThemePropagationAndLineCountHeadroom();

    /** @brief Verifies editable SourceCodeView, live editor LSP completion, modern chained breakpoint popover, and theme persistence. */
    void testEditableSourceViewModernLspPopupAndThemePersistence();

    /** @brief Verifies ProjectExplorerWidget file/folder CRUD operations, signals, and meson.build/CMakeLists.txt source registration. */
    void testProjectExplorerFileCrudAndBuildRegistration();

    /** @brief Verifies SourceCodeView unified Git diff gutter parsing/markers and PreferencesDialog debugger engine selector. */
    void testGitDiffGutterAndDebuggerEngineSelector();

    /** @brief Verifies CommandPaletteDialog subsequence fuzzy scoring, prefix filtering (>, @, #), keyboard navigation, and Ctrl+Shift+P / Ctrl+P shortcuts. */
    void testCommandPaletteFuzzyAndNavigation();

    /** @brief Verifies ProgrammerCalculatorDialog Hex/Dec/Oct/Bin conversion, word width masking, 64-bit toggle grid, BSWAP, expression evaluator, Command Palette, and Preferences integration. */
    void testProgrammerCalculatorBasesAndBits();

    /** @brief Verifies ArrayPlotDialog 1D/2D buffer decoding, summary stats, live stop mutation counts, CSV export, and PointerGraphDialog persistent auto-updating roots with field mutation diffs. */
    void testArrayPlotterAndPersistentPointerGraph();

    /** @brief Verifies GdbRankCoordinator signal disposition/catchpoint MI commands and SignalCatchpointDialog UI integration. */
    void testSignalDispositionAndCatchpoints();

    /** @brief Verifies GdbConsoleWidget persistent gdb_history, Up/Down draft preservation, Ctrl+R reverse search, and Tab completion popup. */
    void testGdbConsoleReadlineErgonomics();

    /** @brief Verifies nexti, Ctrl+F10 Run to Cursor, draggable gutter PC jump, lexical scope hazard guard, Force Early Return, and shortcut uniqueness. */
    void testNonLinearExecutionControl();

    /** @brief Verifies non-destructive breakpoint enable/disable hollow markers, tbreak, rbreak, and GDB breakpoint command lists. */
    void testBreakpointLifecycleAndCommands();

    /** @brief Verifies Copy-on-Write GDB checkpoints (checkpoint/restart/info/delete), /proc fd/maps safety checks, and CheckpointDialog integration. */
    void testCowCheckpointsAndProcSafety();

    /** @brief Verifies real QSplitter non-overlapping split editors and Ctrl+F inline search vs Ctrl+G seek bar focus. */
    void testSplitEditorQSplitterAndInlineFindBar();

    /** @brief Verifies <1040px MainToolbar consolidation, F10/F11/Shift+F11 source stepping, F4 Header/Source, single Stop, and state-aware tooltips. */
    void testConsolidatedToolbarSourceSteppingAndTooltips();

    /** @brief Verifies Source/Debug/Binary/MPI progressive disclosure, >=60% startup editor width, non-destructive floating docks, ranks==1 vs ranks==4 ServerRack auto-collapse, 0 fake watch columns, and idle control disablement. */
    void testProgressiveDisclosurePerspectivesAndSingleRank();

    /** @brief Verifies single DisassemblyView context menu + CFG/Decompiler menus, Watch registration/removal/contrast/tooltips, MemView cursor byte offset, and VariableTreeModel tooltips/copy/floating signals. */
    void testCrossViewHandoffsWatchLifecycleAndMemCursor();

    /** @brief Verifies fail-loud build error handling, backend/ptrace preflight recovery, validatePatchBytes + Revert All Patches, confirmation guards, and PointerGraph/ArrayPlot Undo Clear. */
    void testBuildPreflightValidatedPatchingAndSafetyGuards();

    /** @brief Verifies Remote Target dialog field persistence across opens, initial remote attach pause + tutorial tab dismissal, and exited-rank inspection guards with retained ServerRack visibility. */
    void testRemoteTargetPersistenceAndExitedRankGuard();

    /** @brief Verifies RemoteTargetDialogState QSettings round-trip across MainWindow restarts and single-rank QEMU gdbstub attach/detach. */
    void testRemoteTargetQSettingsAndQemuStubAttach();

    /** @brief Verifies remote.toml preset import/export, array and range endpoints, path substitutions, malformed TOML validation, and examples/remote.toml. */
    void testRemoteTomlImportAndValidation();

    /** @brief Verifies Submit Slurm Job File menu action is hidden by default and dynamically toggled via HPC / Cluster settings opt-in checkbox. */
    void testSlurmFileMenuOptInToggle();

    /** @brief Verifies SlurmBatchParser directive round-tripping, full 21-field HPC Integration QSettings persistence, binary {FILE} resolution, and end-to-end offline Slurm attach/scancel. */
    void testSlurmParserPersistenceAndLocalBackendWorkflow();

    /** @brief Verifies PROJECT / SYMBOLS FILES recursive fuzzy search, auto-expand, ignored build dirs, and collapsed restore on clear. */
    void testProjectFilesFuzzySearch();

    /** @brief Verifies Fortran frame detection switches ArrayPlotDialog to 1-based bounds, Fortran badge, and column-major layout. */
    void testFortranFrameDetectionAndColumnMajorPlotter();

    /** @brief Verifies GdbMiParser handles GDB 14+ nested-brace locals, multi-arg *stopped frames, watch changelists, and truncated MI input. */
    void testGdbMiNestedBraceLocalsAndStoppedFrame();

    /** @brief Verifies GdbRankCoordinator::resolveMpiLdLibraryPath preserves user MPI stacks and LocalSlurmBackend destructor cancels active jobs non-blockingly. */
    void testMpiLdLibraryPathAndSlurmDestructorCancel();

    /** @brief Verifies C ABI plugin descriptor bounds, exception firewall, leaked alloc_bytes auto-reclaim, and sanitized MI trace UI export. */
    void testPluginAbiFirewallReclaimAndMiTraceExport();

    /** @brief Verifies GdbRankCoordinator::buildGdbBaseArgs --nx default/opt-in behavior and Preferences -> Debugger checkbox round-trip. */
    void testGdbInitOptInFlagAndPreferencesToggle();

    /** @brief Verifies MpiLauncherCommandBuilder version classification, OpenMPI vs MPICH/Intel vs Custom flags, and ProjectWizard preview. */
    void testMpiLauncherFamilyClassificationAndFlags();

    /** @brief Verifies Tools -> Plugins -> Manage Plugins... and openPreferences() stack-allocate PreferencesDialog without WA_DeleteOnClose UAF. */
    void testManagePluginsDialogCleanCloseNoUaf();

    /** @brief Verifies unsaved editor buffer guards across workspace switch, split re-orientation, companion seeding, and plugin self-restart. */
    void testUnsavedBufferGuardsAcrossWorkspaceSplitAndRestart();

    /** @brief Verifies modified editor tabs flush to disk before ensureTargetBinaryCompiled(), buildTargetWorkflow(), and rebuildTargetWorkflow(). */
    void testAutoSaveModifiedTabsBeforeCompilation();

    /** @brief Verifies non-blocking About dialog, async single-file compilation, and timeout-safe MpiLauncherCommandBuilder cache behavior. */
    void testAsyncBuildAboutDialogAndLauncherProbeCache();

    /** @brief Verifies generation cancellation in SearchEverywhereEngine, async LSP completion cancellation, and async ProjectSettingsDialog binary discovery. */
    void testAsyncSearchCancellationLspCancelAndProjectBinaries();

    /** @brief Verifies Cancel/reject rollback and Apply/OK staging across PreferencesDialog, ConditionalBreakpointDialog, and AttachProcessDialog. */
    void testDialogCancelRollbackAndApplyStaging();

    /** @brief Verifies light-theme contrast (>= 4.5:1) in MpiNetworkLogWidget and Q_INVOKABLE reloadStyle() across console/manual/profiler widgets. */
    void testLightThemeContrastAndConsoleReloadStyle();

    /** @brief Verifies GdbConsoleWidget ring-buffer caps (20,000 entries / 16 MiB / 8 KiB truncation) and 120 ms debounced 5,000-line filter rendering. */
    void testGdbConsoleRingBufferCapAndDebouncedFilter();

    /** @brief Verifies async MemoryProfilerWidget::refreshAllRanks(), capped ArrayPlotCanvas legend + Fortran Z-slice hover, and VariableTreeModel path keys. */
    void testAsyncProfilerFortranHoverAndVariableTreePathKeys();

    /** @brief Verifies 20pt font-metric control heights, ProjectWizard/Preferences scroll areas, and 1366x768 screen clamping with popup flip. */
    void testFontMetricControlHeightsAndScreenClamping();

    /** @brief Verifies mid-session tabs and split panes receive sourceViewCreated signal bindings and CallStackDockWidget has a single context menu. */
    void testMidSessionTabSplitSignalBindingAndCallStackMenu();

    /** @brief Verifies Alt+B toggles breakpoints under GDB, all 13 MainWindow shortcuts register in ShortcutManager, and TerminalDockWidget handles Ctrl+A..Z and \\x0c clear. */
    void testAltBGdbBreakpointRegisteredShortcutsAndTerminalCtrlChords();

    /** @brief Verifies multi-tab and split-pane synchronization of execution PC highlights, breakpoints, inline ghosts, and theme reloads. */
    void testMultiTabSplitExecutionPcGhostsBreakpointsAndThemeSync();

    /** @brief Verifies DifferentialGrid::resetWatchValues(), natural allExited inspection dock cleanup, and VariablesDockWidget::clear() m_lastRankStates reset. */
    void testSessionTransitionDifferentialGridAndVariablesReset();

    /** @brief Verifies single startup rebuildToolbarFromLayout(), PluginReportDock creation before restoreState(), and State_v9 / Perspective_v9 / splitter preservation. */
    void testStartupStateV9PerspectiveAndSplitterPersistence();

    /** @brief Verifies ProjectWizard validatePage/projectName/mpiExecutable, AttachProcessDialog empty-selection guard, gdbserver port overflow check, clangd/shell restart hooks, and Spack FailedToStart recovery. */
    void testWizardPortAttachValidationClangdRestartAndSpackError();

    /** @brief Verifies ConditionalBreakpointDialog and LspCompletionPopup light-theme palette, >= 4.5:1 contrast, zero bottom-button overlap, and rendered screenshots. */
    void testBreakpointDialogLightThemeAndNoButtonOverlap();

    /** @brief Verifies independent secondary split QTabWidget multi-tab lifecycle, active-pane focus highlights, tab-header Move/Split/Close context actions, and ProjectExplorer Open/Split file actions. */
    void testSplitTabBarsTabContextActionsAndProjectExplorerSplits();

    /** @brief Verifies coordinator swap safety across modeless dialogs and VariablesDockWidget, direct ~MainWindow() shutdown, split CSV preview cleanup, secondary-pane file deletion, and PluginHostBridge allocation reclaim. */
    void testCoordinatorSwitchDialogSafetyAndSplitPreviewCleanup();

    /** @brief Verifies Q_OBJECT/Q_INVOKABLE/Q_PROPERTY meta-objects, VariableTreeModel/CsvVirtualTableModel contracts, CalculatorEngine 2^63 & shift safety, and 2D slice math. */
    void testMetaObjectContractsModelBoundsAndNumericSafety();

    /** @brief Verifies parameterized docset SQL & HTML path containment, NewOnly non-truncation, malformed TOML backup, sbatch banner parsing, MemoryBoundsValidator sizing, and JsonRpcFramer header caps. */
    void testSecurityPersistenceSqlNewOnlyAndFramerBounds();

    /** @brief Verifies KeySequenceRecorderWidget shortcut exemption, MpiDiagnosticsWidget exclusivity/filtering, RegisterView theme diff preservation, ServerRackView 0x/rankId=0 parsing, and SpackManager log preservation. */
    void testDocksDialogsStateAndConsoleSync();

    /** @brief Verifies StructLayoutDialog byte-map/cache-line rendering and MemView (StructType*)0x... typed struct overlays. */
    void testStructLayoutInspectorAndMemViewOverlay();

    /** @brief Verifies CallStackDockWidget STAT-style Merged Parallel Stack tree and ServerRackView dynamic rank sub-group filtering. */
    void testMergedParallelStackAndRankSubGroups();

    /** @brief Verifies OpenMpInspectorWidget region/team/task/barrier rendering and CallStackDockWidget OpenMP runtime frame collapsing. */
    void testOpenMpInspectorAndCallStackCollapsing();

    /** @brief Verifies WorkstationProxyStyle vector indicators, --ui-showcase, and captures 1200x820 dark/light control screenshots. */
    void testWorkstationProxyStyleAndUiShowcaseCapture();

    /** @brief Verifies multi-tab TerminalSessionContainer create, switch, rename, close, cwd inheritance, and theme reload. */
    void testMultiTabTerminalCreateSwitchRenameAndClose();

    /** @brief Verifies C/C++ code folding, nested fold preservation, gutter chevron click, keyboard shortcuts, and auto-unfold. */
    void testCodeFoldingWorkflowAndAutoUnfold();

    /** @brief Verifies LaunchConfigDialog, environment variable editor, toolbar selector, and Run without Debugger (Ctrl+F5). */
    void testLaunchConfigDialogEnvEditorAndRunWithoutDebugger();

    /** @brief Verifies BuildDiagnosticsDockWidget async QProcess build, filtering, jump-to-source, and editor squiggles. */
    void testBuildDiagnosticsDockJumpAndSquiggles();

    /** @brief Verifies two-tier UI/code typography separation, AppearanceSettingsPage INI persistence, and unclipped #MainToolbar controls. */
    void testTwoTierTypographyAndUnclippedToolbarControls();

    /** @brief Verifies 2-zone right-sidebar dock stack, full un-truncated tab labels, legacy State_v9 un-jamming, and CFG minimap corner overlay. */
    void testRightSidebarTwoZoneTabsAndMinimapCornerOverlay();

    /** @brief Verifies simultaneous Source+Disassembly split coexistence, split-aware orientation adaptation, and file-aware bidirectional sync. */
    void testSimultaneousSourceAndDisassemblySplitSync();

    /** @brief Verifies Edit menu Revert All Patches relocation, unclipped #disasmModeBadge in split view, and unclipped CallStackDockWidget controls at 280px. */
    void testEditMenuRevertPatchesAndUnclippedSplitHeaders();

    /** @brief Verifies unified default/dynamic UI font scale across all chrome and suppression of duplicate #customDockHeader bars on tabified docks. */
    void testUnifiedUiFontScaleAndNoDuplicateTabDockHeaders();

    /** @brief Verifies default native Qt/WM window chrome, opt-in vector menu-bar window controls, zero stray menu underscores, and dark/light menu renders. */
    void testNativeWindowChromeAndCleanMenuBarRendering();

    /** @brief Verifies end-to-end Reconfigure Build Directory (Meson/CMake initial + reconfigure + fallback diagnostic) and natural QStyle #MainToolbar sizing. */
    void testReconfigureBuildDirectoryAndNaturalToolbarSizing();

    /** @brief Verifies CallStackDockWidget #, Function, Location, Address columns and 2-row Thread/Single/Merged/Hide OMP controls fit unclipped in a 280px right dock. */
    void testCallStackDockColumnsAndControlsFitNarrowRightSidebar();

    /** @brief Verifies InlineFindBar Replace + W/.* toggles and FindInFilesDockWidget workspace search/replace + open-buffer sync. */
    void testInlineFindReplaceAndFindInFilesDockSync();

    /** @brief Verifies smart Enter auto-indent, bracket/quote auto-close + matching highlights, and clickable EditorBreadcrumbBar navigation. */
    void testEditorAutoIndentBracketCloseAndBreadcrumbNavigation();

    /** @brief Verifies WorkstationProxyStyle vector PE_IndicatorMenuCheckMark rendering, clean QMenu::indicator QSS, and aligned dark/light #menuView items. */
    void testCheckableMenuIndicatorsAndViewMenuUx();

    /** @brief Verifies AboutDialog renders version 0.11.0 cleanly with no stale 0.10.0 text. */
    void testReleaseVersionAndAboutDialog();
};

namespace gridlock::tests {

/** @brief Returns true when opt-in tracked screenshot regeneration is enabled via environment variable. */
bool shouldUpdateTrackedScreenshots();

/**
 * @brief Writes @p image to `docs/screenshots/<fileName>` only when `GRIDLOCK_UPDATE_SCREENSHOTS=1` is set;
 *        otherwise verifies PNG serialization into @p tempDirPath without dirtying tracked repository assets.
 */
bool saveScreenshotOrVerifyInTemp(const QImage& image,
                                  const QString& trackedScreenshotsDir,
                                  const QString& fileName,
                                  const QString& tempDirPath,
                                  qint64 minBytes = 5000);

/**
 * @brief Returns a clean, reset shared MainWindow instance so integration slots avoid redundant full-window boots.
 */
gridlock::ui::MainWindow& acquireSharedMainWindow(int width = 1440, int height = 900);

/**
 * @brief Destroys the shared MainWindow instance (used before cold-boot or standalone theme-switch slots).
 */
void releaseSharedMainWindow();

}  // namespace gridlock::tests

