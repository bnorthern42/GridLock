/**
 * @file MainWindowFwd.hpp
 * @brief Forward declarations and helper types for `MainWindow`.
 */

#pragma once

#include <QDockWidget>
#include <QEventLoop>
#include <QHash>
#include <QMainWindow>
#include <QMenu>
#include <QPoint>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>

namespace gridlock::core {
struct CompilerDiagnostic;
struct ProjectScaffoldResult;
class MpiCollectiveAnalyzer;
class MpiQueueAnalyzer;
}  // namespace gridlock::core

namespace gridlock::core::hpc {
enum class RankSubGroupKind;
}  // namespace gridlock::core::hpc

namespace gridlock::core::mpi {
class MpiCommunicatorRegistry;
}  // namespace gridlock::core::mpi

namespace gridlock::core::mcp {
class McpServerHost;
}  // namespace gridlock::core::mcp

namespace gridlock::core::plugins {
class PluginHostBridge;
class PluginManager;
}  // namespace gridlock::core::plugins

namespace gridlock::core::utils {
class WorkspaceGitBranchProbe;
}  // namespace gridlock::core::utils

namespace gridlock::ui {

class BreakpointsDockWidget;
class BuildDiagnosticsDockWidget;
class CaliperReportWidget;
class CodeDiagnosticsPanel;
class CollectiveAlignmentWidget;
class DocksAndPanelsGridWidget;
class ExecutionControlDock;
class FindInFilesDockWidget;
class GitDockWidget;
class PaneLayoutController;
using GitPaneLayoutController = PaneLayoutController;
class HierarchyExplorerWidget;
class KeyChordDispatcher;
class LazyDockHost;
class LazyTabPlaceholder;
class MemoryRankDiffCoordinator;
class MpiCartesianGridWidget;
class OsThreadsView;
class PerfHudOverlay;
class PluginReportDockWidget;
class SymbolsDockWidget;

}  // namespace gridlock::ui
