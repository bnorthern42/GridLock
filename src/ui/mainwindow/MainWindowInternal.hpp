/**
 * @file MainWindowInternal.hpp
 * @brief Supporting value types and cross-TU helpers for `MainWindow`.
 *
 * Keeps `MainWindow.hpp` concise and focused on the public, slot, and signal interface while
 * exposing shared helper declarations used across the modular `MainWindow*.cpp` translation units.
 */

#pragma once

#include "MainWindowFwd.hpp"

#include <Qt>

namespace gridlock::ui {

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
