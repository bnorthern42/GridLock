/**
 * @file MainWindow.hpp
 * @brief Declaration of the primary application window for GridLock.
 *
 * Defines the MainWindow class, hosting the four-zone dockable workbench,
 * multi-rank MPI coordination views, cross-pane address navigation, disassembly
 * and decompiler synchronization, and session lifecycle management.
 */

#pragma once

#include "../../RankState.hpp"
#include "../../core/hpc/DebugStepModeController.hpp"
#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../services/editor/InlineRankLensService.hpp"
#include "../../core/hpc/analysis/ParallelStackTrie.hpp"
#include "../../core/hpc/system/RemoteTargetConfig.hpp"
#include "../../core/utils/SearchEverywhereEngine.hpp"
#include "MainWindowFwd.hpp"
#include "MainWindowInternal.hpp"

namespace gridlock::ui {
class MemoryRankDiffCoordinator;
class OsThreadsView;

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

    /** @brief Associates an initialized Vulkan instance with the main window. */
    void setVulkanInstance(QVulkanInstance* inst);

    using WorkspaceSearchResult = gridlock::ui::WorkspaceSearchResult;
    using DockHomeSlot = gridlock::ui::DockHomeSlot;

    /// @name Subview Accessors
    /// @{
    ServerRackView* serverRackView();
    const ServerRackView* serverRackView() const noexcept { return m_serverRackView; }
    EditorTabManager* editorTabManager() noexcept { return m_editorTabManager; }
    const EditorTabManager* editorTabManager() const noexcept { return m_editorTabManager; }
    SourceCodeView* sourceCodeView();
    const SourceCodeView* sourceCodeView() const;
    SourceCodeView* getSourceCodeView();
    const SourceCodeView* getSourceCodeView() const;
    DisassemblyView* disassemblyView();
    const DisassemblyView* disassemblyView() const noexcept { return m_disassemblyView; }
    ReferenceManualWidget* referenceManualWidget();
    const ReferenceManualWidget* referenceManualWidget() const noexcept { return m_referenceManualWidget; }
    DifferentialGrid* differentialGrid() noexcept { return m_differentialGrid; }
    const DifferentialGrid* differentialGrid() const noexcept { return m_differentialGrid; }
    TerminalDockWidget* terminalDock();
    const TerminalDockWidget* terminalDock() const noexcept { return m_terminalDock; }
    TerminalSessionContainer* terminalSessionContainer();
    const TerminalSessionContainer* terminalSessionContainer() const noexcept;
    MpiNetworkLogWidget* networkLog();
    const MpiNetworkLogWidget* networkLog() const;
    GdbConsoleWidget* gdbConsoleWidget();
    const GdbConsoleWidget* gdbConsoleWidget() const noexcept { return m_gdbConsoleWidget; }
    MemView* memView();
    const MemView* memView() const noexcept { return m_memView; }
    RegisterView* registerView();
    const RegisterView* registerView() const noexcept { return m_registerView; }
    ProjectExplorerWidget* projectExplorerWidget() noexcept { return m_projectExplorerWidget; }
    const ProjectExplorerWidget* projectExplorerWidget() const noexcept { return m_projectExplorerWidget; }
    SymbolsDockWidget* symbolsDockWidget();
    const SymbolsDockWidget* symbolsDockWidget() const noexcept { return m_symbolsDockWidget; }
    gridlock::core::ElfBinaryInspector* elfInspector() noexcept { return m_elfInspector.get(); }
    const gridlock::core::ElfBinaryInspector* elfInspector() const noexcept { return m_elfInspector.get(); }
    gridlock::VariablesDockWidget* variablesDockWidget() noexcept { return m_variablesDockWidget; }
    const gridlock::VariablesDockWidget* variablesDockWidget() const noexcept { return m_variablesDockWidget; }
    CallStackDockWidget* callStackDockWidget() noexcept { return m_callStackDockWidget; }
    const CallStackDockWidget* callStackDockWidget() const noexcept { return m_callStackDockWidget; }
    BreakpointsDockWidget* breakpointsDockWidget() noexcept { return m_breakpointsDockWidget; }
    const BreakpointsDockWidget* breakpointsDockWidget() const noexcept { return m_breakpointsDockWidget; }
    ExecutionControlDock* executionControlDock() noexcept { return m_executionControlDock; }
    const ExecutionControlDock* executionControlDock() const noexcept { return m_executionControlDock; }
    MpiDiagnosticsWidget* mpiDiagnosticsWidget();
    const MpiDiagnosticsWidget* mpiDiagnosticsWidget() const noexcept { return m_mpiDiagnosticsWidget; }
    OpenMpInspectorWidget* openMpInspectorWidget();
    const OpenMpInspectorWidget* openMpInspectorWidget() const noexcept { return m_openMpInspectorWidget; }
    CaliperReportWidget* caliperReportWidget();
    const CaliperReportWidget* caliperReportWidget() const noexcept { return m_caliperReportWidget; }
    FindInFilesDockWidget* findInFilesDock();
    const FindInFilesDockWidget* findInFilesDock() const noexcept { return m_findInFilesDock; }
    GitDockWidget* gitDockWidget();
    ExpressionEvaluatorWidget* expressionEvaluatorWidget();
    const ExpressionEvaluatorWidget* expressionEvaluatorWidget() const noexcept { return m_expressionEvaluatorWidget; }
    gridlock::core::mpi::MpiCommunicatorRegistry* mpiCommunicatorRegistry() noexcept { return m_commRegistry; }
    const gridlock::core::mpi::MpiCommunicatorRegistry* mpiCommunicatorRegistry() const noexcept { return m_commRegistry; }
    MpiCartesianGridWidget* serverRackCartesianGrid();
    const MpiCartesianGridWidget* serverRackCartesianGrid() const noexcept { return m_serverRackCartGrid; }
    [[nodiscard]] bool isDockMaterialized(const QString& dockObjectName) const;
    [[nodiscard]] bool isBottomTabMaterialized(const QString& tabObjectName) const;
    [[nodiscard]] bool isDisassemblyMaterialized() const noexcept { return m_disassemblyView != nullptr; }
    void openTerminal();
    void openMemoryView();
    void openReferenceManual();
    ArrayPlotDialog* arrayPlotDialog() noexcept { return m_arrayPlotDialog; }
    const ArrayPlotDialog* arrayPlotDialog() const noexcept { return m_arrayPlotDialog; }
    CheckpointDialog* checkpointDialog() noexcept { return m_checkpointDialog; }
    const CheckpointDialog* checkpointDialog() const noexcept { return m_checkpointDialog; }
    PointerGraphDialog* pointerGraphDialog() noexcept { return m_pointerGraphDialog; }
    const PointerGraphDialog* pointerGraphDialog() const noexcept { return m_pointerGraphDialog; }
    CommandPaletteDialog* commandPaletteDialog() noexcept { return m_commandPaletteDialog; }
    const CommandPaletteDialog* commandPaletteDialog() const noexcept { return m_commandPaletteDialog; }
    ProgrammerCalculatorDialog* programmerCalculatorDialog() noexcept { return m_programmerCalculatorDialog; }
    const ProgrammerCalculatorDialog* programmerCalculatorDialog() const noexcept { return m_programmerCalculatorDialog; }
    StructLayoutDialog* structLayoutDialog() noexcept { return m_structLayoutDialog; }
    const StructLayoutDialog* structLayoutDialog() const noexcept { return m_structLayoutDialog; }
    PluginReportDockWidget* pluginReportDockWidget() noexcept { return m_pluginReportDock; }
    const PluginReportDockWidget* pluginReportDockWidget() const noexcept { return m_pluginReportDock; }
    gridlock::core::plugins::PluginManager* pluginManager();
    const gridlock::core::plugins::PluginManager* pluginManager() const noexcept { return m_pluginManager; }
    KeyChordDispatcher* keyChordDispatcher() noexcept { return m_keyChordDispatcher; }
    [[nodiscard]] bool isPluginSubsystemInitialized() const noexcept { return m_pluginManager != nullptr; }
    IBackendCoordinator* coordinator() noexcept { return m_coordinator; }
    const IBackendCoordinator* coordinator() const noexcept { return m_coordinator; }
    int focusedRank() const { return m_focusedRank; }
    int configuredRankCount() const;
    const std::unordered_map<int, RankState>& latestRankStates() const { return m_latestStates; }

    /// @}

    /// @name Execution, Launch & Stepping Workflows
    /// @{
    /** @brief Launches an MPI debug session on @p binaryPath with @p ranks processes. */
    void startDebuggingSession(const QString& binaryPath, int ranks);
    /** @brief Returns whether an interactive or live debugging session is currently active. */
    bool isDebugSessionActive() const { return m_debugSessionActive; }
    /** @brief Returns whether zero-breakpoint launches automatically pause at `main()`. */
    bool stopAtMainOnLaunch() const { return m_stopAtMainOnLaunch; }
    /** @brief Enables or disables automatic temporary `main()` breakpoint insertion on launch. */
    void setStopAtMainOnLaunch(bool enabled);
    /** @brief Applies a CLI positional target binary/workspace/source path and `-- <program_args...>`. */
    bool applyCliLaunchOptions(const QString& targetPath, const QStringList& programArgs);
    /** @brief Applies validated CLI automation options (`--ranks`, `--session`, `--attach`, `--remote`, `--core`). */
    void applyCliAutomationOptions(int ranks, qint64 attachPid, const QString& remoteEndpoint,
                                   const QString& coreFilePath, const QString& sessionName);
    /** @brief Starts the target debugging workflow, spawning configured MPI ranks and pausing at entry. */
    void startTargetWorkflow();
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
    /** @brief Opens the split-pane Run / Debug Configurations dialog (`LaunchConfigDialog`). */
    void openLaunchConfigurationsDialog();
    /** @brief Steps the focused rank by one machine instruction and synchronizes all inspection views. */
    bool stepInstructionWorkflow();
    /** @brief Continues execution from current PC until the next active breakpoint or exit. */
    bool continueExecutionWorkflow();
    /** @brief Terminates the active debugging session and resets the workstation to IDLE state. */
    void stopTargetWorkflow();
    /** @brief Synchronously disconnects signals and stops/reaps active debug sessions during shutdown. */
    void shutdownActiveSessionSync();
    /** @brief Returns true once window close or destructor teardown has started. */
    bool isShuttingDown() const { return m_isShuttingDown; }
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
    bool isAssemblyStepMode() const noexcept { return m_stepModeController.isAssemblyStepMode(); }
    /** @brief Returns true when automatic layout/dock surfacing for assembly stops is disabled by user override. */
    bool isCustomLayoutLocked() const noexcept { return m_customLayoutLocked; }
    /** @brief Locks or unlocks automatic assembly-target layout and dock surfacing on stop events. */
    void setCustomLayoutLocked(bool locked) noexcept { m_customLayoutLocked = locked; }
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
    static inline QString checkJumpLexicalScopeHazard(const QString& sourceText, int currentLine,
                                                      int targetLine,
                                                      const QString& currentFunction = QString()) {
        return detail::checkJumpLexicalScopeHazardImpl(sourceText, currentLine, targetLine, currentFunction);
    }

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
    BuildDiagnosticsDockWidget* buildDiagnosticsDock() const { return m_buildDiagnosticsDock; }
    /** @brief Returns the live LSP CodeDiagnosticsPanel mounted in BottomConsoleTabs. */
    CodeDiagnosticsPanel* codeDiagnosticsPanel() const { return m_codeDiagnosticsPanel; }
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
    /** @brief Strongly typed workstation layout perspectives. */
    enum class WorkspacePerspective { Source, Debug, Binary };

    /** @brief Deterministic central editor / disassembly view-mode state machine. */
    enum class EditorViewMode : uint8_t {
        SourceOnly = 0,
        SplitSourceAsm = 1,
        AsmCfgOnly = 2,
        DecompilerOnly = 3,
        BinaryHex = 4,
    };

    /** @brief Transitions the central editor/disassembly workspace deterministically to @p mode. */
    void setEditorViewMode(EditorViewMode mode);
    [[nodiscard]] EditorViewMode editorViewMode() const noexcept { return m_editorViewMode; }
    [[nodiscard]] std::optional<EditorViewMode> preAutoAsmViewMode() const noexcept { return m_preAutoAsmViewMode; }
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
    [[nodiscard]] bool isZenModeActive() const noexcept { return m_zenModeActive; }
    /// @brief Enters or exits Suckless ZEN Editing Mode, snapshotting and restoring layout state.
    void setZenMode(bool enabled);
    /// @brief Toggles Suckless ZEN Editing Mode on or off.
    void toggleZenMode();
    /** @brief Returns true when Source + Disassembly split coexistence is pinned across perspective switches. */
    bool isDisassemblySplitPinned() const noexcept { return m_disassemblySplitPinned; }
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
    QString workspacePerspective() const { return workspacePerspectiveToString(m_workspacePerspective); }
    /** @brief Returns the strongly typed active workspace perspective. */
    WorkspacePerspective workspacePerspectiveKind() const noexcept { return m_workspacePerspective; }
    /** @brief Toggles the bottom console dock between standard height (260px) and maximized height (65%). */
    void toggleMaximizeBottomConsole();
    /** @brief Returns the ordered list of bottom tool-window icon rail group identifiers. */
    QStringList bottomToolGroups() const;
    /** @brief Returns the currently active bottom tool-window group identifier. */
    QString activeBottomToolGroup() const { return m_activeBottomToolGroup; }
    /** @brief Activates a bottom tool-window group, filtering visible tabs strictly to its linked views. */
    void selectBottomToolGroup(const QString& groupName);
    /** @brief Expands the bottom console splitter if collapsed, activates @p page's rail group, and selects it. */
    void activateBottomTab(QWidget* page);
    /** @brief Synchronizes the bottom tool rail button state with the specified tab index. */
    void syncBottomToolRailToTab(int tabIndex);
    /** @brief Computes the current ThemeManager palette/typography/motion signature for deduplicating reloads. */
    static QString currentThemeStyleSignature();
    /** @brief Returns the last theme signature applied across MainWindow chrome and materialized widgets. */
    [[nodiscard]] QString appliedThemeSignature() const { return m_appliedThemeSignature; }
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
    class PerfHudOverlay* perfHudOverlay() const { return m_perfHud; }
    /** @brief Applies standard workstation dock arrangement and metric constraints. */
    void applyCutterWorkspaceLayout();
    /** @brief Reorders, shows/hides, and inserts spacers/separators on `#MainToolbar` from @p layout tokens. */
    void rebuildToolbarFromLayout(const QStringList& layout);
    /** @brief Shows (`true`) or hides (`false`, default) the opt-in `Minimize / Maximize / Close` corner controls in `menuBar()`. */
    void setMenuBarWindowControlsVisible(bool visible);
    /** @brief Returns true when the menu-bar window control buttons are visible. */
    bool areMenuBarWindowControlsVisible() const { return m_menuBarWindowControlsVisible; }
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
    bool isShowingDecompilerFallback() const { return m_showingDecompilerFallback; }
    void enableDecompilerFallback(bool enabled);
    QScreen* resolvePreferredScreen(const QString& monitorHint) const;
    void applyPreferredScreenRouting(const QString& monitorHint, bool openUnfocused);
    QString preferredMonitorHint() const { return m_preferredMonitorHint; }
    /** @brief Opens `AttachProcessDialog` or attaches directly to @p explicitPid via `m_coordinator`. */
    bool attachToProcessWorkflow(qint64 explicitPid = 0);
    /** @brief Attaches `m_coordinator` to one or more running processes or an entire MPI job. */
    bool attachToRunningProcesses(const QList<qint64>& explicitPids = {});
    /** @brief Connects `GdbRankCoordinator` to remote `gdbserver` / `qemu-user -g` endpoints. */
    bool attachToRemoteTargets(const QList<RemoteTargetSpec>& explicitTargets);
    /** @brief Resolves the compiled target binary, submits a Slurm debug job via `LocalSlurmBackend`, and attaches on RUNNING. */
    bool onSubmitSlurmJob(const QString& explicitBinaryPath = QString());
    /** @brief Returns the active HPC/Slurm backend owned by this window. */
    gridlock::core::HpcBackend* hpcBackend() noexcept { return m_hpcBackend; }
    const gridlock::core::HpcBackend* hpcBackend() const noexcept { return m_hpcBackend; }
    /** @brief Returns the persisted in-memory Remote Target dialog fields for this window session. */
    const RemoteTargetDialogState& remoteTargetDialogState() const { return m_remoteDialogState; }
    /** @brief Stores the latest Remote Target dialog fields in memory across dialog reopens. */
    void setRemoteTargetDialogState(const RemoteTargetDialogState& state) { m_remoteDialogState = state; }
    /** @brief Loads persisted `RemoteTarget/` fields from `QSettings` into `m_remoteDialogState`. */
    void loadRemoteTargetDialogState();
    /** @brief Saves @p state both in memory (`m_remoteDialogState`) and to `QSettings` (`RemoteTarget/`). */
    void saveRemoteTargetDialogState(const RemoteTargetDialogState& state);
    /** @brief Populates preview fixtures for automated headless snapshots. */
    void loadPreviewFixture();
    /** @brief Resets session, target, dock, and editor state so headless test suites can reuse one window cleanly. */
    void resetForTestReuse(int width = 1440, int height = 900);
    /** @brief Returns the canonical or absolute path of the active workspace directory. */
    QString activeWorkspaceDirectory() const { return m_activeWorkspaceDir; }
    /** @brief Resolves the active workspace directory, falling back to Project Explorer or current file. */
    QString effectiveWorkspaceDirectory() const;

public slots:
    /** @brief Opens the split-pane New Project dialog and onboards the scaffolded workspace. */
    void openNewProjectWizard();
    /** @brief Switches into @p result, syncs rank count, opens primary source, and sets starter breakpoint. */
    bool applyScaffoldedProject(const gridlock::core::ProjectScaffoldResult& result, int ranks);
    /** @brief Atomically switches the workstation to an opened folder or `.toml` workspace root. */
    bool switchWorkspaceDirectory(const QString& dirPath);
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
    void setRestoringBreakpoints(bool restoring) noexcept { m_restoringEventPoints = restoring; }
    [[nodiscard]] bool isRestoringBreakpoints() const noexcept { return m_restoringEventPoints; }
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
    void openDocksAndPanelsPreferences();
    void loadSourceFile(const QString& filePath);
    /** @brief Opens @p filePath in the source editor and positions the cursor at 1-based `(lineOneBased, columnOneBased)`. */
    bool openFileAtLine(const QString& filePath, int lineOneBased, int columnOneBased = 1);
    bool saveSession(bool showStatusMessage = true);
    void saveSessionAs();
    void loadSession();
    void markSessionDirty();
    [[nodiscard]] bool isSessionDirty() const noexcept { return m_sessionDirty; }
    [[nodiscard]] QTimer* sessionAutoSaveTimer() const noexcept { return m_sessionAutoSaveTimer; }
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
                                  const gridlock::core::utils::SearchMatchOptions& options,
                                  gridlock::core::utils::FindFocusTarget focusTarget =
                                      gridlock::core::utils::FindFocusTarget::SearchInput);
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
    void bindLiveMemViewHandlers();
    void bindCallStackCoordinatorRoutes();
    void bindConsoleAndWatchpointRoutes();
    void harmonizeBottomConsoleTabs();
    QString bottomToolGroupForTabIndex(int tabIndex) const;
    void updateBuildTabTitle();
    void ensureCommandPaletteDialog();
    void openPreferencesPage(int initialPage);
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
    void pushBuildDiagnosticsToEditors(const QVector<gridlock::core::CompilerDiagnostic>& diagnostics);
    void initializePluginSubsystem();
    void initializeDeclarativePluginSurfaces(gridlock::core::plugins::PluginHostBridge* bridge);
    bool populatePluginCommandSubmenus(QMenu* rootMenu);
    void bindPluginCoordinatorSignals(IBackendCoordinator* coord);
    void bindMpiQueueRoutes();
    void teardownMpiQueueRoutes();
    void syncCommunicatorViews();
    void applyServerRackCommunicatorFilter(const QString& commId);
    void applyWatchCommunicatorFilter(const QString& commId);
    void setElfInspector(std::unique_ptr<gridlock::core::ElfBinaryInspector> inspector);
    void bindShortcutManagerHooks();
    void populateDefaultShowcaseTargets();
    static QString resolveWorkspacePath(const QString& rawPath);
    RegisterView* ensureRegisterView(); QWidget* buildLazyRegisterView();
    SymbolsDockWidget* ensureSymbolsDockWidget(); QWidget* buildLazySymbolsDockWidget();
    HierarchyExplorerWidget* ensureHierarchyExplorerWidget();
    ServerRackView* ensureServerRackView(); QWidget* buildLazyServerRackContainer();
    OpenMpInspectorWidget* ensureOpenMpInspectorWidget(); QWidget* buildLazyOpenMpInspectorWidget();
    OsThreadsView* ensureOsThreadsView(); QWidget* buildLazyOsThreadsView();
    CaliperReportWidget* ensureCaliperReportWidget(); QWidget* buildLazyCaliperReportWidget();
    DisassemblyView* ensureDisassemblyView();
    FindInFilesDockWidget* ensureFindInFilesDock(); QWidget* buildLazyFindInFilesDock();
    GdbConsoleWidget* ensureGdbConsoleWidget(); QWidget* buildLazyGdbConsoleWidget();
    MemView* ensureMemView(); QWidget* buildLazyMemView();
    ExpressionEvaluatorWidget* ensureExpressionEvaluatorWidget(); QWidget* buildLazyExpressionEvaluatorWidget();
    MpiDiagnosticsWidget* ensureMpiDiagnosticsWidget(); QWidget* buildLazyMpiDiagnosticsWidget();
    SpackManager* ensureHpcConsoleWidget(); QWidget* buildLazyHpcConsoleWidget();
    TerminalDockWidget* ensureTerminalDock(); QWidget* buildLazyTerminalDock();
    GitDockWidget* ensureGitDockWidget(); QWidget* buildLazyGitDockWidget();
    ReferenceManualWidget* ensureReferenceManualWidget(); QWidget* buildLazyReferenceManualWidget();
    QWidget* materializeBottomTabAt(int index);
    QWidget* materializeBottomTabByName(const QString& targetObjectName);
    void materializeVisibleLazyDocksAfterRestore();
    void registerAllDetachablePanes(); void syncBottomTabsCornerControls();
    void registerManagedSidebarDock(QDockWidget* dock, const QString& paneId, const QString& title, bool defaultFloating = false);

    /// @}

    /// @name Dock, View & Chrome Widget Pointers
    /// @{
    bool m_syncingFocusedRank = false;
    ServerRackView* m_serverRackView = nullptr; QMenu* m_recentSessionsMenu = nullptr; QMenu* m_sessionSnapshotsMenu = nullptr;
    EditorTabManager* m_editorTabManager = nullptr; DisassemblyView* m_disassemblyView = nullptr;
    ReferenceManualWidget* m_referenceManualWidget = nullptr; DifferentialGrid* m_differentialGrid = nullptr;
    ProjectExplorerWidget* m_projectExplorerWidget = nullptr; TerminalDockWidget* m_terminalDock = nullptr;
    SymbolsDockWidget* m_symbolsDockWidget = nullptr;
    HierarchyExplorerWidget* m_hierarchyExplorerWidget = nullptr; QDockWidget* m_hierarchyDock = nullptr;
    BuildDiagnosticsDockWidget* m_buildDiagnosticsDock = nullptr;
    CodeDiagnosticsPanel* m_codeDiagnosticsPanel = nullptr;
    FindInFilesDockWidget* m_findInFilesDock = nullptr;
    GitDockWidget* m_gitDockWidget = nullptr; GitPaneLayoutController* m_gitPaneLayoutController = nullptr;
    GdbConsoleWidget* m_gdbConsoleWidget = nullptr; MemView* m_memView = nullptr; MemoryRankDiffCoordinator* m_memDiffCoordinator = nullptr; RegisterView* m_registerView = nullptr;
    ExpressionEvaluatorWidget* m_expressionEvaluatorWidget = nullptr;
    gridlock::VariablesDockWidget* m_variablesDockWidget = nullptr;
    CallStackDockWidget* m_callStackDockWidget = nullptr; BreakpointsDockWidget* m_breakpointsDockWidget = nullptr;
    ExecutionControlDock* m_executionControlDock = nullptr;
    MpiDiagnosticsWidget* m_mpiDiagnosticsWidget = nullptr;
    OpenMpInspectorWidget* m_openMpInspectorWidget = nullptr;
    OsThreadsView* m_osThreadsView = nullptr;
    CaliperReportWidget* m_caliperReportWidget = nullptr;
    gridlock::core::mpi::MpiCommunicatorRegistry* m_commRegistry = nullptr;
    QComboBox* m_serverRackCommCombo = nullptr;
    QComboBox* m_watchCommCombo = nullptr;
    MpiCartesianGridWidget* m_serverRackCartGrid = nullptr;
    QWidget* m_bottomToolRail = nullptr; QTabWidget* m_bottomTabs = nullptr;
    QWidget* m_bottomTabsCorner = nullptr; QToolButton* m_bottomTabsPopOutBtn = nullptr;
    QLineEdit* m_programLaunchCommandEdit = nullptr; QPlainTextEdit* m_programOutputView = nullptr;
    QComboBox* m_programOutputRankFilter = nullptr;
    QVector<std::pair<int, QString>> m_programOutputLines;
    QTimer* m_programOutputFlushTimer = nullptr; QTimer* m_telemetryTimer = nullptr;
    QStringList m_pendingProgramOutputBatch;
    QString m_activeSessionFilePath;
    QHash<QString, QToolButton*> m_bottomRailButtons;
    QString m_activeBottomToolGroup = QStringLiteral("Build");
    bool m_syncingBottomToolGroup = false;
    bool m_syncingDockHeaders = false;
    bool m_isClosing = false;
    bool m_isShuttingDown = false;
    QPointer<QEventLoop> m_activeCompileLoop;
    QPointer<QProcess> m_tutorialCompileProcess;
    static QString ensureWritableTutorialBinaryPath(const QString& sourcePath);

    /// @}

    /// @name Toolbar, Execution Scope & Launch Options Controls
    /// @{
    QComboBox* createLaunchConfigSelector(QToolBar* toolbar);
    QComboBox* m_targetSelector = nullptr; QComboBox* m_launchConfigSelector = nullptr; QToolButton* m_launchOptionsBtn = nullptr;
    QLineEdit* m_launchOptionsArgsEdit = nullptr; QLineEdit* m_launchOptionsWorkDirEdit = nullptr;
    QCheckBox* m_launchOptionsStopAtMainCheck = nullptr;
    bool m_stopAtMainOnLaunch = true, m_stopAtMainExplicit = false, m_sessionRestoredEmptyBps = false;
    QSpinBox* m_rankCountSpin = nullptr; QComboBox* m_executionScopeCombo = nullptr;
    QAction* m_executionScopeAction = nullptr; QAction* m_runAction = nullptr; QAction* m_continueAction = nullptr;
    QAction* m_stepOverAction = nullptr; QAction* m_stepIntoAction = nullptr; QAction* m_stepOutAction = nullptr;
    QAction* m_runToCursorAction = nullptr;
    QAction* m_stepAction = nullptr; QAction* m_pauseAction = nullptr; QAction* m_pauseAllAction = nullptr; QAction* m_stopAction = nullptr;
    bool m_syncingScopeUi = false;
    QString m_customRankSubsetSpec;
    QPushButton* m_navBackBtn = nullptr; QPushButton* m_navForwardBtn = nullptr;
    QLineEdit* m_seekBar = nullptr; QWidget* m_addressNavBar = nullptr; QLabel* m_statusTelemetryLabel = nullptr;
    QLabel* m_statusVimPendingLabel = nullptr; QLabel* m_statusVimModeLabel = nullptr;
    QToolButton* m_statusDiagnosticsBtn = nullptr;
    QLabel* m_statusGitBranchLabel = nullptr;
    gridlock::core::utils::WorkspaceGitBranchProbe* m_gitBranchProbe = nullptr;
    QString m_currentSeekOrPc = QStringLiteral("0x00000000"), m_currentTargetState = QStringLiteral("IDLE"), m_preferredMonitorHint;
    QVector<QString> m_seekHistory; int m_seekHistoryIndex = -1;
    bool m_isNavigatingHistory = false, m_showingDecompilerFallback = false, m_forceDecompilerFallback = false;
    bool m_disassemblySplitPinned = false;
    std::optional<Qt::Orientation> m_disassemblySplitOrientationOverride = std::nullopt;
    QAction* m_toggleDisassemblySplitAction = nullptr;
    QAction* m_zenModeAction = nullptr;
    bool m_zenModeActive = false;
    QByteArray m_zenSavedWindowState;
    QHash<QString, bool> m_zenSavedToolbarVisibility;
    bool m_zenSavedMenuBarVisible = true;
    bool m_zenSavedStatusBarVisible = true;
    QList<QPair<QPointer<QWidget>, bool>> m_zenSavedStatusWidgetVisibility;
    void syncZenStatusBarVisibility();
    EditorViewMode m_zenSavedEditorViewMode = EditorViewMode::SourceOnly;
    bool m_zenSavedBottomContainerVisible = true;
    QList<int> m_zenSavedVerticalSplitterSizes;
    [[nodiscard]] bool shouldEscapeExitZenMode() const;
    QAction* m_revertAllPatchesAction = nullptr;
    bool m_debugSessionActive = false, m_remoteAttachSession = false, m_attachingSlurmJob = false, m_suppressMemViewBroadcast = false, m_suppressExecutionTabSwitch = false, m_bottomConsoleMaximized = false;
    quint64 m_memInspectRequestSeq = 0;
    WorkspacePerspective m_workspacePerspective = WorkspacePerspective::Source;
    EditorViewMode m_editorViewMode = EditorViewMode::SourceOnly;
    bool m_initialShowLayoutEnforced = false;
    bool m_customLayoutLocked = false;
    bool m_initialAsmMemSyncDone = false;
    std::optional<EditorViewMode> m_preAutoAsmViewMode = std::nullopt;
    double m_savedSplitSourceRatio = 0.50;
    void applyEditorViewModeInternal(EditorViewMode mode, bool preserveAutoAsmBackup);
    void syncViewModeControls();
    void handleStoppedFrameViewMode(bool asmStep, int rankId, uint64_t pcVal, const QString& funcName);
    void autoSurfaceAssemblyInspectionDocks();
    QPushButton* m_perspSourceBtn = nullptr; QPushButton* m_perspDebugBtn = nullptr;
    QPushButton* m_perspBinaryBtn = nullptr;
    QAction* m_targetSelectorAct = nullptr; QAction* m_launchConfigSelectorAct = nullptr; QAction* m_launchOptionsAct = nullptr; QAction* m_rankCountAct = nullptr;
    QPointer<QProcess> m_nonDebugRunProcess;
    QAction* m_buildSplitAct = nullptr; QAction* m_stepOverTbAct = nullptr; QAction* m_stepIntoTbAct = nullptr; QAction* m_stepOutTbAct = nullptr;
    QAction* m_runToCursorTbAct = nullptr;
    QLabel* m_asmStepBadge = nullptr; QAction* m_asmStepBadgeAct = nullptr;
    gridlock::core::DebugStepModeController m_stepModeController;
    gridlock::services::editor::InlineRankLensService m_inlineRankLensService;
    QAction* m_pauseTbAct = nullptr; QAction* m_pauseAllTbAct = nullptr; QAction* m_stopTbAct = nullptr; QAction* m_recordHistoryAct = nullptr;
    QAction* m_stepBackTbAct = nullptr; QAction* m_revContinueTbAct = nullptr;
    QAction* m_navBackTbAct = nullptr; QAction* m_navForwardTbAct = nullptr;
    QAction* m_searchEverywhereAct = nullptr; QAction* m_seekBarTbAct = nullptr;
    QAction* m_submitSlurmJobAction = nullptr;
    QMenu* m_stepIntoMenu = nullptr;
    QMenu* m_viewMenu = nullptr;
    QList<QAction*> m_perspActs, m_dynamicToolbarActions;
    QList<QPointer<QWidget>> m_dynamicToolbarWidgets;

    /// @}

    /// @name Backend Coordinators, Rank Caches & Modeless Tool Dialogs
    /// @{
    IBackendCoordinator* m_coordinator = nullptr;
    IBackendCoordinator* m_ownedCoordinator = nullptr;
    PlainJaneTooltip* m_plainJaneTooltip = nullptr;
    gridlock::core::HpcBackend* m_hpcBackend = nullptr;
    gridlock::core::DeadlockAnalyzer* m_deadlockAnalyzer = nullptr;
    gridlock::core::MpiCollectiveAnalyzer* m_collectiveAnalyzer = nullptr;
    gridlock::core::MpiQueueAnalyzer* m_queueAnalyzer = nullptr;
    CollectiveAlignmentWidget* m_rackCollectiveWidget = nullptr;
    SpackManager* m_spackManager = nullptr;
    int m_focusedRank = 0;
    std::unordered_map<int, RankState> m_latestStates;
    QHash<int, QVector<StackFrameEntry>> m_cachedStackFrames;
    QHash<int, QVector<ThreadEntry>> m_cachedThreads;
    QHash<int, int> m_selectedFrameLevel;
    QString m_currentFile;
    QString m_activeWorkspaceDir;
    bool m_switchingWorkspace = false;
    mutable bool m_restoringEventPoints = false;
    bool m_restoringSessionState = false;
    bool m_sessionDirty = false;
    QTimer* m_sessionAutoSaveTimer = nullptr;
    QHash<QString, QHash<int, BreakpointRankMeta>> m_breakpointRankMeta;
    QHash<QString, QSet<int>> m_persistentBreakpoints;
    QSet<uint64_t> m_addressBreakpoints;
    QHash<QString, uint64_t> m_resolvedBpAddrByLoc;
    std::unique_ptr<gridlock::core::ElfBinaryInspector> m_elfInspector;
    std::map<int, uint64_t> m_dynamicLineToAddress;
    std::map<uint64_t, int> m_dynamicAddressToLine;
    std::map<int, uint64_t> m_dwarfLineToAddress;
    std::map<uint64_t, int> m_dwarfAddressToLine;
    QHash<int, int> m_rankLoopCounter;
    QString m_loadedBinaryPath;
    bool m_useRealBinaryTarget = false;
    bool m_previewFixtureOnly = false;
    bool m_autoFocusCheckPending = false;
    bool m_singleRankStepInFlight = false;
    QHash<QDockWidget*, DockHomeSlot> m_dockHomeSlots;
    QPointer<QDockWidget> m_draggingDock = nullptr;
    QPoint m_dragOffset;
    ArrayPlotDialog* m_arrayPlotDialog = nullptr;
    PointerGraphDialog* m_pointerGraphDialog = nullptr;
    CommandPaletteDialog* m_commandPaletteDialog = nullptr;
    ProgrammerCalculatorDialog* m_programmerCalculatorDialog = nullptr;
    StructLayoutDialog* m_structLayoutDialog = nullptr;
    UiShowcaseDialog* m_uiShowcaseDialog = nullptr;
    SignalCatchpointDialog* m_signalCatchpointDialog = nullptr;
    CheckpointDialog* m_checkpointDialog = nullptr;
    qint64 m_lastBareShiftReleaseMs = 0;
    bool m_bareShiftArmed = false;
    QWidget* m_windowControlsWidget = nullptr;
    QToolButton* m_windowMinimizeBtn = nullptr;
    QToolButton* m_windowMaximizeBtn = nullptr;
    QToolButton* m_windowCloseBtn = nullptr;
    bool m_menuBarWindowControlsVisible = false;
    gridlock::core::plugins::PluginManager* m_pluginManager = nullptr;
    PluginReportDockWidget* m_pluginReportDock = nullptr;
    QPointer<QMenu> m_toolsPluginsMenu;
    QPointer<QAction> m_toggleMcpServerAction;
    gridlock::core::mcp::McpServerHost* m_mcpServerHost = nullptr;
    QList<QMetaObject::Connection> m_pluginCoordConns;
    bool m_pluginSessionActive = false;
    RemoteTargetDialogState m_remoteDialogState;
    bool m_inSeek = false;
    /// @}
    QHash<QString, QPointer<LazyTabPlaceholder>> m_lazyBottomTabs;
    QHash<QString, QPointer<LazyDockHost>> m_lazyDockHosts;
    QPointer<QWidget> m_disassemblyPlaceholder;
    QHash<uint64_t, QByteArray> m_savedInstBytes;
    QSet<int> m_patchedRanks;
    struct ViewMenuCheckBinding {
        QPointer<QAction> action;
        std::function<bool()> isChecked;
    };
    QVector<ViewMenuCheckBinding> m_viewMenuCheckBindings;
    QSet<QString> m_hiddenBottomTabs;
    QPointer<QWidget> m_docksAndPanelsGrid;
    QString m_constructedThemeSignature;
    QString m_appliedThemeSignature;
    KeyChordDispatcher* m_keyChordDispatcher = nullptr;
    class PerfHudOverlay* m_perfHud = nullptr;
};

}  // namespace gridlock::ui
