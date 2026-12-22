/**
 * @file test_ui.hpp
 * @brief End-to-end integration test suite for GridLock UI workflows and subsystems.
 *
 * Covers substantive multi-component debugger, MPI, binary/CFG, split-editor,
 * build/launch, terminal, find/replace, persistence, and crash/security regressions.
 */

#pragma once

#include <QObject>
#include <QtTest/QtTest>

namespace gridlock::ui {
class MainWindow;
}  // namespace gridlock::ui

/**
 * @class TestMainWindowUI
 * @brief Substantive UI integration test harness for MainWindow and child subsystems.
 */
class TestMainWindowUI : public QObject {
    Q_OBJECT

private slots:
    /** @brief Installs the offscreen-only Qt stub message allow-list before UI test slots run. */
    void initTestCase();
    /** @brief Hides and sanitizes the shared MainWindow after each UI test slot. */
    void cleanup();
    /** @brief Releases shared MainWindow resources after all UI test slots finish. */
    void cleanupTestCase();


    /** @brief Verifies CFG basic-block layout and branch edge drawing. */
    void testCutterDisassemblyCfgAndBranchFlow();

    /** @brief Verifies hexdump difference tracking and register seek sync. */
    void testCutterHexdumpDiffAndRegisterSeekSync();


    /** @brief Verifies CFG rank divergence badges, minimap, and rack sync. */
    void testCfgRankDivergenceMinimapAndRackSync();

    /** @brief Verifies native ELF64 binary parsing, symbols, .rodata strings, and target loading. */
    void testElfBinaryInspectorAndStaticTargetLoad();

    /** @brief Verifies patched ELF export to disk, unified multi-domain workspace search, and deadlock propagation. */
    void testPatchedElfExportWorkspaceSearchAndDeadlockPropagation();

    /** @brief Verifies toolbar target/rank controls, state-aware debugger action enablement, and synchronized Run -> Step -> Register/Source/Rack -> Stop workflow. */
    void testEndToEndStepDebuggingWorkflowAndToolbarState();

    /** @brief Verifies dynamic statement-based source line mapping, loop back-edge/branch control-flow stepping, and active rank context. */
    void testDynamicSourceMappingLoopBranchSteppingAndRankContext();

    /** @brief Verifies on-demand real ELF compilation, DWARF line mapping, breakpoint-first Run/Continue, and latched toolbar state. */
    void testRealCompiledTargetDwarfMappingBreakpointRunAndLatchedToolbar();

    /** @brief Verifies ClangdLspClient virtual-buffer splicing, JSON-RPC framing, and nested struct/vector expression completion in ConditionalBreakpointDialog. */
    void testClangdLspBreakpointExpressionCompletion();

    /** @brief Verifies ProjectExplorerWidget file/folder CRUD operations, signals, and meson.build/CMakeLists.txt source registration. */
    void testProjectExplorerFileCrudAndBuildRegistration();

    /** @brief Verifies CommandPaletteDialog subsequence fuzzy scoring, prefix filtering (>, @, #), keyboard navigation, and Ctrl+Shift+P / Ctrl+P shortcuts. */
    void testCommandPaletteFuzzyAndNavigation();

    /** @brief Verifies ArrayPlotDialog 1D/2D buffer decoding, summary stats, live stop mutation counts, CSV export, and PointerGraphDialog persistent auto-updating roots with field mutation diffs. */
    void testArrayPlotterAndPersistentPointerGraph();

    /** @brief Verifies GdbRankCoordinator signal disposition/catchpoint MI commands and SignalCatchpointDialog UI integration. */
    void testSignalDispositionAndCatchpoints();

    /** @brief Verifies non-destructive breakpoint enable/disable hollow markers, tbreak, rbreak, and GDB breakpoint command lists. */
    void testBreakpointLifecycleAndCommands();

    /** @brief Verifies Copy-on-Write GDB checkpoints (checkpoint/restart/info/delete), /proc fd/maps safety checks, and CheckpointDialog integration. */
    void testCowCheckpointsAndProcSafety();

    /** @brief Verifies Source/Debug/Binary/MPI progressive disclosure, >=60% startup editor width, non-destructive floating docks, ranks==1 vs ranks==4 ServerRack auto-collapse, 0 fake watch columns, and idle control disablement. */
    void testProgressiveDisclosurePerspectivesAndSingleRank();

    /** @brief Verifies single DisassemblyView context menu + CFG/Decompiler menus, Watch registration/removal/contrast/tooltips, MemView cursor byte offset, and VariableTreeModel tooltips/copy/floating signals. */
    void testCrossViewHandoffsWatchLifecycleAndMemCursor();

    /** @brief Verifies fail-loud build error handling, backend/ptrace preflight recovery, validatePatchBytes + Revert All Patches, confirmation guards, and PointerGraph/ArrayPlot Undo Clear. */
    void testBuildPreflightValidatedPatchingAndSafetyGuards();

    /** @brief Verifies Remote Target dialog field persistence across opens, initial remote attach pause + tutorial tab dismissal, and exited-rank inspection guards with retained ServerRack visibility. */
    void testRemoteTargetPersistenceAndExitedRankGuard();

    /** @brief Verifies remote.toml preset import/export, array and range endpoints, path substitutions, malformed TOML validation, and examples/remote.toml. */
    void testRemoteTomlImportAndValidation();

    /** @brief Verifies SlurmBatchParser directive round-tripping, full 21-field HPC Integration QSettings persistence, binary {FILE} resolution, and end-to-end offline Slurm attach/scancel. */
    void testSlurmParserPersistenceAndLocalBackendWorkflow();


    /** @brief Verifies Fortran frame detection switches ArrayPlotDialog to 1-based bounds, Fortran badge, and column-major layout. */
    void testFortranFrameDetectionAndColumnMajorPlotter();

    /** @brief Verifies GdbMiParser handles GDB 14+ nested-brace locals, multi-arg *stopped frames, watch changelists, and truncated MI input. */
    void testGdbMiNestedBraceLocalsAndStoppedFrame();

    /** @brief Verifies C ABI plugin descriptor bounds, exception firewall, leaked alloc_bytes auto-reclaim, and sanitized MI trace UI export. */
    void testPluginAbiFirewallReclaimAndMiTraceExport();

    /** @brief Verifies Tools -> Plugins -> Manage Plugins... and openPreferences() stack-allocate PreferencesDialog without WA_DeleteOnClose UAF. */
    void testManagePluginsDialogCleanCloseNoUaf();

    /** @brief Verifies virtual buffer auto-focus, live set_lines sync, ShortcutOverride keymap consumption, and per-plugin Tools -> Plugins submenus. */
    void testVirtualBufferFocusKeymapConsumptionAndGroupedMenus();

    /** @brief Verifies unsaved editor buffer guards across workspace switch, split re-orientation, companion seeding, and plugin self-restart. */
    void testUnsavedBufferGuardsAcrossWorkspaceSplitAndRestart();

    /** @brief Verifies generation cancellation in SearchEverywhereEngine, async LSP completion cancellation, and async ProjectSettingsDialog binary discovery. */
    void testAsyncSearchCancellationLspCancelAndProjectBinaries();

    /** @brief Verifies Cancel/reject rollback and Apply/OK staging across PreferencesDialog, ConditionalBreakpointDialog, and AttachProcessDialog. */
    void testDialogCancelRollbackAndApplyStaging();

    /** @brief Verifies GdbConsoleWidget ring-buffer caps (20,000 entries / 16 MiB / 8 KiB truncation) and 120 ms debounced 5,000-line filter rendering. */
    void testGdbConsoleRingBufferCapAndDebouncedFilter();

    /** @brief Verifies mid-session tabs and split panes receive sourceViewCreated signal bindings and CallStackDockWidget has a single context menu. */
    void testMidSessionTabSplitSignalBindingAndCallStackMenu();

    /** @brief Verifies DifferentialGrid::resetWatchValues(), natural allExited inspection dock cleanup, and VariablesDockWidget::clear() m_lastRankStates reset. */
    void testSessionTransitionDifferentialGridAndVariablesReset();

    /** @brief Verifies single startup rebuildToolbarFromLayout(), PluginReportDock creation before restoreState(), and State_v9 / Perspective_v9 / splitter preservation. */
    void testStartupStateV9PerspectiveAndSplitterPersistence();

    /** @brief Verifies corrupted State_v9 dock blobs fall back cleanly to default layout and mid-session workspace switching stays safe with active debugger + floating docks. */
    void testCorruptedStateV9FallbackAndMidSessionWorkspaceSwitch();

    /** @brief Verifies independent secondary split QTabWidget multi-tab lifecycle, active-pane focus highlights, tab-header Move/Split/Close context actions, and ProjectExplorer Open/Split file actions. */
    void testSplitTabBarsTabContextActionsAndProjectExplorerSplits();

    /** @brief Verifies coordinator swap safety across modeless dialogs and VariablesDockWidget, direct ~MainWindow() shutdown, split CSV preview cleanup, secondary-pane file deletion, and PluginHostBridge allocation reclaim. */
    void testCoordinatorSwitchDialogSafetyAndSplitPreviewCleanup();


    /** @brief Verifies parameterized docset SQL & HTML path containment, NewOnly non-truncation, malformed TOML backup, sbatch banner parsing, and JsonRpcFramer header caps. */
    void testSecurityPersistenceSqlNewOnlyAndFramerBounds();

    /** @brief Verifies StructLayoutDialog byte-map/cache-line rendering and MemView (StructType*)0x... typed struct overlays. */
    void testStructLayoutInspectorAndMemViewOverlay();

    /** @brief Verifies CallStackDockWidget STAT-style Merged Parallel Stack tree and ServerRackView dynamic rank sub-group filtering. */
    void testMergedParallelStackAndRankSubGroups();

    /** @brief Verifies OpenMpInspectorWidget region/team/task/barrier rendering and CallStackDockWidget OpenMP runtime frame collapsing. */
    void testOpenMpInspectorAndCallStackCollapsing();

    /** @brief Verifies OpenMpInspectorWidget nested parallel team indented tree, generating/scheduling task lineage, and multi-scope ICV table filtering. */
    void testOpenMpNestedHierarchyAndIcvTable();

    /** @brief Verifies GCC libgomp fallback in OpenMpInspectorWidget, .omp_data_* unpacking in VariablesDockWidget, and Hide OMP folding in CallStackDockWidget. */
    void testLibgompFallbackUnpackedVarsAndHideOmp();

    /** @brief Verifies OpenMpInspectorWidget barrier straggler jump action and AB-BA lock / barrier-inside-critical deadlock banner. */
    void testOpenMpStragglerJumpAndDeadlockDetection();

    /** @brief Verifies OpenMpTaskWidget depend(in|out|inout) blocker DAG/table and single-host CPU/NUMA pinning indicators. */
    void testOpenMpTaskDependGraphAndCpuNumaAffinity();

    /** @brief Verifies MPI Communicator Filter dropdowns across ServerRackView, DifferentialGrid, and CallStackDockWidget (Merged) plus 2D/3D Cartesian grid overlay. */
    void testMpiCommunicatorFilterAndCartesianOverlay();

    /** @brief Verifies WorkstationProxyStyle vector indicators, --ui-showcase, and captures 1200x820 dark/light control screenshots. */
    void testWorkstationProxyStyleAndUiShowcaseCapture();

    /** @brief Verifies multi-tab TerminalSessionContainer create, switch, rename, close, cwd inheritance, and theme reload. */
    void testMultiTabTerminalCreateSwitchRenameAndClose();

    /** @brief Verifies LaunchConfigDialog, environment variable editor, toolbar selector, and Run without Debugger (Ctrl+F5). */
    void testLaunchConfigDialogEnvEditorAndRunWithoutDebugger();

    /** @brief Verifies BuildDiagnosticsDockWidget async QProcess build, filtering, jump-to-source, and editor squiggles. */
    void testBuildDiagnosticsDockJumpAndSquiggles();

    /** @brief Verifies simultaneous Source+Disassembly split coexistence, split-aware orientation adaptation, and file-aware bidirectional sync. */
    void testSimultaneousSourceAndDisassemblySplitSync();



    /** @brief Verifies InlineFindBar Replace + W/.* toggles and FindInFilesDockWidget workspace search/replace + open-buffer sync. */
    void testInlineFindReplaceAndFindInFilesDockSync();

    /** @brief Verifies smart Enter auto-indent, bracket/quote auto-close + matching highlights, and clickable EditorBreadcrumbBar navigation. */
    void testEditorAutoIndentBracketCloseAndBreadcrumbNavigation();

    /** @brief Verifies MPI_Finalize wait-state FINALIZING badges in ServerRackView and MpiDiagnosticsWidget without false deadlock alerts. */
    void testMpiFinalizeBadgeAndDiagnosticsTable();

    /** @brief Verifies StructLayoutDialog standard window chrome, clickable Close button, and case-insensitive QCompleter type autocomplete. */
    void testStructLayoutDialogChromeCloseAndAutocomplete();

    /** @brief Verifies modal/dialog shortcut isolation, focused QLineEdit Edit-menu routing, Go-to-Line prompt, menu mnemonics, and focus rings. */
    void testModalShortcutIsolationEditRoutingMnemonicsAndFocusRings();

    /** @brief Verifies AddressSpaceNavBar Qt::StrongFocus + Left/Right/Enter navigation, live Reduced Motion propagation, Run state, and tooltips. */
    void testAddressSpaceNavBarReducedMotionAndRunFeedback();

    /** @brief Verifies derived MPI_Datatype payload preview column, datatype mismatch highlighting, collective semantic validation, and Jump to Late Rank action. */
    void testMpiDatatypePreviewAndCollectiveValidation();
    void testMpiRmaEpochsAndPersistentRequestAudit();
    void testMpiDeterministicReplayControlsAndPersistence();
    void testHybridMpiOmpTeamDiffAndBreakpointFilters();

    /** @brief Verifies ParaView-style icon Docks & Panels submenu, hidden-by-default OpenMP dock toggle, 4 OpenMP sub-tabs, and zero-clipping alert/DAG metrics. */
    void testViewDocksPanelsIconsAndOpenMpSubTabs();

    /** @brief Verifies persisted breakpoint/eventpoint restore performs zero workspace.toml rewrites while user toggles persist, and ThemeManager hits warm QSS disk cache. */
    void testStartupBreakpointRestoreNoWriteStormAndThemeQssCache();

    /** @brief Verifies hidden docks, inactive bottom tabs, DisassemblyView, and dlopen probes remain lazy at default startup and materialize cleanly on demand. */
    void testLazyDocksBottomTabsAndDeferredDlopen();

    /** @brief Verifies startup theme signature deduplication, runtime theme updates across materialized docks, and post-show plugin/workspace/tutorial deferral. */
    void testStartupThemeDeduplicationAndDeferredPostShowInit();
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
