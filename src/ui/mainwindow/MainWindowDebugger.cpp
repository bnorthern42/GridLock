/**
 * @file MainWindowDebugger.cpp
 * @brief Dynamic statement-to-instruction mapping, rank-aware stepping, and debug session lifecycle.
 *
 * Implements dynamic source line resolution, per-rank preview control-flow stepping,
 * start/step/continue/stop/shutdown debug session workflows, and Debug menu action bootstrapping.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include <algorithm>
#include <initializer_list>
#include <utility>

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QSet>
#include <QSpinBox>
#include <QTableWidget>

#include "../../RankState.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/hpc/analysis/ParallelStackTrie.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/system/LocalSlurmBackend.hpp"
#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../EditorTabManager.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../dialogs/plotter/ArrayPlotDialog.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/preferences/HpcSettingsPages.hpp"
#include "../docks/BreakpointsDockWidget.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../../core/managers/BreakpointManager.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include <QMessageBox>
#include <QPushButton>
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"

namespace gridlock::ui {

/** @brief Strips inline C-style block and single-line (`//`) comments from one source line. */
static QString stripLineComments(const QString& rawLine, bool* inBlockComment) {
    QString line = rawLine.trimmed();
    if (inBlockComment && *inBlockComment) {
        const int endIdx = line.indexOf(QStringLiteral("*/"));
        if (endIdx == -1) return QString();
        *inBlockComment = false;
        line = line.mid(endIdx + 2).trimmed();
    }
    while (line.contains(QStringLiteral("/*"))) {
        const int s = line.indexOf(QStringLiteral("/*")), e = line.indexOf(QStringLiteral("*/"), s + 2);
        if (e != -1) line = (line.left(s) + line.mid(e + 2)).trimmed();
        else { if (inBlockComment) *inBlockComment = true; line = line.left(s).trimmed(); break; }
    }
    const int sc = line.indexOf(QStringLiteral("//"));
    return (sc != -1) ? line.left(sc).trimmed() : line;
}

struct MainWindowDebugMenuBootstrap : public QObject {
    using QObject::QObject;
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event && (event->type() == QEvent::Show || event->type() == QEvent::Polish)) {
            if (auto* mw = qobject_cast<MainWindow*>(watched);
                mw && mw->property("gl_ctor_done").toBool() &&
                !mw->findChild<QAction*>(QStringLiteral("actionSignalsAndCatchpoints"))) {
                mw->rebuildDynamicSourceLineMap();
            }
        }
        return false;
    }
};
static const bool s_debugMenuHooked = []() {
    QCoreApplication::startingUp();
    qAddPreRoutine([]() { if (qApp) qApp->installEventFilter(new MainWindowDebugMenuBootstrap(qApp)); });
    if (qApp) qApp->installEventFilter(new MainWindowDebugMenuBootstrap(qApp));
    return true;
}();

void MainWindow::wireTemporaryBreakpointHit() {
    if (!m_state->debug.coordinator || m_state->debug.coordinator->property("gl_tbreak_hit_wired").toBool()) return;
    m_state->debug.coordinator->setProperty("gl_tbreak_hit_wired", true);
    connect(m_state->debug.coordinator, &IBackendCoordinator::temporaryBreakpointHit, this, [this](int, const QString& f, int ln) {
        const QString base = QFileInfo(f).fileName();
        auto clr = [&](SourceCodeView* v) { if (v && (v->currentFile() == f || QFileInfo(v->currentFile()).fileName() == base)) v->removeBreakpointQuietly(ln); };
        if (m_state->chrome.editorTabManager) { for (SourceCodeView* v : m_state->chrome.editorTabManager->openViews()) clr(v); }
        else clr(sourceCodeView());
    });
}

void MainWindow::applyPreviewStopState(int rank, uint64_t addr, const QString& status) {
    const QString hex = QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0'));
    const int line = addressToSourceLine(addr);
    const bool keepLinear = m_state->chrome.disassemblyView && !m_state->chrome.disassemblyView->isGraphMode() && !m_state->chrome.disassemblyView->isDecompilerMode() &&
                            !m_state->chrome.disassemblyView->isSplitGraphDecompilerMode() && !m_state->debug.forceDecompilerFallback &&
                            m_state->zen.workspacePerspective == WorkspacePerspective::Debug;
    seekToAddressOrExpression(hex);
    if (keepLinear && m_state->chrome.disassemblyView) { m_state->debug.showingDecompilerFallback = false; m_state->chrome.disassemblyView->setSplitGraphDecompilerMode(false); m_state->chrome.disassemblyView->setGraphMode(false); }
    if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setActiveSteppingRank(rank, addr);
    if (SourceCodeView* srcView = sourceCodeView()) srcView->highlightExecutionLine(line);
    if (m_state->dialogs.arrayPlotDialog && m_state->dialogs.arrayPlotDialog->isVisible()) m_state->dialogs.arrayPlotDialog->onTargetStopped(rank);
    if (m_state->dialogs.pointerGraphDialog && m_state->dialogs.pointerGraphDialog->isVisible()) m_state->dialogs.pointerGraphDialog->onTargetStopped(rank);
    updateStatusTelemetry(hex, status);
}

void MainWindow::bindSourceCodeViewSignals(SourceCodeView* sv) {
    if (!sv || sv->property("gl_exec_wired").toBool()) return;
    sv->setProperty("gl_exec_wired", true);
    connect(sv, &SourceCodeView::runToCursorRequested, this, [this](const QString& f, int ln) { runToCursorWorkflow(f, ln); });
    connect(sv, &SourceCodeView::jumpToLineRequested, this, [this](const QString& f, int ln) { jumpToLocationWorkflow(f, ln); });
    connect(sv, &SourceCodeView::breakpointEnabledToggled, this, [this](const QString& f, int ln, bool en) {
        const QString absPath = QFileInfo(f).absoluteFilePath();
        m_state->debug.breakpointRankMeta[absPath][ln].enabled = en;
        if (!m_state->debug.restoringEventPoints) persistBreakpointMetadataToConfig();
        if (m_state->debug.coordinator) m_state->debug.coordinator->setBreakpointEnabled(f, ln, en);
        if (!m_state->debug.restoringEventPoints) refreshBreakpointsDock();
    });
    connect(sv, &SourceCodeView::temporaryBreakpointInserted, this, [this](const QString& f, int ln, const QString& c, int rf) {
        wireTemporaryBreakpointHit();
        if (m_state->debug.coordinator) m_state->debug.coordinator->insertTemporaryBreakpoint(f, ln, c, rf);
        refreshBreakpointsDock();
    });
    connect(sv, &SourceCodeView::breakpointCommandsChanged, this, [this](const QString& f, int ln, const QStringList& cmds) {
        if (m_state->debug.coordinator) m_state->debug.coordinator->setBreakpointCommands(f, ln, cmds);
        refreshBreakpointsDock();
    });
    connect(sv, &SourceCodeView::breakpointOptionsChanged, this, [this](const QString& f, int ln, int ign, const QString& logMsg) {
        const QString absPath = QFileInfo(f).absoluteFilePath();
        auto& meta = m_state->debug.breakpointRankMeta[absPath][ln];
        meta.ignoreCount = (std::max)(0, ign); meta.logMessage = logMsg;
        if (!m_state->debug.restoringEventPoints) persistBreakpointMetadataToConfig();
        if (m_state->debug.coordinator) m_state->debug.coordinator->configureBreakpointOptions(f, ln, ign, logMsg);
        if (!m_state->debug.restoringEventPoints) refreshBreakpointsDock();
    });
    if (!sv->property("gridlockSourceSyncBound").toBool()) {
        sv->setProperty("gridlockSourceSyncBound", true);
        const QPointer<SourceCodeView> viewGuard(sv);
        connect(sv, &SourceCodeView::sourceLineSelected, this, [this, viewGuard](int lineOneBased) {
            uint64_t addr = 0ULL;
            if (viewGuard && !viewGuard->currentFile().isEmpty() && m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
                addr = m_state->debug.elfInspector->sourceLocationToAddress(viewGuard->currentFile(), lineOneBased);
            }
            if (addr == 0ULL) addr = sourceLineToAddress(lineOneBased);
            if (addr == 0ULL) return;
            const bool keepLinear = m_state->chrome.disassemblyView && !m_state->chrome.disassemblyView->isGraphMode() &&
                                    !m_state->chrome.disassemblyView->isDecompilerMode() &&
                                    !m_state->chrome.disassemblyView->isSplitGraphDecompilerMode() &&
                                    !m_state->debug.forceDecompilerFallback &&
                                    (m_state->zen.workspacePerspective != WorkspacePerspective::Binary || m_state->zen.disassemblySplitPinned);
            seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0')));
            if (keepLinear && m_state->chrome.disassemblyView) {
                m_state->debug.showingDecompilerFallback = false;
                m_state->chrome.disassemblyView->setSplitGraphDecompilerMode(false);
                m_state->chrome.disassemblyView->setGraphMode(false);
            }
        });
    }
}

void MainWindow::setupDebugMenu(QMenuBar* menuBar) {
    if (!menuBar) return;
    QMenu* debugMenu = menuBar->addMenu(tr("&Debug"));
    debugMenu->setObjectName(QStringLiteral("menuDebug"));
    auto addDbgAct = [&](QMenu* target, const QString& text, const QString& obj, const QKeySequence& ks, auto slotFn) -> QAction* {
        QAction* a = target->addAction(text, this, slotFn);
        if (!obj.isEmpty()) a->setObjectName(obj);
        if (!ks.isEmpty()) a->setShortcut(ks);
        return a;
    };

    // Launch & Attach (5 items)
    if (m_state->chrome.runAction) debugMenu->addAction(m_state->chrome.runAction);
    addDbgAct(debugMenu, tr("Run &without Debugger"), QStringLiteral("debug.run_without_debugger"),
              QKeySequence(Qt::CTRL | Qt::Key_F5), [this]() { (void)runTargetWithoutDebuggerWorkflow(); });
    addDbgAct(debugMenu, tr("&Attach to Process..."), QStringLiteral("actionAttachProcess"),
              QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P), [this]() { attachToProcessWorkflow(); });
    m_state->chrome.submitSlurmJobAction = addDbgAct(debugMenu, tr("Submit &Slurm Job..."), QStringLiteral("actionSubmitSlurmJob"),
                                       QKeySequence(), [this]() { onSubmitSlurmJob(); });
    m_state->chrome.submitSlurmJobAction->setVisible(gridlock::core::ConfigManager::instance().hpcSettings().enableSlurmMenu);
    addDbgAct(debugMenu, tr("Run / Debug &Configurations..."), QStringLiteral("actionLaunchConfigurations"),
              QKeySequence(), [this]() { openLaunchConfigurationsDialog(); });

    debugMenu->addSeparator();
    // Execution Control (5 items)
    for (QAction* sa : {m_state->chrome.continueAction, m_state->chrome.pauseAction, m_state->chrome.pauseAllAction, m_state->chrome.stopAction}) {
        if (sa) debugMenu->addAction(sa);
    }
    QMenu* scopeMenu = debugMenu->addMenu(tr("Execution Scop&e"));
    scopeMenu->setObjectName(QStringLiteral("menuDebugExecutionScope"));
    auto selectScope = [this](int comboIdx) {
        if (m_state->chrome.executionScopeCombo && comboIdx >= 0 && comboIdx < m_state->chrome.executionScopeCombo->count()) {
            m_state->chrome.executionScopeCombo->setCurrentIndex(comboIdx);
        }
    };
    addDbgAct(scopeMenu, tr("&All Ranks"), QStringLiteral("actionScopeAllRanks"), QKeySequence(), [selectScope]() { selectScope(0); });
    addDbgAct(scopeMenu, tr("&Focused Rank"), QStringLiteral("actionScopeFocusedRank"), QKeySequence(), [selectScope]() { selectScope(1); });
    addDbgAct(scopeMenu, tr("&Stopped Ranks"), QStringLiteral("actionScopeStoppedRanks"), QKeySequence(), [selectScope]() { selectScope(4); });

    debugMenu->addSeparator();
    // Stepping & Time-Travel (7 items)
    for (QAction* sa : {m_state->chrome.stepOverAction, m_state->chrome.stepIntoAction, m_state->chrome.stepOutAction, m_state->chrome.stepAction}) {
        if (sa) debugMenu->addAction(sa);
    }
    addDbgAct(debugMenu, tr("Step Over Instruction (&nexti)"), QStringLiteral("actionNextInstruction"),
              QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F10), [this]() { nextInstructionWorkflow(); });
    if (m_state->chrome.runToCursorAction) {
        debugMenu->addAction(m_state->chrome.runToCursorAction);
    } else {
        addDbgAct(debugMenu, tr("Run to C&ursor"), QStringLiteral("actionRunToCursor"),
                  QKeySequence(Qt::CTRL | Qt::Key_F10), [this]() { runToCursorWorkflow(); });
    }
    QMenu* timeTravelMenu = debugMenu->addMenu(tr("&Time-Travel"));
    timeTravelMenu->setObjectName(QStringLiteral("menuDebugTimeTravel"));
    addDbgAct(timeTravelMenu, tr("&Record History"), QStringLiteral("actionRecordHistory"), QKeySequence(), [this]() {
        if (auto* recBtn = findChild<QPushButton*>(QStringLiteral("toolbarRecordHistoryBtn"))) recBtn->toggle();
    });
    addDbgAct(timeTravelMenu, tr("Step &Back"), QStringLiteral("actionStepBack"), QKeySequence(), [this]() { reverseStepOverWorkflow(); });
    addDbgAct(timeTravelMenu, tr("Re&verse Continue"), QStringLiteral("actionReverseContinue"), QKeySequence(), [this]() { reverseContinueWorkflow(); });

    debugMenu->addSeparator();
    // Flow Control, Breakpoints & EventPoints (5 items)
    addDbgAct(debugMenu, tr("Set Next Statement / &Jump..."), QStringLiteral("actionJumpToLine"), QKeySequence(), [this]() {
        SourceCodeView* sv = sourceCodeView(); if (!sv) return;
        int ln = sv->currentLineNumber();
        if (ln <= 0 || ln == sv->executionLine()) {
            bool ok = false;
            ln = QInputDialog::getInt(this, tr("Set Next Statement / Jump"), tr("Target source line (1-based):"),
                                      (std::max)(1, ln), 1, (std::max)(1, sv->blockCount()), 1, &ok);
            if (!ok) return;
        }
        jumpToLocationWorkflow(sv->currentFile(), ln);
    });
    addDbgAct(debugMenu, tr("Force Early Re&turn..."), QStringLiteral("actionForceEarlyReturn"), QKeySequence(), [this]() { forceEarlyReturnWorkflow(QString(), true); });
    addDbgAct(debugMenu, tr("&Execution Control Center..."), QStringLiteral("actionExecutionControlCenter"),
              QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B), [this]() { openExecutionControlCenter(); });
    addDbgAct(debugMenu, tr("Add Function &Breakpoint..."), QStringLiteral("actionAddFunctionBreakpoint"), QKeySequence(), [this]() {
        if (m_state->chrome.breakpointsDockWidget) m_state->chrome.breakpointsDockWidget->promptAddFunctionBreakpoint();
    });
    addDbgAct(debugMenu, tr("Break on Function Rege&x (rbreak)..."), QStringLiteral("actionRegexBreakpoint"), QKeySequence(), [this]() { insertRegexBreakpointWorkflow(QString(), true); });

    debugMenu->addSeparator();
    // Checkpoints & Signals (2 items)
    addDbgAct(debugMenu, tr("Process Chec&kpoints..."), QStringLiteral("actionProcessCheckpoints"),
              QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_K), [this]() { openProcessCheckpoints(); });
    addDbgAct(debugMenu, tr("Si&gnals && Catchpoints..."), QStringLiteral("actionSignalsAndCatchpoints"),
              QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S), [this]() { openSignalsAndCatchpoints(); });
}

void MainWindow::rebuildDynamicSourceLineMap() {
    gridlock::core::ShortcutManager::instance().syncMenuActionsFromMainWindow();

    if (m_state->chrome.disassemblyView && !m_state->chrome.disassemblyView->property("gl_exec_wired").toBool()) {
        m_state->chrome.disassemblyView->setProperty("gl_exec_wired", true);
        connect(m_state->chrome.disassemblyView, &DisassemblyView::stepInstructionRequested, this, &MainWindow::stepInstructionWorkflow);
        connect(m_state->chrome.disassemblyView, &DisassemblyView::nextInstructionRequested, this, &MainWindow::nextInstructionWorkflow);
        connect(m_state->chrome.disassemblyView, &DisassemblyView::runToAddressRequested, this, &MainWindow::runToAddressWorkflow);
        connect(m_state->chrome.disassemblyView, &DisassemblyView::jumpToAddressRequested, this, [this](uint64_t a) { jumpToAddressWorkflow(a); });
        connect(m_state->chrome.disassemblyView, &DisassemblyView::addressBreakpointToggled,
                this, &MainWindow::onDisassemblyAddressBreakpointToggled);
    }
    wireTemporaryBreakpointHit();
    if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) bindSourceCodeViewSignals(sv);
        connect(m_state->chrome.editorTabManager, &EditorTabManager::sourceViewCreated, this,
                &MainWindow::bindSourceCodeViewSignals, Qt::UniqueConnection);
        if (!m_state->chrome.editorTabManager->property("gl_exec_wired").toBool()) {
            m_state->chrome.editorTabManager->setProperty("gl_exec_wired", true);
            connect(m_state->chrome.editorTabManager, &EditorTabManager::currentChanged, this,
                    [this](int) { bindSourceCodeViewSignals(getSourceCodeView()); });
        }
    } else {
        bindSourceCodeViewSignals(sourceCodeView());
    }

    if (m_state->chrome.callStackDockWidget && !m_state->chrome.callStackDockWidget->property("gl_exec_wired").toBool()) {
        m_state->chrome.callStackDockWidget->setProperty("gl_exec_wired", true);
        connect(m_state->chrome.callStackDockWidget, &CallStackDockWidget::forceEarlyReturnRequested, this,
                [this](int) { forceEarlyReturnWorkflow(QString(), true); });
    }

    m_state->debug.dynamicLineToAddress.clear(); m_state->debug.dynamicAddressToLine.clear();
    if (m_state->debug.useRealBinaryTarget && !m_state->debug.dwarfLineToAddress.empty()) {
        m_state->debug.dynamicLineToAddress = m_state->debug.dwarfLineToAddress; m_state->debug.dynamicAddressToLine = m_state->debug.dwarfAddressToLine; return;
    }
    const SourceCodeView* srcView = sourceCodeView();
    if (!srcView || srcView->toPlainText().isEmpty()) return;
    const QStringList lines = srcView->toPlainText().split(QLatin1Char('\n'));
    bool inBlockComment = false;
    int mainLine = -1, initLine = -1, structLine = -1, forLoopLine = -1, dataIdLine = -1, coordsLine = -1, printfLine = -1, finalizeLine = -1, returnLine = -1;
    for (int i = 0; i < lines.size(); ++i) {
        const int ln = i + 1;
        const QString line = stripLineComments(lines[i], &inBlockComment);
        if (line.isEmpty()) continue;
        if (mainLine == -1 && (line.contains(QStringLiteral("int main")) || line.contains(QStringLiteral("main(")))) mainLine = ln;
        else if (mainLine != -1 && initLine == -1 && line.contains(QStringLiteral("MPI_Init"))) initLine = ln;
        else if (mainLine != -1 && structLine == -1 && (line.contains(QStringLiteral("data[")) || (line.contains(QStringLiteral("DeeplyNested")) && line.contains(QStringLiteral("data"))))) structLine = ln;
        else if (forLoopLine == -1 && line.contains(QStringLiteral("for")) && line.contains(QStringLiteral("int i"))) forLoopLine = ln;
        else if (dataIdLine == -1 && line.contains(QStringLiteral("data[i].id"))) dataIdLine = ln;
        else if (coordsLine == -1 && (line.contains(QStringLiteral("coords")) || line.contains(QStringLiteral("values[")))) coordsLine = ln;
        else if (printfLine == -1 && line.contains(QStringLiteral("printf"))) printfLine = ln;
        else if (finalizeLine == -1 && line.contains(QStringLiteral("MPI_Finalize"))) finalizeLine = ln;
        else if (returnLine == -1 && line.contains(QStringLiteral("return 0"))) returnLine = ln;
    }
    for (auto [var, def] : std::initializer_list<std::pair<int*, int>>{
             {&mainLine, 12}, {&initLine, 13}, {&structLine, 15}, {&forLoopLine, 16}, {&dataIdLine, 17},
             {&coordsLine, 19}, {&printfLine, 23}, {&finalizeLine, 24}, {&returnLine, 25}}) if (*var == -1) *var = def;
    m_state->debug.dynamicLineToAddress = {{mainLine, 0x00401120ULL}, {structLine, 0x00401128ULL}, {initLine, 0x0040113dULL},
                              {forLoopLine, 0x00401149ULL}, {dataIdLine, 0x0040114fULL}, {coordsLine, 0x00401157ULL},
                              {printfLine, 0x0040116eULL}, {finalizeLine, 0x00401178ULL}, {returnLine, 0x00401183ULL}};
    m_state->debug.dynamicAddressToLine = {{0x00401120ULL, mainLine}, {0x00401124ULL, mainLine}, {0x00401125ULL, mainLine},
                              {0x00401128ULL, structLine}, {0x0040112fULL, structLine}, {0x00401136ULL, structLine},
                              {0x0040113dULL, initLine}, {0x00401142ULL, forLoopLine}, {0x00401149ULL, forLoopLine},
                              {0x0040114dULL, forLoopLine}, {0x0040114fULL, dataIdLine}, {0x00401152ULL, dataIdLine},
                              {0x00401155ULL, dataIdLine}, {0x00401157ULL, coordsLine}, {0x0040115fULL, coordsLine},
                              {0x00401163ULL, coordsLine}, {0x00401168ULL, coordsLine}, {0x0040116aULL, coordsLine},
                              {0x0040116eULL, printfLine}, {0x00401178ULL, finalizeLine}, {0x0040117dULL, finalizeLine},
                              {0x00401182ULL, returnLine}, {0x00401183ULL, returnLine}};
}

/** @brief Scans active SourceCodeView text and returns 1-based line of first matching statement. */
int MainWindow::findSourceLineForStatement(const QString& pattern) const {
    const SourceCodeView* srcView = sourceCodeView();
    if (!srcView) return -1;
    const QStringList lines = srcView->toPlainText().split(QLatin1Char('\n'));
    bool inBlockComment = false;
    for (int i = 0; i < lines.size(); ++i) if (stripLineComments(lines[i], &inBlockComment).contains(pattern, Qt::CaseSensitive)) return i + 1;
    return -1;
}

/** @brief Returns the 0-based active stepping rank governed by the master setFocusedRank() hub. */
int MainWindow::activeSteppingRank() const { return m_state->debug.focusedRank; }

/** @brief Computes the next instruction address for an MPI rank considering control-flow branches and loops. */
uint64_t MainWindow::advanceRankProgramCounter(int rank, uint64_t pc) {
    switch (pc) {
        case 0x00401142ULL: m_state->debug.rankLoopCounter[rank] = 0; return 0x00401149ULL;
        case 0x00401149ULL: return 0x0040114dULL;
        case 0x0040114dULL: return (m_state->debug.rankLoopCounter.value(rank, 0) >= 3) ? 0x00401178ULL : 0x0040114fULL;
        case 0x0040114fULL: return 0x00401152ULL;
        case 0x00401152ULL: return 0x00401155ULL;
        case 0x00401155ULL: return (rank == 0) ? 0x00401168ULL : 0x00401157ULL;
        case 0x00401157ULL: return 0x0040115fULL;
        case 0x0040115fULL: m_state->debug.rankLoopCounter[rank] = m_state->debug.rankLoopCounter.value(rank, 0) + 1; return 0x00401163ULL;
        case 0x00401163ULL: case 0x0040116eULL: return 0x00401149ULL;
        case 0x00401168ULL: return 0x0040116aULL;
        case 0x0040116aULL: m_state->debug.rankLoopCounter[rank] = m_state->debug.rankLoopCounter.value(rank, 0) + 1; return 0x0040116eULL;
        case 0x00401178ULL: return 0x0040117dULL;
        case 0x0040117dULL: return 0x00401182ULL;
        case 0x00401182ULL: case 0x00401183ULL: return 0x00401183ULL;
        default: return m_state->chrome.disassemblyView ? m_state->chrome.disassemblyView->nextInstructionAddress(pc) : (pc + 4);
    }
}

bool MainWindow::checkPluginDebugLaunchVeto(const QString& targetBinaryPath, int rankCount) {
    if (!m_state->debug.pluginManager || !m_state->debug.pluginManager->hostBridge()) return false;
    return m_state->debug.pluginManager->hostBridge()->autocmdDispatcher()->dispatchDebugLaunchPre(
        targetBinaryPath, static_cast<int32_t>(rankCount));
}

/** @brief Compiles the active C/C++/MPI target, syncs UI breakpoints, and launches a live parallel debug session. */
void MainWindow::startTargetWorkflow() {
    if (!m_state->debug.previewFixtureOnly) {
        const QPointer<MainWindow> self(this);
        syncCoordinatorWithConfig();
        const bool compiled = ensureTargetBinaryCompiled();
        if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
        if (!compiled || !m_state->debug.coordinator) { updateDebugToolbarState(); return; }
        const QString binPath = activeTargetBinaryPath();
        if (binPath.isEmpty() || !QFileInfo::exists(binPath)) { updateDebugToolbarState(); return; }
        const int rankCount = m_state->chrome.rankCountSpin ? std::clamp(m_state->chrome.rankCountSpin->value(), 1, 256)
                                              : (std::max)(1, gridlock::core::ConfigManager::instance().defaultRanks());
        if (checkPluginDebugLaunchVeto(binPath, rankCount)) {
            appendProgramOutput(-1, QStringLiteral("[Launch Vetoed] DebugLaunchPre plugin hook cancelled launch of '%1'").arg(binPath), false);
            flushProgramOutputBatch(); updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("LAUNCH VETOED"));
            updateDebugToolbarState(); return;
        }
        QString preflightErr;
        if (!m_state->debug.coordinator->validateLaunchEnvironment(rankCount, &preflightErr)) {
            appendProgramOutput(-1, QStringLiteral("[Launch Aborted] %1").arg(preflightErr), true);
            flushProgramOutputBatch();
            if (auto* po = findChild<QWidget*>(QStringLiteral("ProgramOutputDock"))) activateBottomTab(po);
            updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("LAUNCH FAILED")); updateDebugToolbarState(); return;
        }
        const QString mpiArgs = gridlock::core::ConfigManager::instance().mpiArgs();
        const int preserveRank = (m_state->chrome.serverRackView && m_state->chrome.serverRackView->selectedRank() >= 0)
                                     ? std::clamp(m_state->chrome.serverRackView->selectedRank(), 0, rankCount - 1) : 0;
        m_state->debug.coordinator->clearBreakpoints();
        const QString srcPath = activeTargetSourcePath();
        QSet<QString> syncedFiles;
        int activeUserBpCount = 0;
        const auto syncOpenView = [&](SourceCodeView* sv) {
            if (!sv) return;
            const QString viewPath = sv->currentFile().isEmpty() ? srcPath : QFileInfo(sv->currentFile()).absoluteFilePath();
            sv->highlightExecutionLine(-1);
            syncedFiles.insert(viewPath); syncedFiles.insert(QFileInfo(viewPath).canonicalFilePath());
            for (int bpLine : sv->breakpoints()) {
                int rf = sv->breakpointRankFilterForLine(bpLine);
                if (rf < 0 && sv->breakpointSuspendScope(bpLine).compare(QStringLiteral("Rank"), Qt::CaseInsensitive) == 0) rf = preserveRank;
                const auto bm = sv->breakpointInfoForLine(bpLine);
                if (bm.enabled) ++activeUserBpCount;
                if (bm.temporary) m_state->debug.coordinator->insertTemporaryBreakpoint(viewPath, bpLine, sv->breakpointCondition(bpLine), rf);
                else m_state->debug.coordinator->setBreakpoint(viewPath, bpLine, sv->breakpointCondition(bpLine), rf);
                m_state->debug.coordinator->configureBreakpointOptions(viewPath, bpLine, bm.ignoreCount, bm.logMessage);
                if (!bm.enabled) m_state->debug.coordinator->setBreakpointEnabled(viewPath, bpLine, false);
                if (!bm.commands.isEmpty()) m_state->debug.coordinator->setBreakpointCommands(viewPath, bpLine, bm.commands);
                if (const uint64_t a = sourceLineToAddress(bpLine); m_state->chrome.disassemblyView && a != 0ULL && !m_state->chrome.disassemblyView->isBookmarked(a)) m_state->chrome.disassemblyView->toggleBookmark(a);
            }
            bindSourceCodeViewSignals(sv);
        };
        wireTemporaryBreakpointHit();
        if (m_state->chrome.editorTabManager) { for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) syncOpenView(sv); }
        else syncOpenView(sourceCodeView());
        for (auto it = m_state->debug.persistentBreakpoints.constBegin(); it != m_state->debug.persistentBreakpoints.constEnd(); ++it) {
            const QFileInfo fi(it.key());
            const QString absKey = fi.absoluteFilePath();
            const QString canonKey = fi.canonicalFilePath().isEmpty() ? absKey : fi.canonicalFilePath();
            if (syncedFiles.contains(absKey) || syncedFiles.contains(canonKey) || !QFileInfo::exists(it.key())) continue;
            const auto metaMap = m_state->debug.breakpointRankMeta.contains(absKey) ? m_state->debug.breakpointRankMeta.value(absKey)
                                                                       : m_state->debug.breakpointRankMeta.value(canonKey);
            for (int bpLine : *it) {
                const auto bm = metaMap.value(bpLine);
                if (bm.enabled) ++activeUserBpCount;
                m_state->debug.coordinator->setBreakpoint(it.key(), bpLine, bm.condition, bm.rankFilter);
                m_state->debug.coordinator->configureBreakpointOptions(it.key(), bpLine, bm.ignoreCount, bm.logMessage);
                if (!bm.enabled) m_state->debug.coordinator->setBreakpointEnabled(it.key(), bpLine, false);
            }
        }
        gridlock::core::BreakpointManager::instance().syncToCoordinator(m_state->debug.coordinator);
        syncRegisteredEventPointsToCoordinator();
        for (const auto& symBp : gridlock::core::BreakpointManager::instance().symbolicBreakpoints()) {
            if (symBp.enabled) ++activeUserBpCount;
        }
        if (m_state->debug.stopAtMainOnLaunch && (!m_state->debug.sessionRestoredEmptyBps || m_state->debug.stopAtMainExplicit) && (activeUserBpCount == 0 || m_state->debug.stopAtMainExplicit)) {
            QString mainFile = QFileInfo(srcPath).isFile()
                                   ? QFileInfo(srcPath).absoluteFilePath()
                                   : (sourceCodeView() && QFileInfo(sourceCodeView()->currentFile()).isFile() ? QFileInfo(sourceCodeView()->currentFile()).absoluteFilePath() : QString());
            if (mainFile.isEmpty() && m_state->chrome.targetSelector) {
                for (int i = 0; i < m_state->chrome.targetSelector->count(); ++i) {
                    const QString d = resolveWorkspacePath(m_state->chrome.targetSelector->itemData(i).toString());
                    if (QFileInfo(d).isFile() && (d.endsWith(QStringLiteral(".cpp")) || d.endsWith(QStringLiteral(".c")))) { mainFile = d; break; }
                }
            }
            int mainLine = 0;
            if (!mainFile.isEmpty()) {
                QFile mf(mainFile);
                if (mf.open(QIODevice::ReadOnly)) {
                    static const QRegularExpression mainRe(QStringLiteral("^\\s*(?:int|void|auto)\\s+main\\s*\\("));
                    for (int ln = 1; !mf.atEnd(); ++ln) if (mainRe.match(QString::fromUtf8(mf.readLine())).hasMatch()) { mainLine = ln; break; }
                }
                if (mainLine <= 0 && !m_state->debug.dwarfLineToAddress.empty()) mainLine = m_state->debug.dwarfLineToAddress.begin()->first;
            }
            if (!mainFile.isEmpty() && mainLine > 0) m_state->debug.coordinator->insertTemporaryBreakpoint(mainFile, mainLine);
            else m_state->debug.coordinator->insertRegexBreakpoint(QStringLiteral("^main$"));
        }

        m_state->debug.latestStates.clear(); m_state->debug.rankLoopCounter.clear(); m_state->debug.focusedRank = preserveRank;
        if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setDeadlockCycleRanks({});
        if (m_state->chrome.gdbConsoleWidget) m_state->chrome.gdbConsoleWidget->resetRanks(rankCount);
        if (m_state->chrome.differentialGrid) m_state->chrome.differentialGrid->resetWatchValues(rankCount);
        if (m_state->chrome.variablesDockWidget) m_state->chrome.variablesDockWidget->clear();
        QList<RankState> initialRanks; initialRanks.reserve(rankCount);
        for (int r = 0; r < rankCount; ++r) {
            RankState st; st.rankId = r; st.currentState = gridlock::RankExecutionState::Running; m_state->debug.latestStates[r] = st; initialRanks.append(st);
            if (m_state->chrome.mpiDiagnosticsWidget) m_state->chrome.mpiDiagnosticsWidget->updateRankStateRow(r, QStringLiteral("RUNNING"), QStringLiteral("main"), QStringLiteral("ALL RANKS"), 0ULL, rankCount);
        }
        if (m_state->chrome.serverRackView) { m_state->chrome.serverRackView->updateRanks(initialRanks); m_state->chrome.serverRackView->selectRank(preserveRank); }
        m_state->debug.debugSessionActive = true; m_state->debug.remoteAttachSession = false;
        if (m_state->zen.workspacePerspective == WorkspacePerspective::Source) setWorkspacePerspective(WorkspacePerspective::Debug);
        updateDebugToolbarState(); syncRankCountChrome(rankCount); updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("RUNNING"));
        const auto projCfg = gridlock::core::ConfigManager::instance().loadProjectSettings();
        const QString tArgs = !projCfg.targetArguments.isEmpty() ? projCfg.targetArguments : QString::fromStdString(projCfg.programArguments);
        const QString tWd = QString::fromStdString(projCfg.workingDirectory).trimmed().isEmpty() ? m_state->debug.activeWorkspaceDir : QString::fromStdString(projCfg.workingDirectory).trimmed();
        m_state->debug.coordinator->setTargetExecutionContext(tArgs, tWd);
        m_state->debug.coordinator->launchParallelSession(binPath, rankCount, projCfg.mpiArgs.isEmpty() ? mpiArgs : projCfg.mpiArgs);
        recordRecentWorkspace(!m_state->debug.activeWorkspaceDir.isEmpty() ? m_state->debug.activeWorkspaceDir : binPath);
        syncProgramOutputForLaunch(rankCount);
        if (m_state->chrome.bottomTabs && m_state->chrome.bottomTabs->currentWidget() == m_state->chrome.buildDiagnosticsDock) {
            if (auto* po = findChild<QWidget*>(QStringLiteral("ProgramOutputDock"))) activateBottomTab(po);
        }
        if (m_state->chrome.differentialGrid) {
            if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_state->debug.coordinator)) {
                for (const auto& w : m_state->chrome.differentialGrid->getWatchExpressions()) gdbCoord->registerWatchVariable(QString::fromStdString(w));
            }
        }
        return;
    }

    m_state->debug.debugSessionActive = true;
    if (m_state->zen.workspacePerspective == WorkspacePerspective::Source) setWorkspacePerspective(WorkspacePerspective::Debug);
    updateDebugToolbarState(); rebuildDynamicSourceLineMap();
    if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setDeadlockCycleRanks({});
    const int rankCount = m_state->chrome.rankCountSpin ? std::clamp(m_state->chrome.rankCountSpin->value(), 1, 64) : 8;
    uint64_t stopAddr = 0x00401120ULL;
    QSet<uint64_t> bpAddrs;
    if (SourceCodeView* srcView = sourceCodeView()) {
        for (int bpLine : srcView->breakpoints()) if (const uint64_t a = sourceLineToAddress(bpLine); a != 0ULL) bpAddrs.insert(a);
    }
    if (!bpAddrs.isEmpty() && !bpAddrs.contains(stopAddr)) {
        for (uint64_t cur = stopAddr, step = 0; step < 64; ++step) {
            const uint64_t next = advanceRankProgramCounter(0, cur);
            if (next == cur || next == 0ULL || (next < cur && next != 0x00401149ULL)) break;
            cur = next;
            if (bpAddrs.contains(cur)) { stopAddr = cur; break; }
        }
    }
    const QString stopHex = QStringLiteral("0x%1").arg(stopAddr, 8, 16, QChar('0'));
    const int stopLine = addressToSourceLine(stopAddr);
    const int rawPreserve = (m_state->chrome.serverRackView && m_state->chrome.serverRackView->selectedRank() >= 0) ? m_state->chrome.serverRackView->selectedRank() : 0;
    const int preserveRank = std::clamp(rawPreserve, 0, (std::max)(0, rankCount - 1));
    m_state->debug.latestStates.clear(); m_state->debug.rankLoopCounter.clear(); QList<RankState> rankList;
    for (int r = 0; r < rankCount; ++r) {
        RankState st; st.rankId = r; st.currentState = (r == preserveRank) ? gridlock::RankExecutionState::Stopped : gridlock::RankExecutionState::Running;
        st.registers[16] = stopHex; st.currentFunction = QStringLiteral("main"); st.currentLine = stopLine; m_state->debug.latestStates[r] = st; rankList.append(st);
    }
    m_state->debug.focusedRank = preserveRank;
    if (m_state->chrome.serverRackView) { m_state->chrome.serverRackView->updateRanks(rankList); m_state->chrome.serverRackView->selectRank(preserveRank); }
    applyPreviewStopState(preserveRank, stopAddr, QStringLiteral("PAUSED (BREAKPOINT)"));
}

/** @brief Executes a single machine instruction on the active MPI rank via `IBackendCoordinator::stepInstruction`. */
bool MainWindow::stepInstructionWorkflow() {
    if (!m_state->debug.previewFixtureOnly) {
        if (!m_state->debug.debugSessionActive || !m_state->debug.coordinator) return false;
        const int activeRank = activeSteppingRank(); m_state->debug.focusedRank = activeRank;
        m_state->debug.singleRankStepInFlight = true;
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("STEPPING"));
        m_state->debug.coordinator->stepInstruction(activeRank + 1);
        return true;
    }
    if (!m_state->chrome.disassemblyView) return false;
    m_state->debug.debugSessionActive = true; updateDebugToolbarState();
    const int activeRank = activeSteppingRank(); m_state->debug.focusedRank = activeRank;
    const uint64_t nextPc = advanceRankProgramCounter(activeRank, (m_state->chrome.disassemblyView->currentAddress() != 0ULL) ? m_state->chrome.disassemblyView->currentAddress() : 0x00401120ULL);
    const QString nextPcHex = QStringLiteral("0x%1").arg(nextPc, 8, 16, QChar('0'));
    RankState& st = m_state->debug.latestStates[activeRank];
    st.rankId = activeRank; st.currentState = gridlock::RankExecutionState::Stopped; st.registers[16] = nextPcHex; st.currentLine = addressToSourceLine(nextPc);
    if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->updateRankState(activeRank, st);
    applyPreviewStopState(activeRank, nextPc, QStringLiteral("PAUSED (STEP)"));
    if (m_state->chrome.registerView) m_state->chrome.registerView->updateRegisters({{QStringLiteral("rip"), nextPcHex}, {QStringLiteral("rax"), QStringLiteral("0x%1").arg(m_state->debug.rankLoopCounter.value(activeRank, 0), 16, 16, QChar('0'))}});
    return true;
}

/** @brief Resumes live execution on `IBackendCoordinator` until the next breakpoint, signal, or exit. */
bool MainWindow::continueExecutionWorkflow() {
    if (!m_state->debug.previewFixtureOnly) {
        if (!m_state->debug.debugSessionActive || !m_state->debug.coordinator) return false;
        m_state->debug.singleRankStepInFlight = false;
        m_state->debug.focusedRank = activeSteppingRank();
        QString guardMsg;
        if (!isAllRanksExecutionScope() && m_state->debug.collectiveAnalyzer &&
            m_state->debug.collectiveAnalyzer->shouldGuardSingleRankContinue(m_state->debug.focusedRank, false, &guardMsg)) {
            QMessageBox box(QMessageBox::Warning, tr("MPI Collective Resume Guard"), guardMsg, QMessageBox::NoButton, this);
            auto* contAllBtn = box.addButton(tr("Continue All Ranks in Communicator"), QMessageBox::AcceptRole);
            box.addButton(tr("Continue Rank %1 Only").arg(m_state->debug.focusedRank), QMessageBox::DestructiveRole);
            auto* cancelBtn = box.addButton(QMessageBox::Cancel);
            box.exec();
            if (box.clickedButton() == cancelBtn) return false;
            if (box.clickedButton() == contAllBtn) setExecutionScopeAllRanks(true);
        }
        if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->clearAllExecutionLines();
        else if (SourceCodeView* srcView = sourceCodeView()) srcView->highlightExecutionLine(-1);
        const auto kind = activeExecutionSubGroupKind();
        if (kind == gridlock::core::hpc::RankSubGroupKind::AllRanks || kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
            const bool focusedOnly = (kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank);
            for (auto& [rk, st] : m_state->debug.latestStates) {
                if (focusedOnly && rk != m_state->debug.focusedRank) continue;
                if (st.isStopped()) {
                    st.setExecutionState(gridlock::RankExecutionState::Running);
                    st.registers.remove(16); st.currentFunction.clear(); st.currentFile.clear(); st.currentLine = 0; st.userAnchorAddress = 0ULL;
                    if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->updateRankState(rk, st);
                    if (m_state->chrome.variablesDockWidget && m_state->chrome.variablesDockWidget->currentRankId() == rk) m_state->chrome.variablesDockWidget->clearForRunningRank(rk);
                }
            }
            updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("RUNNING"));
            if (focusedOnly) m_state->debug.coordinator->continueRank(m_state->debug.focusedRank);
            else m_state->debug.coordinator->continueExecution(-1);
            return true;
        }
        const QSet<int> targets = activeExecutionSubGroupRanks();
        if (targets.isEmpty()) return false;
        for (int rk : targets) {
            if (auto it = m_state->debug.latestStates.find(rk); it != m_state->debug.latestStates.end() && it->second.isStopped()) {
                it->second.setExecutionState(gridlock::RankExecutionState::Running);
                it->second.registers.remove(16); it->second.currentFunction.clear(); it->second.currentFile.clear(); it->second.currentLine = 0; it->second.userAnchorAddress = 0ULL;
                if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->updateRankState(rk, it->second);
                if (m_state->chrome.variablesDockWidget && m_state->chrome.variablesDockWidget->currentRankId() == rk) m_state->chrome.variablesDockWidget->clearForRunningRank(rk);
            }
        }
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("RUNNING GROUP (%1)").arg(targets.size()));
        for (int rk : targets) m_state->debug.coordinator->continueRank(rk);
        return true;
    }
    if (!m_state->chrome.disassemblyView) return false;
    m_state->debug.debugSessionActive = true; updateDebugToolbarState();
    QSet<uint64_t> bpAddrs;
    if (SourceCodeView* srcView = sourceCodeView()) {
        for (int bpLine : srcView->breakpoints()) if (const uint64_t a = sourceLineToAddress(bpLine); a != 0ULL) bpAddrs.insert(a);
    }
    const int activeRank = activeSteppingRank(); m_state->debug.focusedRank = activeRank;
    uint64_t cur = (m_state->chrome.disassemblyView->currentAddress() != 0ULL) ? m_state->chrome.disassemblyView->currentAddress() : 0x00401120ULL;
    for (int step = 0; step < 64; ++step) {
        const uint64_t next = advanceRankProgramCounter(activeRank, cur);
        if (next == cur || next == 0ULL || (next < cur && next != 0x00401149ULL)) break;
        cur = next;
        if (bpAddrs.contains(cur) || cur == 0x00401183ULL) break;
    }
    RankState& st = m_state->debug.latestStates[activeRank];
    st.rankId = activeRank; st.currentState = gridlock::RankExecutionState::Stopped;
    st.registers[16] = QStringLiteral("0x%1").arg(cur, 8, 16, QChar('0')); st.currentLine = addressToSourceLine(cur);
    if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->updateRankState(activeRank, st);
    applyPreviewStopState(activeRank, cur, QStringLiteral("PAUSED (BREAKPOINT)"));
    return true;
}

/** @brief Terminates the active debugging session, reaps child ranks, and restores static ELF inspection. */
void MainWindow::stopTargetWorkflow() {
    stopNonDebugRunProcess();
    m_state->debug.debugSessionActive = false; m_state->debug.remoteAttachSession = false; m_state->debug.rankLoopCounter.clear();
    if (!m_state->debug.attachingSlurmJob && m_state->debug.hpcBackend) {
        if (auto* slurm = dynamic_cast<gridlock::core::LocalSlurmBackend*>(m_state->debug.hpcBackend); slurm && slurm->isJobActive()) {
            if (m_state->debug.coordinator) m_state->debug.coordinator->setProperty("gl_terminate_remote_gdbserver", true);
            slurm->cancelActiveJob();
        }
    }
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing) {
        if (m_state->chrome.runAction) m_state->chrome.runAction->setChecked(false);
        if (m_state->debug.coordinator) m_state->debug.coordinator->terminateSession();
        return;
    }
    updateDebugToolbarState();
    if (m_state->debug.coordinator) m_state->debug.coordinator->terminateSession();
    for (auto& [rankId, st] : m_state->debug.latestStates) {
        st.currentState = gridlock::RankExecutionState::Idle; st.registers[16] = QStringLiteral("—");
        if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->updateRankState(rankId, st);
    }
    syncRankCountChrome();
    if (m_state->chrome.disassemblyView) { m_state->chrome.disassemblyView->setDeadlockCycleRanks({}); m_state->chrome.disassemblyView->setActiveSteppingRank(-1, 0ULL); }
    if (m_state->chrome.editorTabManager) { m_state->chrome.editorTabManager->clearAllExecutionLines(); m_state->chrome.editorTabManager->clearInlineVariableValues(); }
    else if (SourceCodeView* srcView = sourceCodeView()) srcView->highlightExecutionLine(-1);
    clearAllInspectionDocks(m_state->chrome.variablesDockWidget, m_state->chrome.registerView, m_state->chrome.callStackDockWidget, m_state->chrome.mpiDiagnosticsWidget, networkLog(), m_state->chrome.memView, m_state->chrome.differentialGrid);
    m_state->debug.cachedStackFrames.clear(); m_state->debug.cachedThreads.clear(); m_state->debug.selectedFrameLevel.clear();
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("IDLE"));
    refreshStatusBarMemoryTelemetry();
    if (!m_state->debug.previewFixtureOnly && !m_state->debug.loadedBinaryPath.isEmpty() && QFileInfo::exists(m_state->debug.loadedBinaryPath)) loadBinaryTarget(m_state->debug.loadedBinaryPath);
}

/** @brief Maps a 1-based source line index to virtual instruction address using DWARF or dynamic mapping. */
uint64_t MainWindow::sourceLineToAddress(int lineOneBased) const {
    if (m_state->debug.dynamicLineToAddress.empty()) const_cast<MainWindow*>(this)->rebuildDynamicSourceLineMap();
    if (const auto it = m_state->debug.dynamicLineToAddress.find(lineOneBased); it != m_state->debug.dynamicLineToAddress.end()) return it->second;
    if (m_state->debug.useRealBinaryTarget && !m_state->debug.dynamicLineToAddress.empty()) {
        auto it = m_state->debug.dynamicLineToAddress.lower_bound(lineOneBased);
        return (it != m_state->debug.dynamicLineToAddress.end()) ? it->second : (--it)->second;
    }
    auto it = m_state->debug.dynamicLineToAddress.upper_bound(lineOneBased);
    return (it != m_state->debug.dynamicLineToAddress.begin()) ? (--it)->second : 0x00401120ULL;
}

/** @brief Maps a virtual instruction address to 1-based source line using DWARF or dynamic mapping. */
int MainWindow::addressToSourceLine(uint64_t address) const {
    if (m_state->debug.dynamicAddressToLine.empty()) const_cast<MainWindow*>(this)->rebuildDynamicSourceLineMap();
    if (const auto it = m_state->debug.dynamicAddressToLine.find(address); it != m_state->debug.dynamicAddressToLine.end()) return it->second;
    auto it = m_state->debug.dynamicAddressToLine.upper_bound(address);
    if (it != m_state->debug.dynamicAddressToLine.begin()) return (--it)->second;
    return !m_state->debug.dynamicAddressToLine.empty() ? m_state->debug.dynamicAddressToLine.begin()->second : 12;
}

bool MainWindow::onSubmitSlurmJob(const QString& explicitBinaryPath) {
    if (m_state->debug.debugSessionActive || m_state->debug.remoteAttachSession) stopTargetWorkflow();
    auto& cfg = gridlock::core::ConfigManager::instance();
    static const QSet<QString> kCxxExts = {
        QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"),
        QStringLiteral("cxx"), QStringLiteral("c++"), QStringLiteral("cp")};
    static const QSet<QString> kNonBinExts = {
        QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"), QStringLiteral("cxx"),
        QStringLiteral("c++"), QStringLiteral("cp"), QStringLiteral("csv"), QStringLiteral("tsv"),
        QStringLiteral("txt"), QStringLiteral("md"), QStringLiteral("json"), QStringLiteral("toml"),
        QStringLiteral("xml"), QStringLiteral("log"), QStringLiteral("h"), QStringLiteral("hpp"),
        QStringLiteral("hh"), QStringLiteral("hxx"), QStringLiteral("sbatch"),
        QStringLiteral("slurm"), QStringLiteral("sh")};
    const auto isUsableBinary = [&](const QString& path) {
        if (path.trimmed().isEmpty()) return false;
        const QFileInfo fi(path);
        return !kNonBinExts.contains(fi.suffix().toLower()) && fi.exists() && fi.isFile() && fi.isExecutable();
    };

    QString binPath = explicitBinaryPath.trimmed();
    if (binPath.isEmpty()) {
        const QString srcPath = activeTargetSourcePath();
        if (!srcPath.isEmpty() && kCxxExts.contains(QFileInfo(srcPath).suffix().toLower())) {
            if (!ensureTargetBinaryCompiled()) return false;
        }
        binPath = activeTargetBinaryPath();
        if (!isUsableBinary(binPath) && isUsableBinary(m_state->debug.loadedBinaryPath)) binPath = m_state->debug.loadedBinaryPath;
        if (!isUsableBinary(binPath)) {
            const QString projBin = resolveWorkspacePath(QString::fromStdString(cfg.loadProjectSettings().targetBinary));
            if (isUsableBinary(projBin)) binPath = projBin;
        }
        if (!isUsableBinary(binPath) && (!qApp || !qApp->property("gridlock_non_interactive_slurm").toBool())) {
            binPath = QFileDialog::getOpenFileName(
                this, tr("Select Compiled Target Executable for Slurm Job"),
                m_state->debug.activeWorkspaceDir.isEmpty() ? QDir::currentPath() : m_state->debug.activeWorkspaceDir,
                tr("Executables (*);;All Files (*)"), nullptr, QFileDialog::DontUseNativeDialog);
        }
    } else {
        binPath = QFileInfo(binPath).absoluteFilePath();
    }

    selectBottomToolGroup(QStringLiteral("Docs"));
    if (SpackManager* hpcDock = m_state->lazyRegistry->ensureHpcConsoleWidget(); hpcDock && m_state->chrome.bottomTabs) {
        m_state->chrome.bottomTabs->setCurrentWidget(hpcDock);
        if (auto* hpcCon = dynamic_cast<HpcConsoleWidget*>(hpcDock)) hpcCon->setViewMode(QStringLiteral("Raw"));
    }

    if (!isUsableBinary(binPath)) {
        const QString err = QStringLiteral("No compiled target executable is selected for Slurm submission.");
        if (m_state->chrome.spackManager) m_state->chrome.spackManager->appendMessage(err, true);
        appendProgramOutput(-1, QStringLiteral("[Slurm] %1").arg(err), true);
        flushProgramOutputBatch();
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("SLURM ABORTED"));
        return false;
    }

    const QFileInfo binInfo(binPath);
    const QString absBin = binInfo.absoluteFilePath();
    const auto ps = cfg.loadProjectSettings();
    const QString targetArgs = cfg.programArgs(absBin).trimmed();
    QString workDir = QString::fromStdString(ps.workingDirectory).trimmed();
    if (workDir.isEmpty()) workDir = m_state->debug.activeWorkspaceDir.trimmed();
    if (workDir.isEmpty()) workDir = binInfo.absolutePath();

    const auto slurmCfg = cfg.slurmSettings();
    if (auto* slurmBackend = dynamic_cast<gridlock::core::LocalSlurmBackend*>(m_state->debug.hpcBackend)) {
        slurmBackend->submitDebugJob(slurmCfg.scriptTemplate, absBin, targetArgs, workDir);
        updateDebugToolbarState();
        return true;
    }
    if (m_state->debug.hpcBackend) {
        const QString rendered = HpcIntegrationSettingsPage::substituteTargetBinary(
            slurmCfg.scriptTemplate, absBin, targetArgs);
        m_state->debug.hpcBackend->submitSlurmJob(rendered);
        return true;
    }
    return false;
}

void MainWindow::persistBreakpointMetadataToConfig(const QString& targetBinary) const {
    if (m_state->debug.restoringEventPoints) return;
    QList<gridlock::core::BreakpointConfig> configs;
    QSet<QString> seenKeys;
    for (auto fit = m_state->debug.persistentBreakpoints.constBegin(); fit != m_state->debug.persistentBreakpoints.constEnd(); ++fit) {
        const QFileInfo fi(fit.key());
        const QString absPath = fi.absoluteFilePath();
        const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
        const auto metaMap = m_state->debug.breakpointRankMeta.contains(absPath) ? m_state->debug.breakpointRankMeta.value(absPath)
                                                                    : m_state->debug.breakpointRankMeta.value(canonPath);
        for (int line : *fit) {
            const QString dedupKey = QStringLiteral("%1:%2").arg(canonPath).arg(line);
            if (seenKeys.contains(dedupKey)) continue;
            seenKeys.insert(dedupKey);
            const auto m = metaMap.value(line);
            const bool isLog = !m.logMessage.trimmed().isEmpty();
            configs.append({absPath, line, m.rankFilter, m.condition, m.ignoreCount, m.logMessage, m.enabled, QString(), true, isLog, m.logMessage, isLog});
        }
    }
    for (const auto& symBp : gridlock::core::BreakpointManager::instance().symbolicBreakpoints()) {
        if (!symBp.symbol.trimmed().isEmpty()) configs.append(symBp);
    }
    gridlock::core::ConfigManager::instance().saveBreakpointConfigs(configs, targetBinary);
    savePersistedTimepoints(targetBinary);
}

void MainWindow::loadBreakpointMetadataFromConfig(const QString& targetBinary) {
    QScopedValueRollback<bool> restoreGuard(m_state->debug.restoringEventPoints, true);
    m_state->debug.persistentBreakpoints.clear();
    m_state->debug.breakpointRankMeta.clear();
    gridlock::core::BreakpointManager::instance().loadFromConfig(targetBinary);
    loadPersistedTimepoints(targetBinary);
    QSettings prefs(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    if (prefs.value(QStringLiteral("behavior/restore_breakpoints"), QStringLiteral("Always"))
            .toString()
            .compare(QStringLiteral("Never"), Qt::CaseInsensitive) == 0) {
        refreshBreakpointsDock();
        return;
    }
    auto& cfg = gridlock::core::ConfigManager::instance();
    m_state->debug.persistentBreakpoints = cfg.breakpoints(targetBinary);
    for (const auto& bc : cfg.breakpointConfigs(targetBinary)) {
        if (bc.file.isEmpty() || bc.line <= 0) continue;
        const QFileInfo fi(bc.file);
        const QString absPath = fi.absoluteFilePath();
        const QString canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
        m_state->debug.persistentBreakpoints[absPath].insert(bc.line);
        const BreakpointRankMeta meta{bc.condition, bc.logMessage, bc.rankFilter, bc.ignoreCount, bc.enabled};
        m_state->debug.breakpointRankMeta[absPath][bc.line] = meta;
        if (canonPath != absPath) m_state->debug.breakpointRankMeta[canonPath][bc.line] = meta;
    }
    if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) {
            if (!sv || sv->currentFile().isEmpty()) continue;
            const QFileInfo sfi(sv->currentFile());
            const QString absPath = sfi.absoluteFilePath();
            const QString canonPath = sfi.canonicalFilePath().isEmpty() ? absPath : sfi.canonicalFilePath();
            const QSet<int> lineBps = m_state->debug.persistentBreakpoints.contains(absPath)
                                          ? m_state->debug.persistentBreakpoints.value(absPath)
                                          : m_state->debug.persistentBreakpoints.value(canonPath);
            const auto& stored = m_state->debug.breakpointRankMeta.contains(canonPath)
                                     ? m_state->debug.breakpointRankMeta[canonPath]
                                     : m_state->debug.breakpointRankMeta.value(absPath);
            if (!stored.isEmpty() || !lineBps.isEmpty()) {
                QHash<int, SourceCodeView::BreakpointVisualInfo> mergedMeta;
                for (int ln : lineBps) {
                    if (ln > 0) mergedMeta.insert(ln, SourceCodeView::BreakpointVisualInfo{-1, QString(), 0, QString(), true});
                }
                for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
                    mergedMeta.insert(it.key(), SourceCodeView::BreakpointVisualInfo{
                                                    it.value().rankFilter, it.value().condition,
                                                    it.value().ignoreCount, it.value().logMessage,
                                                    it.value().enabled});
                }
                sv->syncBreakpointMetadata(mergedMeta);
            }
        }
    }
    refreshBreakpointsDock();
}

}  // namespace gridlock::ui
