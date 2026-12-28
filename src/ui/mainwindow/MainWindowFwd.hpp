/**
 * @file MainWindowFwd.hpp
 * @brief Canonical Qt and project forward declarations for `MainWindow`.
 */

#pragma once

#include <QHash>
#include <QMainWindow>
#include <QPoint>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>

class QAction;
class QCheckBox;
class QCloseEvent;
class QColor;
class QComboBox;
class QDockWidget;
class QEventLoop;
class QIcon;
class QLabel;
class QLineEdit;
class QMenu;
class QMenuBar;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QScreen;
class QShowEvent;
class QSpinBox;
class QSplitter;
class QTabWidget;
class QTimer;
class QToolBar;
class QToolButton;

class IBackendCoordinator;
struct ResolvedBreakpointInfo;
struct StackFrameEntry;
struct ThreadEntry;

namespace gridlock {
struct RankState;
struct RemoteTargetDialogState;
struct RemoteTargetSpec;
class GdbRankCoordinator;
class VariablesDockWidget;
class PlainJaneTooltip;
}  // namespace gridlock

namespace gridlock::core {
struct CompilerDiagnostic;
struct ProjectScaffoldResult;
class DeadlockAnalyzer;
class ElfBinaryInspector;
class HpcBackend;
class MpiCollectiveAnalyzer;
class MpiQueueAnalyzer;
}  // namespace gridlock::core

namespace gridlock::core::commands {
class IDebugCommand;
}  // namespace gridlock::core::commands

namespace gridlock::core::hpc {
enum class RankSubGroupKind;
}  // namespace gridlock::core::hpc

namespace gridlock::core::mpi {
class MpiCommunicatorRegistry;
enum class MpiReplayMode;
}  // namespace gridlock::core::mpi

namespace gridlock::core::mcp {
class McpServerHost;
}  // namespace gridlock::core::mcp

namespace gridlock::core::plugins {
class PluginHostBridge;
class PluginManager;
}  // namespace gridlock::core::plugins

namespace gridlock::core::utils {
enum class FindFocusTarget : uint8_t;
struct SearchMatchOptions;
class WorkspaceGitBranchProbe;
}  // namespace gridlock::core::utils

namespace gridlock::ui {

class MainWindow;
struct MainWindowState;
class ArrayPlotDialog;
class BreakpointsDockWidget;
class BuildDiagnosticsDockWidget;
class CaliperReportWidget;
class CallStackDockWidget;
class CheckpointDialog;
class CodeDiagnosticsPanel;
class CollectiveAlignmentWidget;
class CommandPaletteDialog;
class DifferentialGrid;
class DisassemblyView;
class DocksAndPanelsGridWidget;
class EditorTabManager;
class ExecutionControlDock;
class ExpressionEvaluatorWidget;
class FindInFilesDockWidget;
class GdbConsoleWidget;
class GitDockWidget;
class HierarchyExplorerWidget;
class KeySequenceDispatcher;
using KeyChordDispatcher = KeySequenceDispatcher;
class LazyDockHost;
class LazyTabPlaceholder;
class MemView;
class MemoryRankDiffCoordinator;
class MpiCartesianGridWidget;
class MpiDiagnosticsWidget;
class MpiNetworkLogWidget;
class OpenMpInspectorWidget;
class OsThreadsView;
class PaneLayoutController;
using GitPaneLayoutController = PaneLayoutController;
class PerfHudOverlay;
class PluginReportDockWidget;
class PointerGraphDialog;
class ProgrammerCalculatorDialog;
class ProjectExplorerWidget;
class ReferenceManualWidget;
class ReferencesResultsWidget;
class RegisterView;
class ServerRackView;
class SignalCatchpointDialog;
class SourceCodeView;
class SpackManager;
class StructLayoutDialog;
class SymbolsDockWidget;
class TerminalDockWidget;
class TerminalSessionContainer;
class UiShowcaseDialog;

}  // namespace gridlock::ui
