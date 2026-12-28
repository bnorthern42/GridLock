/**
 * @file MainWindowState.hpp
 * @brief Internal private state structs for `MainWindow`.
 *
 * Isolates `MainWindow`'s ~233 private fields and heavy domain/Qt header dependencies behind
 * `std::unique_ptr<MainWindowState> m_state` so `MainWindow.hpp` stays compact and avoids
 * forcing transitive domain includes onto every external caller.
 */

#pragma once

#include <QDockWidget>
#include <QEventLoop>
#include <QMenu>
#include <QProcess>

#include <map>
#include <utility>

#include "../../RankState.hpp"
#include "../../core/hpc/DebugStepModeController.hpp"
#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/hpc/analysis/RegisterCatalog.hpp"
#include "../../core/hpc/system/RemoteTargetConfig.hpp"
#include "../../services/editor/InlineRankLensService.hpp"
#include "MainWindowBuildLauncher.hpp"
#include "MainWindowInternal.hpp"
#include "MainWindowLazyRegistry.hpp"
#include "MainWindowTypes.hpp"
#include "MainWindowZenController.hpp"

namespace gridlock::core {
class ConfigAutoReloader;
}

namespace gridlock::ui {

/** @brief ZEN editing mode snapshots, perspective/view-mode state, dock-home tracking, and lazy hosts. */
struct ZenLayoutState {
    bool zenModeActive = false;
    QByteArray zenSavedWindowState;
    QHash<QString, bool> zenSavedToolbarVisibility;
    bool zenSavedMenuBarVisible = true;
    bool zenSavedStatusBarVisible = true;
    QList<QPair<QPointer<QWidget>, bool>> zenSavedStatusWidgetVisibility;
    EditorViewMode zenSavedEditorViewMode = EditorViewMode::SourceOnly;
    bool zenSavedBottomContainerVisible = true;
    QList<int> zenSavedVerticalSplitterSizes;
    WorkspacePerspective workspacePerspective = WorkspacePerspective::Source;
    EditorViewMode editorViewMode = EditorViewMode::SourceOnly;
    bool disassemblySplitPinned = false;
    std::optional<Qt::Orientation> disassemblySplitOrientationOverride = std::nullopt;
    bool bottomConsoleMaximized = false;
    bool initialShowLayoutEnforced = false;
    bool customLayoutLocked = false;
    bool initialAsmMemSyncDone = false;
    std::optional<EditorViewMode> preAutoAsmViewMode = std::nullopt;
    double savedSplitSourceRatio = 0.50;
    QString activeBottomToolGroup = QStringLiteral("Build");
    bool syncingBottomToolGroup = false;
    bool syncingDockHeaders = false;
    QHash<QDockWidget*, DockHomeSlot> dockHomeSlots;
    QPointer<QDockWidget> draggingDock = nullptr;
    QPoint dragOffset;
    QHash<QString, QPointer<LazyTabPlaceholder>> lazyBottomTabs;
    QHash<QString, QPointer<LazyDockHost>> lazyDockHosts;
    QPointer<QWidget> disassemblyPlaceholder;
    QSet<QString> hiddenBottomTabs;
    QPointer<QWidget> docksAndPanelsGrid;
    QString constructedThemeSignature;
    QString appliedThemeSignature;
    QString preferredMonitorHint;
};

/** @brief Non-owning widget, dock, menu, toolbar, action, status-bar, and chrome control pointers. */
struct ChromeControls {
    ServerRackView* serverRackView = nullptr;
    QMenu* recentSessionsMenu = nullptr;
    QMenu* sessionSnapshotsMenu = nullptr;
    EditorTabManager* editorTabManager = nullptr;
    DisassemblyView* disassemblyView = nullptr;
    ReferenceManualWidget* referenceManualWidget = nullptr;
    DifferentialGrid* differentialGrid = nullptr;
    ProjectExplorerWidget* projectExplorerWidget = nullptr;
    TerminalDockWidget* terminalDock = nullptr;
    SymbolsDockWidget* symbolsDockWidget = nullptr;
    HierarchyExplorerWidget* hierarchyExplorerWidget = nullptr;
    QDockWidget* hierarchyDock = nullptr;
    BuildDiagnosticsDockWidget* buildDiagnosticsDock = nullptr;
    CodeDiagnosticsPanel* codeDiagnosticsPanel = nullptr;
    FindInFilesDockWidget* findInFilesDock = nullptr;
    ReferencesResultsWidget* referencesResultsWidget = nullptr;
    GitDockWidget* gitDockWidget = nullptr;
    GitPaneLayoutController* gitPaneLayoutController = nullptr;
    GdbConsoleWidget* gdbConsoleWidget = nullptr;
    MemView* memView = nullptr;
    MemoryRankDiffCoordinator* memDiffCoordinator = nullptr;
    RegisterView* registerView = nullptr;
    ExpressionEvaluatorWidget* expressionEvaluatorWidget = nullptr;
    gridlock::VariablesDockWidget* variablesDockWidget = nullptr;
    CallStackDockWidget* callStackDockWidget = nullptr;
    BreakpointsDockWidget* breakpointsDockWidget = nullptr;
    ExecutionControlDock* executionControlDock = nullptr;
    MpiDiagnosticsWidget* mpiDiagnosticsWidget = nullptr;
    OpenMpInspectorWidget* openMpInspectorWidget = nullptr;
    OsThreadsView* osThreadsView = nullptr;
    CaliperReportWidget* caliperReportWidget = nullptr;
    QComboBox* serverRackCommCombo = nullptr;
    QComboBox* watchCommCombo = nullptr;
    MpiCartesianGridWidget* serverRackCartGrid = nullptr;
    CollectiveAlignmentWidget* rackCollectiveWidget = nullptr;
    SpackManager* spackManager = nullptr;
    PluginReportDockWidget* pluginReportDock = nullptr;
    QWidget* bottomToolRail = nullptr;
    QTabWidget* bottomTabs = nullptr;
    QWidget* bottomTabsCorner = nullptr;
    QToolButton* bottomTabsPopOutBtn = nullptr;
    QLineEdit* programLaunchCommandEdit = nullptr;
    QPlainTextEdit* programOutputView = nullptr;
    QComboBox* programOutputRankFilter = nullptr;
    QVector<std::pair<int, QString>> programOutputLines;
    QTimer* programOutputFlushTimer = nullptr;
    QTimer* telemetryTimer = nullptr;
    QStringList pendingProgramOutputBatch;
    QHash<QString, QToolButton*> bottomRailButtons;
    QComboBox* targetSelector = nullptr;
    QComboBox* launchConfigSelector = nullptr;
    QToolButton* launchOptionsBtn = nullptr;
    QLineEdit* launchOptionsArgsEdit = nullptr;
    QLineEdit* launchOptionsWorkDirEdit = nullptr;
    QCheckBox* launchOptionsStopAtMainCheck = nullptr;
    QSpinBox* rankCountSpin = nullptr;
    QComboBox* executionScopeCombo = nullptr;
    QAction* executionScopeAction = nullptr;
    QAction* runAction = nullptr;
    QAction* continueAction = nullptr;
    QAction* stepOverAction = nullptr;
    QAction* stepIntoAction = nullptr;
    QAction* stepOutAction = nullptr;
    QAction* runToCursorAction = nullptr;
    QAction* stepAction = nullptr;
    QAction* pauseAction = nullptr;
    QAction* pauseAllAction = nullptr;
    QAction* stopAction = nullptr;
    QPushButton* navBackBtn = nullptr;
    QPushButton* navForwardBtn = nullptr;
    QLineEdit* seekBar = nullptr;
    QWidget* addressNavBar = nullptr;
    QLabel* statusTelemetryLabel = nullptr;
    QLabel* statusVimPendingLabel = nullptr;
    QLabel* statusVimModeLabel = nullptr;
    QToolButton* statusDiagnosticsBtn = nullptr;
    QLabel* statusGitBranchLabel = nullptr;
    gridlock::core::utils::WorkspaceGitBranchProbe* gitBranchProbe = nullptr;
    QAction* toggleDisassemblySplitAction = nullptr;
    QAction* zenModeAction = nullptr;
    QAction* revertAllPatchesAction = nullptr;
    QAction* trustWorkspaceAction = nullptr;
    QPushButton* perspSourceBtn = nullptr;
    QPushButton* perspDebugBtn = nullptr;
    QPushButton* perspBinaryBtn = nullptr;
    QAction* targetSelectorAct = nullptr;
    QAction* launchConfigSelectorAct = nullptr;
    QAction* launchOptionsAct = nullptr;
    QAction* rankCountAct = nullptr;
    QAction* buildSplitAct = nullptr;
    QAction* stepOverTbAct = nullptr;
    QAction* stepIntoTbAct = nullptr;
    QAction* stepOutTbAct = nullptr;
    QAction* runToCursorTbAct = nullptr;
    QLabel* asmStepBadge = nullptr;
    QAction* asmStepBadgeAct = nullptr;
    QAction* pauseTbAct = nullptr;
    QAction* pauseAllTbAct = nullptr;
    QAction* stopTbAct = nullptr;
    QAction* recordHistoryAct = nullptr;
    QAction* stepBackTbAct = nullptr;
    QAction* revContinueTbAct = nullptr;
    QAction* navBackTbAct = nullptr;
    QAction* navForwardTbAct = nullptr;
    QAction* searchEverywhereAct = nullptr;
    QAction* seekBarTbAct = nullptr;
    QAction* submitSlurmJobAction = nullptr;
    QMenu* stepIntoMenu = nullptr;
    QMenu* viewMenu = nullptr;
    QMetaObject::Connection viewMenuGitBlameConn;
    QList<QAction*> perspActs;
    QList<QAction*> dynamicToolbarActions;
    QList<QPointer<QWidget>> dynamicToolbarWidgets;
    QWidget* windowControlsWidget = nullptr;
    QToolButton* windowMinimizeBtn = nullptr;
    QToolButton* windowMaximizeBtn = nullptr;
    QToolButton* windowCloseBtn = nullptr;
    bool menuBarWindowControlsVisible = false;
    QPointer<QMenu> toolsPluginsMenu;
    QPointer<class DockOwnershipGuard> dockOwnershipGuard;
    QPointer<QAction> toggleMcpServerAction;
    QVector<ViewMenuCheckBinding> viewMenuCheckBindings;
    KeyChordDispatcher* keyChordDispatcher = nullptr;
    PerfHudOverlay* perfHud = nullptr;
    QPointer<gridlock::core::ConfigAutoReloader> configAutoReloader;
};

/** @brief Active debugger coordinator, rank/stack/breakpoint/ELF caches, launch processes, and session runtime state. */
struct DebugSessionState {
    bool syncingFocusedRank = false;
    gridlock::core::mpi::MpiCommunicatorRegistry* commRegistry = nullptr;
    QString activeSessionFilePath;
    QString recoveryJournalOverrideDir;
    bool isClosing = false;
    bool isShuttingDown = false;
    bool tutorialPickerActive = false;
    QPointer<QEventLoop> activeCompileLoop;
    QPointer<QProcess> tutorialCompileProcess;
    bool stopAtMainOnLaunch = true;
    bool stopAtMainExplicit = false;
    bool sessionRestoredEmptyBps = false;
    bool syncingScopeUi = false;
    QString customRankSubsetSpec;
    QString currentSeekOrPc = QStringLiteral("0x00000000");
    QString currentTargetState = QStringLiteral("IDLE");
    QVector<QString> seekHistory;
    int seekHistoryIndex = -1;
    bool isNavigatingHistory = false;
    bool showingDecompilerFallback = false;
    bool forceDecompilerFallback = false;
    bool debugSessionActive = false;
    bool remoteAttachSession = false;
    bool attachingSlurmJob = false;
    bool suppressMemViewBroadcast = false;
    bool suppressExecutionTabSwitch = false;
    quint64 memInspectRequestSeq = 0;
    QPointer<QProcess> nonDebugRunProcess;
    gridlock::core::DebugStepModeController stepModeController;
    gridlock::services::editor::InlineRankLensService inlineRankLensService;
    IBackendCoordinator* coordinator = nullptr;
    IBackendCoordinator* ownedCoordinator = nullptr;
    gridlock::core::HpcBackend* hpcBackend = nullptr;
    gridlock::core::DeadlockAnalyzer* deadlockAnalyzer = nullptr;
    gridlock::core::MpiCollectiveAnalyzer* collectiveAnalyzer = nullptr;
    gridlock::core::MpiQueueAnalyzer* queueAnalyzer = nullptr;
    int focusedRank = 0;
    std::unordered_map<int, RankState> latestStates;
    QHash<int, QVector<StackFrameEntry>> cachedStackFrames;
    QHash<int, QVector<ThreadEntry>> cachedThreads;
    QHash<int, int> selectedFrameLevel;
    QString currentFile;
    QString activeWorkspaceDir;
    bool switchingWorkspace = false;
    mutable bool restoringEventPoints = false;
    bool restoringSessionState = false;
    bool sessionDirty = false;
    QTimer* sessionAutoSaveTimer = nullptr;
    QHash<QString, QHash<int, BreakpointRankMeta>> breakpointRankMeta;
    QHash<QString, QSet<int>> persistentBreakpoints;
    QSet<uint64_t> addressBreakpoints;
    QHash<QString, uint64_t> resolvedBpAddrByLoc;
    std::unique_ptr<gridlock::core::ElfBinaryInspector> elfInspector;
    std::map<int, uint64_t> dynamicLineToAddress;
    std::map<uint64_t, int> dynamicAddressToLine;
    std::map<int, uint64_t> dwarfLineToAddress;
    std::map<uint64_t, int> dwarfAddressToLine;
    QHash<int, int> rankLoopCounter;
    QString loadedBinaryPath;
    bool useRealBinaryTarget = false;
    bool previewFixtureOnly = false;
    bool autoFocusCheckPending = false;
    bool singleRankStepInFlight = false;
    gridlock::core::plugins::PluginManager* pluginManager = nullptr;
    gridlock::core::mcp::McpServerHost* mcpServerHost = nullptr;
    QList<QMetaObject::Connection> pluginCoordConns;
    QMetaObject::Connection tbreakHitConn;
    bool pluginSessionActive = false;
    bool inSeek = false;
    bool processingActionPipelineHit = false;
    QHash<int, int> autoContinueCountInWindow;
    QHash<int, qint64> autoContinueWindowStartMs;
    QString activeSchedulerLockingMode = QStringLiteral("off");
    QString lastCliAutomationError;
    struct GdbConsoleReplayEntry {
        int rank = 0;
        QString text;
        bool isInput = false;
        bool isErr = false;
        bool isConsoleOutput = false;
    };
    QVector<GdbConsoleReplayEntry> pendingGdbConsoleReplay;
    QVector<std::pair<QString, bool>> pendingSpackConsoleReplay;
    struct MpiNetworkLogReplayEntry {
        QString tag;
        QString text;
        bool isError = false;
    };
    QVector<MpiNetworkLogReplayEntry> pendingMpiNetworkLogReplay;
    QString lastNonDebugPthreadTraceFile;
    QHash<int, QJsonArray> cachedRegisterSnapshots;
    QHash<int, std::pair<uint64_t, core::hpc::CpuArch>> cachedFtzDazSamples;
    struct PendingSigfpeHighlight {
        QString regName;
        int laneIndex = -1;
        QString summary;
    };
    QHash<int, PendingSigfpeHighlight> cachedSigfpeHighlights;
    QHash<uint64_t, QByteArray> savedInstBytes;
    QSet<int> patchedRanks;
};

/** @brief Modeless tool dialog pointers, hover tooltip, bare-shift Search Everywhere trigger, and remote target state. */
struct DialogRegistry {
    PlainJaneTooltip* plainJaneTooltip = nullptr;
    ArrayPlotDialog* arrayPlotDialog = nullptr;
    PointerGraphDialog* pointerGraphDialog = nullptr;
    CommandPaletteDialog* commandPaletteDialog = nullptr;
    ProgrammerCalculatorDialog* programmerCalculatorDialog = nullptr;
    StructLayoutDialog* structLayoutDialog = nullptr;
    UiShowcaseDialog* uiShowcaseDialog = nullptr;
    SignalCatchpointDialog* signalCatchpointDialog = nullptr;
    CheckpointDialog* checkpointDialog = nullptr;
    qint64 lastBareShiftReleaseMs = 0;
    bool bareShiftArmed = false;
    RemoteTargetDialogState remoteDialogState;
    std::function<bool(const QString&)> newWindowLauncherForTesting;
    std::function<std::pair<int, bool>(const QString&)> openProjectPromptForTesting;
};

/** @brief Aggregate PIMPL state container owned by `MainWindow`. */
struct MainWindowState {
    ZenLayoutState zen;
    ChromeControls chrome;
    DebugSessionState debug;
    DialogRegistry dialogs;
    std::unique_ptr<MainWindowLazyRegistry> lazyRegistry;
    std::unique_ptr<MainWindowZenController> zenController;
    std::unique_ptr<MainWindowBuildLauncher> buildLauncher;
};

}  // namespace gridlock::ui
