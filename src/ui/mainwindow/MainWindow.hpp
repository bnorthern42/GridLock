/**
 * @file MainWindow.hpp
 * @brief Declaration of the primary application window for GridLock.
 *
 * Defines the MainWindow class, hosting the four-zone dockable workbench,
 * multi-rank MPI coordination views, cross-pane address navigation, disassembly
 * and decompiler synchronization, and session lifecycle management.
 */

#pragma once

#include "MainWindowInternal.hpp"
#include "MainWindowTypes.hpp"

namespace gridlock::ui {

/**
 * @class MainWindow
 * @brief Central workstation window integrating all parallel debugging and disassembly views.
 *
 * @par Threading & Lifetime
 * Owns the top-level dock layout, perspectives, and toolbars on the GUI thread. Coordinates
 * `IBackendCoordinator` (`GdbRankCoordinator` / `DapCoordinator`) lifetimes so live rank
 * processes and socket notifiers are torn down before child dock widgets are destroyed.
 */
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    /** @brief Constructs the MainWindow and initializes UI subsystems. */
    explicit MainWindow(QWidget* parent = nullptr);

    /** @brief Virtual destructor shutting down live coordinators before child dock teardown. */
    ~MainWindow() override;

    using WorkspaceSearchResult = gridlock::ui::WorkspaceSearchResult;
    using DockHomeSlot = gridlock::ui::DockHomeSlot;

    /// @name Subview Accessors
    /// @{
    ServerRackView* serverRackView();
    const ServerRackView* serverRackView() const noexcept;
    EditorTabManager* editorTabManager() noexcept;
    const EditorTabManager* editorTabManager() const noexcept;
    SourceCodeView* sourceCodeView();
    const SourceCodeView* sourceCodeView() const;
    SourceCodeView* getSourceCodeView();
    const SourceCodeView* getSourceCodeView() const;
    DisassemblyView* disassemblyView();
    const DisassemblyView* disassemblyView() const noexcept;
    ReferenceManualWidget* referenceManualWidget();
    const ReferenceManualWidget* referenceManualWidget() const noexcept;
    DifferentialGrid* differentialGrid() noexcept;
    const DifferentialGrid* differentialGrid() const noexcept;
    TerminalDockWidget* terminalDock();
    const TerminalDockWidget* terminalDock() const noexcept;
    TerminalSessionContainer* terminalSessionContainer();
    const TerminalSessionContainer* terminalSessionContainer() const noexcept;
    MpiNetworkLogWidget* networkLog();
    const MpiNetworkLogWidget* networkLog() const;
    GdbConsoleWidget* gdbConsoleWidget();
    const GdbConsoleWidget* gdbConsoleWidget() const noexcept;
    MemView* memView();
    const MemView* memView() const noexcept;
    RegisterView* registerView();
    const RegisterView* registerView() const noexcept;
    ProjectExplorerWidget* projectExplorerWidget() noexcept;
    const ProjectExplorerWidget* projectExplorerWidget() const noexcept;
    SymbolsDockWidget* symbolsDockWidget();
    const SymbolsDockWidget* symbolsDockWidget() const noexcept;
    gridlock::core::ElfBinaryInspector* elfInspector() noexcept;
    const gridlock::core::ElfBinaryInspector* elfInspector() const noexcept;
    gridlock::VariablesDockWidget* variablesDockWidget() noexcept;
    const gridlock::VariablesDockWidget* variablesDockWidget() const noexcept;
    CallStackDockWidget* callStackDockWidget() noexcept;
    const CallStackDockWidget* callStackDockWidget() const noexcept;
    BreakpointsDockWidget* breakpointsDockWidget() noexcept;
    const BreakpointsDockWidget* breakpointsDockWidget() const noexcept;
    ExecutionControlDock* executionControlDock() noexcept;
    const ExecutionControlDock* executionControlDock() const noexcept;
    MpiDiagnosticsWidget* mpiDiagnosticsWidget();
    const MpiDiagnosticsWidget* mpiDiagnosticsWidget() const noexcept;
    OpenMpInspectorWidget* openMpInspectorWidget();
    const OpenMpInspectorWidget* openMpInspectorWidget() const noexcept;
    CaliperReportWidget* caliperReportWidget();
    const CaliperReportWidget* caliperReportWidget() const noexcept;
    FindInFilesDockWidget* findInFilesDock();
    const FindInFilesDockWidget* findInFilesDock() const noexcept;
    GitDockWidget* gitDockWidget();
    ExpressionEvaluatorWidget* expressionEvaluatorWidget();
    const ExpressionEvaluatorWidget* expressionEvaluatorWidget() const noexcept;
    gridlock::core::mpi::MpiCommunicatorRegistry* mpiCommunicatorRegistry() noexcept;
    const gridlock::core::mpi::MpiCommunicatorRegistry* mpiCommunicatorRegistry() const noexcept;
    MpiCartesianGridWidget* serverRackCartesianGrid();
    const MpiCartesianGridWidget* serverRackCartesianGrid() const noexcept;
    [[nodiscard]] bool isDockMaterialized(const QString& dockObjectName) const;
    [[nodiscard]] bool isBottomTabMaterialized(const QString& tabObjectName) const;
    [[nodiscard]] bool isDisassemblyMaterialized() const noexcept;
    void openTerminal();
    void openMemoryView();
    void openReferenceManual();
    ArrayPlotDialog* arrayPlotDialog() noexcept;
    const ArrayPlotDialog* arrayPlotDialog() const noexcept;
    CheckpointDialog* checkpointDialog() noexcept;
    const CheckpointDialog* checkpointDialog() const noexcept;
    PointerGraphDialog* pointerGraphDialog() noexcept;
    const PointerGraphDialog* pointerGraphDialog() const noexcept;
    CommandPaletteDialog* commandPaletteDialog() noexcept;
    const CommandPaletteDialog* commandPaletteDialog() const noexcept;
    ProgrammerCalculatorDialog* programmerCalculatorDialog() noexcept;
    const ProgrammerCalculatorDialog* programmerCalculatorDialog() const noexcept;
    StructLayoutDialog* structLayoutDialog() noexcept;
    const StructLayoutDialog* structLayoutDialog() const noexcept;
    PluginReportDockWidget* pluginReportDockWidget() noexcept;
    const PluginReportDockWidget* pluginReportDockWidget() const noexcept;
    gridlock::core::plugins::PluginManager* pluginManager();
    const gridlock::core::plugins::PluginManager* pluginManager() const noexcept;
    KeySequenceDispatcher* keySequenceDispatcher() noexcept;
    KeyChordDispatcher* keyChordDispatcher() noexcept { return keySequenceDispatcher(); }
    [[nodiscard]] bool isPluginSubsystemInitialized() const noexcept;
    IBackendCoordinator* coordinator() noexcept;
    const IBackendCoordinator* coordinator() const noexcept;
    int focusedRank() const;
    int configuredRankCount() const;
    const std::unordered_map<int, RankState>& latestRankStates() const;

    /// @}

    /// @name Execution, Launch & Stepping Workflows
    /// @{
    /** @brief Launches an MPI debug session on @p binaryPath with @p ranks processes. */
    void startDebuggingSession(const QString& binaryPath, int ranks);
    /** @brief Returns whether an interactive or live debugging session is currently active. */
    bool isDebugSessionActive() const;
    /** @brief Returns whether zero-breakpoint launches automatically pause at `main()`. */
    bool stopAtMainOnLaunch() const;
    /** @brief Enables or disables automatic temporary `main()` breakpoint insertion on launch. */
    void setStopAtMainOnLaunch(bool enabled);
    /** @brief Applies a CLI positional target binary/workspace/source path and `-- <program_args...>`. */
    bool applyCliLaunchOptions(const QString& targetPath, const QStringList& programArgs);
    /** @brief Applies validated CLI automation options (`--ranks`, `--session`, `--attach`, `--remote`, `--core`). */
    bool applyCliAutomationOptions(int ranks, qint64 attachPid, const QString& remoteEndpoint,
                                   const QString& coreFilePath, const QString& sessionName,
                                   QString* outError = nullptr);
    /** @brief Returns the last CLI automation dispatch error, or empty if the last call succeeded. */
    QString lastCliAutomationError() const;
    /** @brief Starts the target debugging workflow, spawning configured MPI ranks and pausing at entry. */
    void startTargetWorkflow();
    /** @brief Starts or restarts the active debugging session (`<leader> d r`). */
    void runOrRestartDebugWorkflow();
    /** @brief Opens and focuses the MPI Server Rack rank selector (`<leader> m r`). */
    void openMpiRankSelector();
    /** @brief Opens the MPI Collective Alignment & Message Queue diagnostics view (`<leader> m q`). */
    void openMpiCollectiveQueueView();
    /** @brief Opens and focuses the MPI Cartesian Topology grid in Server Rack (`<leader> m t`). */
    void openMpiTopologyView();
    /** @brief Opens and focuses the OpenMP Teams/Barriers/Stragglers Inspector (`<leader> m s`). */
    void openOpenMpStragglersView();
    /** @brief Evaluates vetoable `DebugLaunchPre` plugin autocmds before launching @p targetBinaryPath; returns true if vetoed. */
    bool checkPluginDebugLaunchVeto(const QString& targetBinaryPath, int rankCount);
    /** @brief Executes the active target or launch configuration directly via QProcess without GDB/DAP (`Ctrl+F5`). */
    bool runTargetWithoutDebuggerWorkflow();
    /** @brief Terminates any running non-debugger execution process cleanly. */
    void stopNonDebugRunProcess();
    /** @brief Returns true when a non-debugger `Ctrl+F5` run process is currently active. */
    bool isNonDebugRunActive() const;
    /** @brief Reloads `#toolbarLaunchConfigSelector` entries from LaunchConfigManager for the active workspace. */
    void refreshLaunchConfigSelector();
    /** @brief Opens the unified Run / Debug Configurations hub (`LaunchConfigDialog`). */
    void openLaunchConfigurationsDialog();
    /** @brief Opens the unified Run / Debug Configurations hub pre-selected on @p initialProviderId. */
    void openUnifiedLaunchConfigurationsDialog(const QString& initialProviderId,
                                               const QString& targetPath = QString(),
                                               bool nonModal = false);
    /** @brief Steps the focused rank by one machine instruction and synchronizes all inspection views. */
    bool stepInstructionWorkflow();
    /** @brief Continues execution from current PC until the next active breakpoint or exit. */
    bool continueExecutionWorkflow();
    /** @brief Terminates the active debugging session and resets the workstation to IDLE state. */
    void stopTargetWorkflow();
    /** @brief Synchronously disconnects signals and stops/reaps active debug sessions during shutdown. */
    void shutdownActiveSessionSync();
    /** @brief Returns true once window close or destructor teardown has started. */
    bool isShuttingDown() const;
    /** @brief Steps over the current source line on the active execution scope. */
    bool stepOverWorkflow();
    /** @brief Steps into the callee on the active execution scope. */
    bool stepIntoWorkflow();
    /** @brief Finishes the current stack frame on the active execution scope. */
    bool stepOutWorkflow();
    /** @brief Interrupts/pauses execution on the active execution scope. */
    bool pauseRankWorkflow();
    /** @brief Steps backward over the previous source line (`-exec-next --reverse` / DAP `stepBack`). */
    bool reverseStepOverWorkflow();
    /** @brief Runs backward in recorded history (`-exec-continue --reverse` / DAP `reverseContinue`). */
    bool reverseContinueWorkflow();
    /** @brief Steps over a single machine instruction on the active MPI rank (`nexti`). */
    bool nextInstructionWorkflow();
    /** @brief Returns true when Auto-Assembly Step Mode is active due to a sourceless or assembly source frame. */
    bool isAssemblyStepMode() const noexcept;
    /** @brief Returns true when automatic layout/dock surfacing for assembly stops is disabled by user override. */
    bool isCustomLayoutLocked() const noexcept;
    /** @brief Locks or unlocks automatic assembly-target layout and dock surfacing on stop events. */
    void setCustomLayoutLocked(bool locked) noexcept;
    /** @brief Updates the subtle `[ASM STEP]` toolbar badge and step tooltips for the current step mode. */
    void syncAssemblyStepModeBadge();
    /** @brief Refreshes AnchorStore inline multi-rank value lenses on the active stopped source line. */
    void refreshInlineRankLenses();
    /** @brief Executes until `filePath:lineOneBased` (or active cursor/instruction) is reached (`Ctrl+F10`). */
    bool runToCursorWorkflow(const QString& filePath = QString(), int lineOneBased = -1);
    /** @brief Executes until machine instruction @p address is reached (`-exec-until *0x...`). */
    bool runToAddressWorkflow(uint64_t address);
    /** @brief Relocates PC to `filePath:lineOneBased` (`-exec-jump`) with lexical scope safety confirmation. */
    bool jumpToLocationWorkflow(const QString& filePath, int lineOneBased, bool skipPrompt = false);
    /** @brief Relocates PC to machine instruction @p address (`-exec-jump *0x...`) with safety check. */
    bool jumpToAddressWorkflow(uint64_t address, bool skipPrompt = false);
    /** @brief Forces an immediate return from the current frame (`-exec-return [expr]`). */
    bool forceEarlyReturnWorkflow(const QString& explicitExpr = QString(), bool promptIfEmpty = true);
    /** @brief Installs function-symbol regex breakpoints via GDB `rbreak <pattern>`. */
    bool insertRegexBreakpointWorkflow(const QString& explicitPattern = QString(), bool promptIfEmpty = true);

    /** @brief Analyzes whether jumping between lines crosses function, block, or variable init boundaries. */
    static QString checkJumpLexicalScopeHazard(const QString& sourceText, int currentLine,
                                               int targetLine,
                                               const QString& currentFunction = QString());

    /// @}

    /// @name Toolbar, Source Mapping & Build Orchestration
    /// @{
    /** @brief Updates main toolbar action enablement and latched Run Target state. */
    void updateDebugToolbarState();
    /** @brief Returns whether the checkable Run Target toolbar action is latched down as Running. */
    bool isRunButtonLatched() const;
    /** @brief Maps a 1-based C/C++ source line number to its 64-bit instruction address. */
    uint64_t sourceLineToAddress(int lineOneBased) const;
    /** @brief Maps a 64-bit virtual instruction address to its 1-based C/C++ source line. */
    int addressToSourceLine(uint64_t address) const;
    /** @brief Dynamically rebuilds the bidirectional source-line-to-instruction map. */
    void rebuildDynamicSourceLineMap();
    /** @brief Finds the 1-based source line containing a specific statement pattern. */
    int findSourceLineForStatement(const QString& pattern) const;
    /** @brief Returns the 0-based index of the currently focused MPI rank for stepping. */
    int activeSteppingRank() const;
    /** @brief Computes the next instruction address for an MPI rank in preview-fixture mode. */
    uint64_t advanceRankProgramCounter(int rank, uint64_t currentPc);
    /** @brief Detects the build system ("Meson", "CMake", "Make", or "SingleFileMPI") for @p targetPath. */
    QString detectBuildSystem(const QString& targetPath) const;
    /** @brief Constructs the shell build command for a project directory or standalone source file. */
    QString buildCommandForPath(const QString& targetPath) const;
    /** @brief Constructs the shell clean command for a project directory or standalone source file. */
    QString cleanCommandForPath(const QString& targetPath) const;
    /** @brief Switches BottomConsoleTabs to Build Output and dispatches the detected build command. */
    bool buildTargetWorkflow();
    /** @brief Switches BottomConsoleTabs to Build Output and dispatches the detected clean command. */
    bool cleanTargetWorkflow();
    /** @brief Switches BottomConsoleTabs to Build Output and dispatches a chained clean && build command. */
    bool rebuildTargetWorkflow();
    /** @brief Reconfigures (or initially sets up) the active Meson/CMake build directory using the active build profile. */
    bool reconfigureTargetWorkflow();
    /** @brief Legacy alias forwarding to reconfigureTargetWorkflow(). */
    bool reconfigureBuildWorkflow() { return reconfigureTargetWorkflow(); }
    /** @brief Returns the BuildDiagnosticsDockWidget mounted in BottomConsoleTabs. */
    BuildDiagnosticsDockWidget* buildDiagnosticsDock() const;
    /** @brief Returns the live LSP CodeDiagnosticsPanel mounted in BottomConsoleTabs. */
    CodeDiagnosticsPanel* codeDiagnosticsPanel() const;
    /** @brief Selects an active target in `#toolbarTargetSelector` by name or path and syncs all views. */
    bool selectTargetByName(const QString& targetName);
    /** @brief Flushes all modified primary and split editor buffers to disk before compilation. */
    bool flushModifiedEditorsBeforeBuild();
    /** @brief Compiles the active C/C++ target on-demand with `-g -O0` and loads ELF64 + DWARF info. */
    bool ensureTargetBinaryCompiled();
    /** @brief Compiles the active C/C++ target asynchronously via `QProcess` and invokes @p onComplete on finish. */
    void ensureTargetBinaryCompiledAsync(std::function<void(bool)> onComplete);
    /** @brief Returns the resolved source file path for the currently active target. */
    QString activeTargetSourcePath() const;
    /** @brief Returns the resolved output executable binary path for the currently active target. */
    QString activeTargetBinaryPath() const;
    /** @brief Dispatches an Edit menu action to the currently focused or active source editor. */
    bool triggerEditMenuAction(const QString& actionName);
    /** @brief Applies UI and Code/Disassembly typography settings live across the workstation. */
    void applyTypographySettings(const QString& uiFamily, int uiSize,
                                 const QString& codeFamily, int codeSize);

    /// @}

    /// @name Perspectives, Execution Scope & Theme Propagation
    /// @{
    using WorkspacePerspective = gridlock::ui::WorkspacePerspective;
    using EditorViewMode = gridlock::ui::EditorViewMode;

    /** @brief Transitions the central editor/disassembly workspace deterministically to @p mode. */
    void setEditorViewMode(EditorViewMode mode);
    [[nodiscard]] EditorViewMode editorViewMode() const noexcept;
    [[nodiscard]] std::optional<EditorViewMode> preAutoAsmViewMode() const noexcept;
    /** @brief Records the current MasterHorizontalSplitter ratio when both Source and Assembly are visible. */
    void recordCurrentSplitRatio();

    /** @brief Parses a perspective token (including legacy "Code"/"Reverse" aliases). */
    static std::optional<WorkspacePerspective> workspacePerspectiveFromString(QStringView perspective) noexcept;

    /** @brief Serializes a WorkspacePerspective to its canonical name ("Source", "Debug", "Binary"). */
    static QString workspacePerspectiveToString(WorkspacePerspective perspective);

    /** @brief Switches the workstation layout to a strongly typed WorkspacePerspective. */
    void setWorkspacePerspective(WorkspacePerspective perspective, bool forceCodeMode = false);

    /** @brief Switches the workstation layout between "Source", "Debug", "Binary", and "MPI" perspectives. */
    void setWorkspacePerspective(const QString& perspective);
    /** @brief Pins or unpins simultaneous side-by-side Source + Disassembly viewing with optional orientation override. */
    void setDisassemblySplitVisible(bool visible, std::optional<Qt::Orientation> orientation = std::nullopt);
    /** @brief Toggles the pinned Source + Disassembly split view (`Ctrl+Alt+D`). */
    void toggleDisassemblySplit();
    /// @brief Returns true when Suckless ZEN Editing Mode is currently active.
    [[nodiscard]] bool isZenModeActive() const noexcept;
    /// @brief Enters or exits Suckless ZEN Editing Mode, snapshotting and restoring layout state.
    void setZenMode(bool enabled);
    /// @brief Toggles Suckless ZEN Editing Mode on or off.
    void toggleZenMode();
    /** @brief Returns true when Source + Disassembly split coexistence is pinned across perspective switches. */
    bool isDisassemblySplitPinned() const noexcept;
    /** @brief Resolves effective MasterHorizontalSplitter orientation respecting editor splits and window width. */
    Qt::Orientation effectiveDisassemblySplitOrientation() const;
    /** @brief Synchronizes MasterHorizontalSplitter orientation, visibility, and nav chrome for pinned Disassembly Split. */
    void syncDisassemblySplitLayout();
    /** @brief Registers binary patch management actions (e.g. Revert All Patches) in `#menuEdit`. */
    void registerEditMenuBinaryPatchActions(QMenu* editMenu);
    /** @brief Reverts all active disassembly instruction patches across ELF inspector and live ranks. */
    void revertAllBinaryPatches();
    /** @brief Synchronizes ServerRackDock and multi-rank selector visibility for single vs multi-rank runs. */
    void syncRankCountChrome(int rankCount = -1);
    /** @brief Returns true when multi-rank execution commands target All Ranks rather than Focused Rank. */
    bool isAllRanksExecutionScope() const;
    /** @brief Returns `-1` when scoped to All Ranks, or `activeSteppingRank()` when scoped to Focused Rank. */
    int executionTargetRank() const;
    /** @brief Switches the toolbar execution scope selector between All Ranks and Focused Rank. */
    void setExecutionScopeAllRanks(bool allRanks);
    /** @brief Returns the active dynamic rank sub-group selector kind. */
    gridlock::core::hpc::RankSubGroupKind activeExecutionSubGroupKind() const;
    /** @brief Resolves the active dynamic rank sub-group into concrete zero-based rank IDs. */
    QSet<int> activeExecutionSubGroupRanks() const;
    /** @brief Programmatically selects a dynamic rank sub-group (`All`, `Root`, `Workers`, `Stopped`, `Diverged`, `Custom`). */
    void setExecutionRankSubGroup(gridlock::core::hpc::RankSubGroupKind kind, const QString& customSpec = QString());
    /** @brief Handles user selection changes in `#toolbarExecutionScopeCombo`, prompting for custom rank subsets. */
    void handleExecutionScopeComboChanged(int index);
    /** @brief Interrupts execution across all active ranks via `m_coordinator->haltAll()` (`F6`). */
    bool pauseAllRanksWorkflow();
    /** @brief Synchronizes `#toolbarExecutionScopeCombo` visibility, tooltips, and coordinator continue scope. */
    void syncExecutionScopeUi();
    /** @brief Returns the currently active workspace perspective identifier. */
    QString workspacePerspective() const;
    /** @brief Returns the strongly typed active workspace perspective. */
    WorkspacePerspective workspacePerspectiveKind() const noexcept;
    /** @brief Toggles the bottom console dock between standard height (260px) and maximized height (65%). */
    void toggleMaximizeBottomConsole();
    /** @brief Returns the ordered list of bottom tool-window icon rail group identifiers. */
    QStringList bottomToolGroups() const;
    /** @brief Returns the currently active bottom tool-window group identifier. */
    QString activeBottomToolGroup() const;
    /** @brief Activates a bottom tool-window group, filtering visible tabs strictly to its linked views. */
    void selectBottomToolGroup(const QString& groupName);
    /** @brief Expands the bottom console splitter if collapsed, activates @p page's rail group, and selects it. */
    void activateBottomTab(QWidget* page);
    /** @brief Synchronizes the bottom tool rail button state with the specified tab index. */
    void syncBottomToolRailToTab(int tabIndex);
    /** @brief Computes the current ThemeManager palette/typography/motion signature for deduplicating reloads. */
    static QString currentThemeStyleSignature();
    /** @brief Returns the last theme signature applied across MainWindow chrome and materialized widgets. */
    [[nodiscard]] QString appliedThemeSignature() const;
    /** @brief Propagates the active ThemeManager palette across all chrome toolbars, docks, and views. */
    Q_INVOKABLE void propagateThemeToAllWidgets();
    /** @brief Reloads workstation theme styling according to ThemeManager palette. */
    Q_INVOKABLE void reloadStyle() { propagateThemeToAllWidgets(); }
    /** @brief Verifies that all chrome toolbars, ribbons, and dock headers align with the active theme. */
    bool areAllChromeToolbarsAndDockHeadersThemeAligned() const;

    /// @}

    /// @name Dock Management, Navigation, Binary Inspection & Attachment
    /// @{
    /** @brief Checks if a dock widget is currently detached in a top-level floating window. */
    bool isDockFloating(const QDockWidget* dock) const;
    /** @brief Toggles a dock widget between floating top-level state and docked workspace slot. */
    void toggleDockFloating(QDockWidget* dock);
    /** @brief Re-docks a floating dock widget into its recorded home splitter or dock area. */
    void redockWidget(QDockWidget* dock);
    /** @brief Calculates the global screen rectangle of a dock widget's home drop zone. */
    QRect dockHomeGlobalRect(const QDockWidget* dock) const;
    /** @brief Evaluates mouse release position during dock drag and redocks if dropped in home zone. */
    bool handleDockDragRelease(QDockWidget* dock, const QPoint& globalReleasePos);
    /** @brief Restores all floating or detached panels back into their home workstation slots. */
    void redockAllFloatingPanels();
    /** @brief Resets dock areas and right inspection tab grouping to the default workstation layout. */
    void resetDefaultWindowLayout();
    /** @brief Clamps the restored window geometry onto intersecting screen availableGeometry(). */
    void clampGeometryToAvailableScreens();
    /** @brief Intercepts and handles mouse/context-menu events on custom dock headers. */
    bool handleDockHeaderEvent(QObject* watched, QEvent* event);
    /** @brief Creates and mounts a custom title bar widget on the specified dock widget. */
    QWidget* setupDockTitleBar(QDockWidget* dock, const QString& titleText);
    /** @brief Hides redundant `#customDockHeader` title bars on tabified dock groups and restores them when standalone or floating. */
    void syncDockHeaderVisibility();
    void registerDocksAndPanelsActions();
    void populateDocksAndPanelsGrid(DocksAndPanelsGridWidget* gridWidget);
    void refreshDockPanelMenuIcons();
    /** @brief Synchronizes live checked states across View and Preferences -> Docks & Panels. */
    void syncViewMenuCheckStates();
    /** @brief Synchronizes bottom-left activity rail button visibility with enabled tabs per category. */
    void syncBottomRailVisibility();
    /** @brief Returns true when @p dock is genuinely visible on screen (not hidden or an inactive tabified tab). */
    [[nodiscard]] bool isDockTrulyVisible(const QDockWidget* dock) const;
    /** @brief Returns true when Disassembly / CFG is actively displayed in the current editor view mode. */
    [[nodiscard]] bool isDisassemblyPanelTrulyVisible() const;
    /** @brief Persists window geometry, QMainWindow::saveState(), splitters, and hidden bottom tabs. */
    void persistWindowLayoutState() const;
    /** @brief Returns true when the bottom-workspace tab with @p targetObjName is currently enabled/visible. */
    [[nodiscard]] bool isBottomTabCurrentlyShown(const QString& targetObjName) const;
    /** @brief Shows or hides a single bottom-workspace tab without collapsing other open bottom tabs. */
    void setBottomTabVisibleByName(const QString& targetObjName, const QString& group, bool visible);
    /** @brief Dispatches a debug command through the coordinator. */
    void executeCommand(std::unique_ptr<gridlock::core::commands::IDebugCommand> cmd);
    /** @brief Attaches a backend coordinator instance. */
    void setCoordinator(IBackendCoordinator* coord);
    /** @brief Exports a sanitized GDB/MI session trace (prompts via save dialog when @p explicitPath is empty). */
    bool exportSanitizedMiTrace(const QString& explicitPath = QString());
    /** @brief Cleans stale current-user `/dev/shm/psm3_shm.*` remnants when no MPI session is active. */
    int cleanHpcFabricRemnants(const QString& explicitShmDir = QString());
    /** @brief Instantiates or switches `m_coordinator` to match `ConfigManager::debuggerEngine()`. */
    void onBackendBreakpointResolved(const ResolvedBreakpointInfo& info);
    void onDisassemblyAddressBreakpointToggled(uint64_t address, bool isSet);
    void syncCoordinatorWithConfig();
    void syncMcpServerFromSettings();
    void toggleMcpSseServer(bool enabled);
    /** @brief Renders the entire workspace offscreen to an image file. */
    bool captureWorkspaceSnapshot(const QString& outputPath);
    /** @brief Enables or suppresses the opt-in developer frame-time HUD overlay. */
    void configurePerfHud(bool cliPerfHudFlag, const QString& perfLogPath = QString(),
                          bool screenshotModeActive = false,
                          bool capturePerfHudOverride = false);
    /** @brief Returns the active developer PerfHudOverlay widget, or nullptr when disabled/suppressed. */
    PerfHudOverlay* perfHudOverlay() const;
    /** @brief Applies standard workstation dock arrangement and metric constraints. */
    void applyCutterWorkspaceLayout();
    /** @brief Reorders, shows/hides, and inserts spacers/separators on `#MainToolbar` from @p layout tokens. */
    void rebuildToolbarFromLayout(const QStringList& layout);
    /** @brief Shows (`true`) or hides (`false`, default) the opt-in `Minimize / Maximize / Close` corner controls in `menuBar()`. */
    void setMenuBarWindowControlsVisible(bool visible);
    /** @brief Returns true when the menu-bar window control buttons are visible. */
    bool areMenuBarWindowControlsVisible() const;
    /** @brief Seeks memory, disassembly, and decompiler views to an address or symbol. */
    bool seekToAddressOrExpression(const QString& expr);
    /** @brief Synthesizes a deterministic memory window for preview/fallback targets. */
    QByteArray synthesizeMemoryWindow(uint64_t addr, int length) const;
    /** @brief Loads a 64-bit ELF binary executable or shared object for static inspection. */
    bool loadBinaryTarget(const QString& binaryPath);
    /** @brief Exports the in-memory patched ELF binary image to disk. */
    bool exportPatchedBinary(const QString& outputPath) const;
    /** @brief Performs unified multi-domain case-insensitive search across the workspace. */
    QVector<WorkspaceSearchResult> searchWorkspace(const QString& query) const;
    /** @brief Detects wait-for cycle among MPI ranks and highlights deadlocked nodes. */
    QVector<int> detectAndHighlightDeadlock(const QHash<int, int>& waitForGraph);
    /** @brief Resolves symbol documentation, switches to Reference Manual, and renders HTML. */
    bool lookupSymbolDocumentation(const QString& rawSymbol);
    /** @brief Switches to @p tabIndex in BottomConsoleTabs and captures a PNG audit snapshot. */
    bool captureTabAuditSnapshot(int tabIndex, const QString& outputPath);
    /** @brief Captures all 1600x960 workstation, feature, and theme documentation screenshots. */
    bool captureDocumentationScreenshots(const QString& outputDir);
    bool canNavigateBack() const;
    bool canNavigateForward() const;
    bool navigateBack();
    bool navigateForward();
    /** @brief Jumps the active source editor cursor to the clangd-resolved symbol definition (F12). */
    bool goToDefinitionAtCursor();
    /** @brief Queries LSP references for the symbol at the active source editor cursor (Shift+F12). */
    bool findReferencesAtCursor();
    /** @brief Returns the lazily constructed ReferencesResultsWidget if materialized, else nullptr. */
    ReferencesResultsWidget* referencesResultsWidget() noexcept;
    bool isShowingDecompilerFallback() const;
    void enableDecompilerFallback(bool enabled);
    QScreen* resolvePreferredScreen(const QString& monitorHint) const;
    void applyPreferredScreenRouting(const QString& monitorHint, bool openUnfocused);
    QString preferredMonitorHint() const;
    /** @brief Opens `AttachProcessDialog` or attaches directly to @p explicitPid via `m_coordinator`. */
    bool attachToProcessWorkflow(qint64 explicitPid = 0);
    /** @brief Attaches `m_coordinator` to one or more running processes or an entire MPI job. */
    bool attachToRunningProcesses(const QList<qint64>& explicitPids = {});
    /** @brief Connects `GdbRankCoordinator` to remote `gdbserver` / `qemu-user -g` endpoints. */
    bool attachToRemoteTargets(const QList<RemoteTargetSpec>& explicitTargets);
    /** @brief Loads a post-mortem core dump file into the active debugger coordinator (GDB/MI3). */
    bool loadCoreDumpWorkflow(const QString& coreFilePath,
                              const QString& executablePath = QString(),
                              QString* outError = nullptr);
    /** @brief Applies GDB thread scheduler-locking mode (`off`, `on`, `step`, `replay`) to the active coordinator. */
    bool applySchedulerLockingMode(const QString& mode, QString* outError = nullptr);
    /** @brief Evaluates matching EventPoints through `ActionPipeline::processHit()` on live GUI stops. */
    bool handleLiveEventPointStop(int rankId, int threadId, const QString& reason,
                                  const QString& file, int line, const QString& func);
    /** @brief Resolves the compiled target binary, submits a Slurm debug job via `LocalSlurmBackend`, and attaches on RUNNING. */
    bool onSubmitSlurmJob(const QString& explicitBinaryPath = QString());
    /** @brief Returns the active HPC/Slurm backend owned by this window. */
    gridlock::core::HpcBackend* hpcBackend() noexcept;
    const gridlock::core::HpcBackend* hpcBackend() const noexcept;
    /** @brief Returns the persisted in-memory Remote Target dialog fields for this window session. */
    const RemoteTargetDialogState& remoteTargetDialogState() const;
    /** @brief Stores the latest Remote Target dialog fields in memory across dialog reopens. */
    void setRemoteTargetDialogState(const RemoteTargetDialogState& state);
    /** @brief Loads persisted `RemoteTarget/` fields from `QSettings` into `m_remoteDialogState`. */
    void loadRemoteTargetDialogState();
    /** @brief Saves @p state both in memory (`m_remoteDialogState`) and to `QSettings` (`RemoteTarget/`). */
    void saveRemoteTargetDialogState(const RemoteTargetDialogState& state);
    /** @brief Populates preview fixtures for automated headless snapshots. */
    void loadPreviewFixture();
    /** @brief Restores pending BufferRecoveryJournal snapshots non-blockingly before marking this session active. */
    int runStartupCrashRecovery(const QString& journalOverrideDir = QString());
    /** @brief Resets session, target, dock, and editor state so headless test suites can reuse one window cleanly. */
    void resetForTestReuse(int width = 1440, int height = 900);
    /** @brief Returns the canonical or absolute path of the active workspace directory. */
    QString activeWorkspaceDirectory() const;
    /** @brief Resolves the active workspace directory, falling back to Project Explorer or current file. */
    QString effectiveWorkspaceDirectory() const;
    /**
     * @brief Opens a workspace/project honoring `workspace.open_project_mode` (`Ask` / `This Window` / `New Window`).
     *        Handles empty current workspace, same canonical path, and live sibling windows automatically.
     */
    bool openWorkspaceWithWindowChoice(const QString& dirPath,
                                       const QString& optionalOpenFile = QString(),
                                       bool* openedInNewWindowOut = nullptr,
                                       bool* canceledOut = nullptr);
    /** @brief Injects a custom new-window launcher callback for hermetic unit tests. */
    void setNewWindowLauncherForTesting(std::function<bool(const QString& targetPath)> launcher);
    /** @brief Injects a custom prompt hook `(targetPath) -> {choiceInt, doNotAskAgain}` for hermetic unit tests. */
    void setOpenProjectWindowPromptForTesting(std::function<std::pair<int, bool>(const QString& targetPath)> promptHook);

public slots:
    /** @brief Opens the split-pane New Project dialog and onboards the scaffolded workspace. */
    void openNewProjectWizard();
    /** @brief Switches into @p result, syncs rank count, opens primary source, and sets starter breakpoint. */
    bool applyScaffoldedProject(const gridlock::core::ProjectScaffoldResult& result, int ranks);
    /** @brief Atomically switches the workstation to an opened folder or `.toml` workspace root. */
    bool switchWorkspaceDirectory(const QString& dirPath);
    /** @brief Resolves @p buildFilePath to its owning project root, switches workspace, and opens the file. */
    bool openProjectFromBuildFile(const QString& buildFilePath, QString* errorOut = nullptr);
    /** @brief Prompts for a project build file and opens its resolved project root. */
    void openProjectFromBuildFileDialog();
    /** @brief Handles dropped local file/directory paths without hijacking an already-open workspace. */
    bool handleDroppedLocalFiles(const QStringList& localPaths);
    /** @brief Synchronizes `File -> Project & Config -> Trust Workspace...` label and enabled state. */
    void refreshWorkspaceTrustAction();
    /** @brief Opens the explicit workspace trust / revocation confirmation dialog for the active workspace. */
    void openWorkspaceTrustDialog();
    /** @brief Propagates workspace trust grants and revocations across menus, LSP, plugins, and banners. */
    void onWorkspaceTrustStateChanged(const QString& canonicalRoot, bool trusted);
    /** @brief Enforces DisassemblyView pseudo-C decompiler and CFG/Linear visibility policy. */
    void syncDisassemblyDecompilerVisibility(bool applyDefaultMode);
    void syncDisassemblyDecompilerVisibility() { syncDisassemblyDecompilerVisibility(true); }
    /** @brief Opens and focuses DisassemblyView at @p pcVal when a rank pauses without source file info. */
    void focusDisassemblyFallbackForStop(int rankId, uint64_t pcVal, const QString& funcName = QString());
    void onRankStateChanged(int rankId, const RankState& state);
    /** @brief Master rank-focus synchronization hub across all docks, dialogs, and toolbar controls. */
    void setFocusedRank(int rank);
    void onRankSelected(int rankId);
    /** @brief Evaluates @p expr against the target selected in `#evaluatorRankCombo`. */
    void evaluateExpressionFromWidget(const QString& expr);
    void onRankBreakpointChanged(const QString& file, int line, bool isSet, int rankFilter,
                                 const QString& condition);
    void syncTabBreakpointMetadata(SourceCodeView* view) const;
    void setRestoringBreakpoints(bool restoring) noexcept;
    [[nodiscard]] bool isRestoringBreakpoints() const noexcept;
    void persistBreakpointMetadataToConfig(const QString& targetBinary = QString()) const;
    void loadBreakpointMetadataFromConfig(const QString& targetBinary = QString());
    void syncRegisteredEventPointsToCoordinator();
    void savePersistedTimepoints(const QString& targetBinary = QString()) const;
    void loadPersistedTimepoints(const QString& targetBinary = QString());
    bool handleNonGdbTimepointStop(int rankId, const QString& file, int line);
    /** @brief Binds debugger execution, breakpoint-options, and line-sync signals on @p sv idempotently. */
    void bindSourceCodeViewSignals(SourceCodeView* sv);
    void openFile();
    void openPreferences();
    /** @brief Creates `<config-dir>/config.toml` if missing and opens it in the built-in editor. */
    QString openGlobalConfigInEditor();
    /** @brief Creates the active workspace TOML config if missing and opens it in the built-in editor. */
    QString openWorkspaceConfigInEditor();
    void openDocksAndPanelsPreferences();
    void loadSourceFile(const QString& filePath);
    /** @brief Opens @p filePath in the source editor and positions the cursor at 1-based `(lineOneBased, columnOneBased)`. */
    bool openFileAtLine(const QString& filePath, int lineOneBased, int columnOneBased = 1);
    bool saveSession(bool showStatusMessage = true);
    void saveSessionAs();
    void loadSession();
    void markSessionDirty();
    [[nodiscard]] bool isSessionDirty() const noexcept;
    [[nodiscard]] QTimer* sessionAutoSaveTimer() const noexcept;
    bool runSessionAutoSaveTick();
    /** @brief Saves a rich named session snapshot under `<workspace>/.gridlock/sessions/<name>.toml`. */
    bool saveNamedSessionSnapshot(const QString& name, bool showStatusMessage = true);
    /** @brief Loads a rich named session snapshot from `<workspace>/.gridlock/sessions/<name>.toml`. */
    bool loadNamedSessionSnapshot(const QString& name, bool showStatusMessage = true);
    void onTutorialLaunchRequested(const QString& absoluteFilePath);
    bool execTutorialDialog();
    /** @brief Opens the modeless DDD Pointer & Struct Graph Visualizer and optionally graphs @p exprPath. */
    void openPointerGraphVisualizer(const QString& exprPath = QString(),
                                    const QString& varValue = QString(),
                                    const QString& varType = QString());
    /** @brief Opens or raises the live 1D/2D Array & Field Plotter dialog and optionally plots @p exprPath. */
    void openArrayPlotter(const QString& exprPath = QString(), const QString& typeHint = QString());
    /** @brief Opens the unified fuzzy Command Palette overlay pre-populated with @p initialPrefix. */
    void openCommandPalette(const QString& initialPrefix = QStringLiteral(">"));
    /** @brief Opens JetBrains-style Search Everywhere in the requested scope (0 = All, 1 = Files, 4 = Actions). */
    void openSearchEverywhere(int scope = 0, const QString& initialQuery = QString());
    /** @brief Opens and focuses the workspace Find in Files tab in BottomConsoleTabs (`Ctrl+Shift+F` / `Ctrl+Shift+H`). */
    void openFindInFilesDock(bool focusReplace = false);
    void openGitDock(int tabIndex = -1, bool focusReflog = false, bool focusBisect = false);
    void openGitSetupConfigDialog(int initialPage = 0);
    [[nodiscard]] bool hasActiveGitRepository() const;
    void refreshVcsMenuActionStates();
    /** @brief Activates Find in Files in BottomConsoleTabs, transfers query and match flags, and triggers search. */
    void openFindInFilesWithQuery(const QString& query,
                                  const gridlock::core::utils::SearchMatchOptions& options);
    void openFindInFilesWithQuery(const QString& query,
                                  const gridlock::core::utils::SearchMatchOptions& options,
                                  gridlock::core::utils::FindFocusTarget focusTarget);
    /** @brief Opens Search Everywhere in Files mode (Ctrl+P). */
    void openQuickOpenPalette() { openCommandPalette(QString()); }
    /** @brief Opens or raises the floating Programmer's Calculator tool window (Ctrl+Alt+C). */
    void openProgrammerCalculator();
    /** @brief Opens or raises the floating Programmer's Calculator pre-populated with @p text. */
    void openProgrammerCalculatorWithText(const QString& text);
    /** @brief Refreshes the bottom-right Vim mode pill and pending count/operator indicator. */
    void updateVimStatusIndicator();
    /** @brief Toggles or raises the bottom Code Diagnostics dock and focuses its view. */
    void toggleCodeDiagnosticsPanel();
    /** @brief Synchronizes the Code Diagnostics tab title badge and clickable status-bar counter pill. */
    void updateCodeDiagnosticsUi();
    /** @brief Opens or raises the DWARF Struct Layout & Cache-Line Inspector dialog. */
    void openStructLayoutInspector(const QString& initialStruct = QString());
    /** @brief Opens or raises the hidden UI Control Showcase inspection dialog. */
    void openUiControlShowcase();
    /** @brief Applies deferred startup init.lua plugin/keymap requests and surfaces diagnostics. */
    void applyInitLuaStartupReport();
    /** @brief Live-reloads global `<config_dir>/init.lua` and refreshes themes, snippets, and keymaps. */
    void reloadInitLua();
    /** @brief Opens `<config_dir>/init.lua` in the editor, creating a starter template only when requested. */
    void openOrCreateInitLua();
    /** @brief Activates the OpenMP Inspector dock (user-driven toggle, hidden by default on fresh startup). */
    void openOpenMpInspector();
    void openOsThreadsView();
    void togglePthreadTracing();
    /** @brief Explicitly shows or hides the dedicated OpenMP Inspector dock and persists visibility. */
    void setOpenMpInspectorDockVisible(bool visible);
    /** @brief Opens or focuses the Caliper Report (`cali-query`) viewer dock, optionally loading @p filePath. */
    void openCaliperReport(const QString& filePath = QString());
    void openMakeAutotoolsDialog(const QString& targetPath = QString());
    void openRustOdinZigDialog(const QString& targetPath = QString());
    /** @brief Runs `cali-query -t <filePath>` inside the embedded Terminal dock when available. */
    void runCaliQueryInTerminal(const QString& filePath);
    /** @brief Reveals core debugging and active-session panels without runtime auto-detection hooks. */
    void showActiveSessionPanels();
    /** @brief Opens or raises the Signal Disposition Matrix & Catchpoints dialog (Ctrl+Alt+S). */
    void openSignalsAndCatchpoints();
    /** @brief Opens or raises the Copy-on-Write Process Checkpoints dialog (Ctrl+Alt+K). */
    void openProcessCheckpoints();
    /** @brief Opens or raises the Execution Control Center dock (`Ctrl+Shift+B`), optionally focusing `(file, line)`. */
    void openExecutionControlCenter(const QString& filePath = QString(), int lineOneBased = -1);
    /** @brief Opens the universal Create Event Point dialog (`EventPointEditorDialog`). */
    void openCreateEventPointDialog(int initialEventType = 0);
    /** @brief Forwards debug session start metadata to all enabled native plugins. */
    void notifySessionStart(int numRanks, const QString& targetPath = QString());
    /** @brief Forwards MPI rank stop metadata to all enabled native plugins. */
    void notifyRankStopped(int rank, const QString& file, int line, const QString& reason = QStringLiteral("stopped"));
    /** @brief Forwards debug session termination to all enabled native plugins. */
    void notifySessionEnd();
    /** @brief Rebuilds the Tools -> Plugins submenu from active plugin command registrations. */
    void rebuildToolsPluginsMenu();
    /** @brief Re-populates View -> Toolbars, split editor, and dock toggle actions on `#menuView`. */
    void registerViewMenuToolbarAndDockActions();

signals:
    void runTargetRequested();
    void focusedRankChanged(int rank);
    void pluginStructuredEventEmitted(const QString& channel, const QString& jsonPayload);

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool confirmExitApplication();
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    using BreakpointRankMeta = gridlock::ui::BreakpointRankMeta;

    void setupUi();
    void setupMenu();
    void setupDebugMenu(QMenuBar* menuBar);
    void setupVcsMenu(QMenuBar* menuBar);
    void setupRefactorMenu(QMenuBar* menuBar);
    void setupWindowMenu(QMenuBar* menuBar);
    void rebuildRecentSessionsMenu();
    void rebuildSessionSnapshotsMenu();
    void recordRecentWorkspace(const QString& path);
    void setupToolbar();
    void refreshToolbarIcons();
    void applyExecutionToolbarStyle();
    void syncExecutionToolbarTooltips();
    void refreshBottomRailIcons();
    void wireTemporaryBreakpointHit();
    void applyPreviewStopState(int rank, uint64_t addr, const QString& status);
    void setupDocks();
    void setupCallStackDock();
    void setupBreakpointsDock();
    void refreshBreakpointsDock();
    void setupExecutionControlDock();
    void setupSessionAutoSaveTimer();
    void ensureTwoZoneRightDocks(bool forceSplit = false);
    void ensureDockTabBarContextMenus();
    void setupStatusBar();
    void setupPluginRestartBanner();
    void bindVariablesDockMemoryReader();
    void bindLiveMemViewHandlers();
    [[nodiscard]] uint64_t resolveRegisterAddressExpression(int rank, const QString& rawExpr, bool* okOut = nullptr) const;
    void appendHpcConsoleMessage(const QString& msg, bool isErr = false);
    void refreshDisassemblyForFocusedRankIfNeeded();
    void bindCallStackCoordinatorRoutes();
    void bindConsoleAndWatchpointRoutes();
    void harmonizeBottomConsoleTabs();
    QString bottomToolGroupForTabIndex(int tabIndex) const;
    void updateBuildTabTitle();
    void ensureCommandPaletteDialog();
    void openPreferencesPage(int initialPage);
    void setupConfigAutoReloader();
    void applyHotReloadedConfigUi();
    void updateStatusTelemetry(const QString& pcOrSeek = QString(), const QString& targetState = QString());
    void refreshStatusBarMemoryTelemetry();
    void updateGitBranchStatusBadge(const QString& branchDisplay, bool inGitRepo);
    void syncVcsStatusConfig();
    void syncVimModeAcrossWorkspace();
    void updateNavigationButtons();
    void hideHoverTooltipPopup();
    QWidget* createProgramOutputTab();
    void appendProgramOutput(int rank, const QString& text, bool isError);
    Q_INVOKABLE void flushProgramOutputBatch();
    void syncProgramOutputForLaunch(int rankCount);
    void initializePluginSubsystem();
    void initializeDeclarativePluginSurfaces(gridlock::core::plugins::PluginHostBridge* bridge);
    bool populatePluginCommandSubmenus(QMenu* rootMenu);
    void bindPluginCoordinatorSignals(IBackendCoordinator* coord);
    void bindMpiQueueRoutes();
    void bindMpiDiagnosticsWidget(MpiDiagnosticsWidget* widget);
    void onMpiReplayModeChanged(gridlock::core::mpi::MpiReplayMode mode);
    void onMpiMessageQueueJumpRequested(int rank, const QString& file, int line);
    void teardownMpiQueueRoutes();
    void syncCommunicatorViews();
    void applyServerRackCommunicatorFilter(const QString& commId);
    void applyWatchCommunicatorFilter(const QString& commId);
    void setElfInspector(std::unique_ptr<gridlock::core::ElfBinaryInspector> inspector);
    void bindShortcutManagerHooks();
    void populateDefaultShowcaseTargets();
    static QString resolveWorkspacePath(const QString& rawPath);
    void registerAllDetachablePanes(); void syncBottomTabsCornerControls();
    void registerManagedSidebarDock(QDockWidget* dock, const QString& paneId, const QString& title, bool defaultFloating = false);
    QComboBox* createLaunchConfigSelector(QToolBar* toolbar);
    void applyEditorViewModeInternal(EditorViewMode mode, bool preserveAutoAsmBackup);
    void syncViewModeControls();
    void handleStoppedFrameViewMode(bool asmStep, int rankId, uint64_t pcVal, const QString& funcName);
    void autoSurfaceAssemblyInspectionDocks();

    /// @}

    friend class MainWindowLazyRegistry;
    friend class MainWindowZenController;
    friend class MainWindowBuildLauncher;

    using ViewMenuCheckBinding = gridlock::ui::ViewMenuCheckBinding;
    std::unique_ptr<MainWindowState> m_state;
};

}  // namespace gridlock::ui
