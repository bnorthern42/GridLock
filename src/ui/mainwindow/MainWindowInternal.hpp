/**
 * @file MainWindowInternal.hpp
 * @brief Internal forward declarations, supporting value types, and cross-TU helpers for MainWindow.
 *
 * Keeps MainWindow.hpp concise and focused on the public, slot, and signal interface while
 * exposing shared helper declarations used across the modular MainWindow*.cpp translation units.
 */

#pragma once

#include <QString>
#include <QStringList>
#include <Qt>

#include <cstdint>

class QAction;
class QCheckBox;
class QCloseEvent;
class QColor;
class QComboBox;
class QDockWidget;
class QIcon;
class QLabel;
class QLineEdit;
class QMenu;
class QPlainTextEdit;
class QPoint;
class QPushButton;
class QSpinBox;
class QSplitter;
class QTabWidget;
class QTimer;
class QToolBar;
class QToolButton;
class QVulkanInstance;
class QWidget;

namespace gridlock {
class GdbRankCoordinator;
class VariablesDockWidget;
class PlainJaneTooltip;
}  // namespace gridlock

namespace gridlock::core {
class ElfBinaryInspector;
class HpcBackend;
class DeadlockAnalyzer;
}  // namespace gridlock::core

namespace gridlock::core::commands {
class IDebugCommand;
}  // namespace gridlock::core::commands

namespace gridlock::ui {

class MainWindow;
class CallStackDockWidget;
class ServerRackView;
class SourceCodeView;
class EditorTabManager;
class DisassemblyView;
class ReferenceManualWidget;
class DifferentialGrid;
class TerminalDockWidget;
class TerminalSessionContainer;
class MpiNetworkLogWidget;
class ProjectExplorerWidget;
class GdbConsoleWidget;
class MemView;
class RegisterView;
class SpackManager;
class ExpressionEvaluatorWidget;
class MpiDiagnosticsWidget;
class OpenMpInspectorWidget;
class ArrayPlotDialog;
class UiShowcaseDialog;
class CheckpointDialog;
class CommandPaletteDialog;
class PointerGraphDialog;
class ProgrammerCalculatorDialog;
class SignalCatchpointDialog;
class StructLayoutDialog;

/** @brief Unified workspace search hit record across symbols, strings, disassembly, and decompiler. */
struct WorkspaceSearchResult {
    QString category;       ///< Domain classification ("Symbol", "String", "Disassembly", "Decompiler").
    uint64_t address = 0;   ///< Associated 64-bit virtual memory address.
    QString label;          ///< Symbol or identifier label.
    QString contextSnippet; ///< Surrounding line or contextual snippet.
};

/** @brief Records the original splitter or QMainWindow dock area home container for a dock panel. */
struct DockHomeSlot {
    QSplitter* splitter = nullptr;
    int splitterIndex = -1;
    Qt::DockWidgetArea area = Qt::RightDockWidgetArea;
};

/** @brief Cached per-line rank filter and conditional expression metadata for breakpoints. */
struct BreakpointRankMeta {
    QString condition;
    QString logMessage;
    int rankFilter = -1;
    int ignoreCount = 0;
    bool enabled = true;
};

/// @name Cross-translation-unit internal helpers shared across MainWindow*.cpp files
/// @{
QIcon makeToolbarVectorIcon(QStringView kind, const QColor& color, int logicalPx = 12);
void syncMainToolbarButtonMetrics(QToolBar* toolbar);
void showPlainJaneTooltip(gridlock::PlainJaneTooltip* tooltip, const QPoint& globalPos, const QString& htmlText);
QWidget* createAddressSpaceNavBar(MainWindow* window, QWidget* parent);
QString resolveTutorialTarget(const QString& target);
QString ensureWritableTutorialBinaryPath(const QString& sourcePath);
QStringList collectExpressionCandidates(MainWindow* mw);
void refreshDialogCompleters(MainWindow* mw);
void graphStructTypeFromSource(MainWindow* mw, const QString& typeName);
void bindSourceViewGraphSignals(MainWindow* mw, SourceCodeView* sv);
bool isRunnableElfExecutable(const QString& filePath);
void discoverWorkspaceTargets(const QString& rootDir, QStringList* outElfs, QStringList* outMainSources);
void clearAllInspectionDocks(VariablesDockWidget* varsDock, RegisterView* regView, CallStackDockWidget* csDock,
                             MpiDiagnosticsWidget* mpiDiag, MpiNetworkLogWidget* netLog, MemView* memView,
                             DifferentialGrid* diffGrid = nullptr);
/// @}

}  // namespace gridlock::ui
