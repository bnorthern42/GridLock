/**
 * @file MainWindowInspection.cpp
 * @brief Cross-view inspection pivots, expression completion, live MemView handlers, and tool dialogs.
 *
 * Implements expression evaluation routing, CallStack/Variables/Console/Watchpoint/MemView
 * coordinator signal wiring, Pointer Graph / Array Plotter expression completer collection,
 * and modeless scientific/inspection dialog launchers.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/hpc/memory/NativeMemoryReader.hpp"
#include "../../core/models/VariableTreeModel.hpp"
#include "../EditorTabManager.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../dialogs/plotter/ArrayPlotDialog.hpp"
#include "../dialogs/debugger/CheckpointDialog.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/debugger/SignalCatchpointDialog.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"
#include "../views/threads/OsThreadsView.hpp"
#include "../widgets/CaliperReportWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../../core/hpc/system/CaliperEnv.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include <QFileDialog>
#include <QGuiApplication>
#include <QStatusBar>
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"

#include <algorithm>
#include <cstring>
#include <functional>

#include <QAbstractProxyModel>
#include <QAction>
#include <QComboBox>
#include <QDockWidget>
#include <QEventLoop>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QTreeView>

namespace gridlock::ui {

/** @brief Evaluates @p expr on the target chosen in `#evaluatorRankCombo` (broadcasting across ranks when `All Ranks`). */
void MainWindow::evaluateExpressionFromWidget(const QString& expr) {
    const QString trimmed = expr.trimmed();
    if (!m_state->debug.coordinator || trimmed.isEmpty()) return;
    const int target = m_state->chrome.expressionEvaluatorWidget ? m_state->chrome.expressionEvaluatorWidget->selectedTargetRank() : m_state->debug.focusedRank;
    if (target >= 0) { m_state->debug.coordinator->evaluateExpression(target, trimmed); return; }
    const int count = (std::max)(1, m_state->debug.coordinator->processCount());
    QVector<int> ranks;
    ranks.reserve(count);
    for (int r = 0; r < count; ++r) {
        const auto it = m_state->debug.latestStates.find(r);
        if (it == m_state->debug.latestStates.end() ||
            (!it->second.isRunning() && !it->second.isExited())) {
            ranks.append(r);
        }
    }
    if (ranks.isEmpty()) for (int r = 0; r < count; ++r) ranks.append(r);
    if (m_state->chrome.expressionEvaluatorWidget) m_state->chrome.expressionEvaluatorWidget->beginMultiRankEvaluation(trimmed, ranks);
    for (int r : ranks) m_state->debug.coordinator->evaluateExpression(r, trimmed);
}

/** @brief Connects `CallStackDockWidget`, inline variable previews, and `m_coordinator` stack/thread signals. */
void MainWindow::bindCallStackCoordinatorRoutes() {
    if (m_state->chrome.variablesDockWidget && !m_state->chrome.variablesDockWidget->property("gl_inline_var_bound").toBool()) {
        auto* tree = m_state->chrome.variablesDockWidget->findChild<QTreeView*>();
        if (auto* proxy = tree ? qobject_cast<QAbstractProxyModel*>(tree->model()) : nullptr) {
            m_state->chrome.variablesDockWidget->setProperty("gl_inline_var_bound", true);
            QPointer<EditorTabManager> etmPtr(m_state->chrome.editorTabManager);
            auto* evalTimer = new QTimer(m_state->chrome.variablesDockWidget);
            evalTimer->setSingleShot(true);
            evalTimer->setInterval(120);
            auto syncVars = [this, proxy, etmPtr, evalTimer]() {
                if (!m_state->chrome.variablesDockWidget || m_state->chrome.variablesDockWidget->focusedRank() != m_state->debug.focusedRank) return;
                QAbstractItemModel* src = proxy ? proxy->sourceModel() : nullptr;
                if (!src || !etmPtr) return;
                QHash<QString, QString> varMap;
                std::function<void(const QModelIndex&, const QString&)> collect = [&](const QModelIndex& p, const QString& pfx) {
                    for (int r = 0; r < src->rowCount(p); ++r) {
                        const QModelIndex idx = src->index(r, 0, p);
                        const QString n = src->data(idx).toString().trimmed();
                        const QString v = src->data(src->index(r, 1, p)).toString().trimmed();
                        const QString full = pfx.isEmpty() ? n : (pfx + QLatin1Char('.') + n);
                        if (!full.isEmpty() && !v.isEmpty()) varMap.insert(full, v);
                        if (src->rowCount(idx) > 0) collect(idx, full);
                    }
                };
                collect(QModelIndex(), QString());
                etmPtr->setInlineVariableValues(varMap);
                evalTimer->start();
            };
            connect(evalTimer, &QTimer::timeout, this, [this, proxy, etmPtr]() {
                if (!m_state->chrome.variablesDockWidget || m_state->chrome.variablesDockWidget->focusedRank() != m_state->debug.focusedRank) return;
                QAbstractItemModel* src = proxy ? proxy->sourceModel() : nullptr;
                auto* sv = etmPtr ? etmPtr->currentSourceCodeView() : nullptr;
                if (!src || !sv || !m_state->debug.coordinator || sv->executionLine() <= 0 || src->rowCount() == 0) return;
                QSet<QString> roots, q;
                for (int r = 0; r < src->rowCount(); ++r) roots.insert(src->data(src->index(r, 0)).toString().trimmed());
                static const QRegularExpression kChainRe(QStringLiteral("\\b([A-Za-z_][A-Za-z0-9_]*(?:(?:\\.|->)[A-Za-z_][A-Za-z0-9_]*)+)\\b"));
                static const QRegularExpression kChainSepRe(QStringLiteral("\\.|->"));
                int sent = 0;
                for (int ln = (std::max)(1, sv->executionLine() - 15); ln <= sv->executionLine() + 15 && sent < 12; ++ln) {
                    for (auto it = kChainRe.globalMatch(sv->lineText(ln)); it.hasNext() && sent < 12;) {
                        const QString ex = it.next().captured(1);
                        const QString root = ex.section(kChainSepRe, 0, 0);
                        if (!q.contains(ex) && roots.contains(root)) {
                            q.insert(ex);
                            ++sent;
                            m_state->debug.coordinator->evaluateExpression(m_state->debug.focusedRank, ex);
                        }
                    }
                }
            });
            connect(proxy, &QAbstractItemModel::modelReset, this, syncVars);
            connect(proxy, &QAbstractItemModel::rowsInserted, this, [syncVars](const QModelIndex&, int, int) { syncVars(); });
        }
    }
    if (m_state->chrome.registerView && !m_state->chrome.registerView->property("gl_reg_edit_bound").toBool()) {
        m_state->chrome.registerView->setProperty("gl_reg_edit_bound", true);
        m_state->chrome.registerView->setFocusedRank(m_state->debug.focusedRank);
        connect(m_state->chrome.registerView, &RegisterView::registerEditRequested, this, [this](int rankId, const QString& regName, const QString& newVal) {
            if (m_state->debug.coordinator) m_state->debug.coordinator->writeRegisterValue(rankId >= 0 ? rankId : m_state->debug.focusedRank, regName, newVal);
        });
    }
    if (m_state->debug.coordinator && !m_state->debug.coordinator->property("gl_inline_eval_bound").toBool()) {
        m_state->debug.coordinator->setProperty("gl_inline_eval_bound", true);
        QPointer<EditorTabManager> etmPtr(m_state->chrome.editorTabManager);
        connect(m_state->debug.coordinator, &IBackendCoordinator::expressionEvaluated, this, [this, etmPtr](int rank, const QString& expr, const QString& val) {
            if (rank == m_state->debug.focusedRank && etmPtr && (expr.contains(QLatin1Char('.')) || expr.contains(QStringLiteral("->"))) && !val.startsWith(QStringLiteral("Error:"))) {
                etmPtr->mergeInlineVariableValue(expr, val);
            }
        });
    }
    if (m_state->dialogs.pointerGraphDialog) { m_state->dialogs.pointerGraphDialog->setCoordinator(m_state->debug.coordinator); m_state->dialogs.pointerGraphDialog->setFocusedRank(m_state->debug.focusedRank); }
    if (m_state->chrome.callStackDockWidget && !m_state->chrome.callStackDockWidget->property("gl_callstack_bound").toBool()) {
        m_state->chrome.callStackDockWidget->setProperty("gl_callstack_bound", true);
        connect(m_state->chrome.callStackDockWidget, &CallStackDockWidget::threadSelected, this, [this](int threadId) {
            m_state->debug.selectedFrameLevel[m_state->debug.focusedRank] = 0;
            const auto stIt = m_state->debug.latestStates.find(m_state->debug.focusedRank);
            if (m_state->debug.coordinator && stIt != m_state->debug.latestStates.end() && stIt->second.isStopped()) {
                m_state->debug.coordinator->selectStackFrame(m_state->debug.focusedRank, threadId, 0);
            }
        });
        connect(m_state->chrome.callStackDockWidget, &CallStackDockWidget::frameActivated, this,
                [this](int threadId, int frameLevel, const QString& file, int line, quint64 address) {
                    m_state->debug.selectedFrameLevel[m_state->debug.focusedRank] = frameLevel;
                    if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) {
                        SourceCodeView* view = m_state->chrome.editorTabManager ? m_state->chrome.editorTabManager->openFile(file) : getSourceCodeView();
                        if (view) { view->highlightCurrentLine(line); view->highlightExecutionLine(line); }
                        if (m_state->chrome.editorTabManager) {
                            for (SourceCodeView* sv : m_state->chrome.editorTabManager->viewsForFile(file)) {
                                if (sv && sv != view) sv->setExecutionLineOnly(line);
                            }
                        }
                    }
                    if (m_state->chrome.disassemblyView && address != 0ULL) { m_state->chrome.disassemblyView->setCurrentAddress(address); m_state->chrome.disassemblyView->setActiveSteppingRank(m_state->debug.focusedRank, address); }
                    const auto stIt = m_state->debug.latestStates.find(m_state->debug.focusedRank);
                    if (m_state->debug.coordinator && stIt != m_state->debug.latestStates.end() && stIt->second.isStopped()) {
                        m_state->debug.coordinator->selectStackFrame(m_state->debug.focusedRank, threadId, frameLevel);
                    }
                });
        connect(m_state->chrome.callStackDockWidget, &CallStackDockWidget::mergedFrameActivated, this,
                [this](int repRank, int frameLevel, const QString& file, int line, quint64 address) {
                    if (repRank >= 0 && repRank != m_state->debug.focusedRank) setFocusedRank(repRank);
                    m_state->debug.selectedFrameLevel[m_state->debug.focusedRank] = frameLevel;
                    if (!file.isEmpty() && QFileInfo::exists(file) && line > 0) {
                        SourceCodeView* view = m_state->chrome.editorTabManager ? m_state->chrome.editorTabManager->openFile(file) : getSourceCodeView();
                        if (view) { view->highlightCurrentLine(line); view->highlightExecutionLine(line); }
                    }
                    if (m_state->chrome.disassemblyView && address != 0ULL) {
                        m_state->chrome.disassemblyView->setCurrentAddress(address);
                        m_state->chrome.disassemblyView->setActiveSteppingRank(m_state->debug.focusedRank, address);
                    }
                });
    }
    if (!m_state->debug.coordinator) return;

    connect(m_state->debug.coordinator, &IBackendCoordinator::stackTraceUpdated, this, [this](int rank, const QVector<StackFrameEntry>& frames) {
        if (frames.isEmpty() && m_state->debug.coordinator && m_state->debug.coordinator->processCount() == 0) {
            m_state->debug.cachedStackFrames.clear(); m_state->debug.cachedThreads.clear(); m_state->debug.selectedFrameLevel.clear();
            if (m_state->chrome.callStackDockWidget) m_state->chrome.callStackDockWidget->clearFrames();
            return;
        }
        m_state->debug.cachedStackFrames[rank] = frames;
        if (m_state->chrome.callStackDockWidget) {
            m_state->chrome.callStackDockWidget->updateParallelRankStack(rank, frames);
            if (rank == m_state->debug.focusedRank) m_state->chrome.callStackDockWidget->setStackFrames(frames, m_state->debug.selectedFrameLevel.value(rank, 0));
        }
        if (rank == m_state->debug.focusedRank && m_state->chrome.memView && m_state->debug.coordinator && m_state->chrome.memView->isMemoryMapMode() && (m_state->chrome.memView->isVisible() || m_state->chrome.memView->isPoppedOut())) {
            m_state->chrome.memView->notifyRankStoppedOrSelected(rank, m_state->debug.coordinator->pidForRank(rank), (std::max)(1, m_state->debug.coordinator->processCount()));
        }
        if (!frames.isEmpty() && m_state->chrome.mpiDiagnosticsWidget) {
            const StackFrameEntry* mpiFrame = &frames.first();
            for (int i = 0; i < std::min<int>(frames.size(), 8); ++i) {
                if (frames[i].function.startsWith(QStringLiteral("MPI_")) || frames[i].function.startsWith(QStringLiteral("PMPI_")) ||
                    frames[i].function.contains(QStringLiteral("barrierWait"))) { mpiFrame = &frames[i]; break; }
            }
            const qint64 livePid = m_state->debug.coordinator ? m_state->debug.coordinator->pidForRank(rank) : 0;
            const QString locStr = (!mpiFrame->file.isEmpty() && mpiFrame->line > 0)
                ? QStringLiteral("%1:%2 (0x%3)").arg(QFileInfo(mpiFrame->file).fileName()).arg(mpiFrame->line).arg(mpiFrame->address, 8, 16, QChar('0'))
                : QStringLiteral("0x%1").arg(mpiFrame->address, 8, 16, QChar('0'));
            m_state->chrome.mpiDiagnosticsWidget->updateLiveRankRow(rank, livePid, QStringLiteral("PAUSED"),
                mpiFrame->function.isEmpty() ? QStringLiteral("main") : mpiFrame->function,
                QStringLiteral("LIVE"), locStr, m_state->debug.coordinator ? (std::max)(1, m_state->debug.coordinator->processCount()) : 1);
        }
    });
    connect(m_state->debug.coordinator, &IBackendCoordinator::threadsUpdated, this, [this](int rank, const QVector<ThreadEntry>& threads) {
        if (threads.isEmpty() && m_state->debug.coordinator && m_state->debug.coordinator->processCount() == 0) return;
        m_state->debug.cachedThreads[rank] = threads;
        if (rank == m_state->debug.focusedRank && m_state->chrome.callStackDockWidget) m_state->chrome.callStackDockWidget->setThreads(threads);
        if (rank == m_state->debug.focusedRank && m_state->chrome.openMpInspectorWidget) {
            QHash<int, QVector<StackFrameEntry>> stacksByTid;
            const auto& focusedFrames = m_state->debug.cachedStackFrames.value(rank);
            for (const auto& th : threads) {
                if (th.isCurrent && !focusedFrames.isEmpty()) stacksByTid.insert(th.threadId, focusedFrames);
            }
            const qint64 livePid = m_state->debug.coordinator ? m_state->debug.coordinator->pidForRank(rank) : 0;
            const QString binPath = m_state->debug.coordinator ? m_state->debug.coordinator->currentBinaryPath() : QString();
            static QHash<QString, bool> s_ompRuntimeCache;
            const QString ompKey = QStringLiteral("%1|%2").arg(binPath).arg(livePid);
            bool hasOmpRuntime = false;
            if (const auto ompIt = s_ompRuntimeCache.constFind(ompKey); ompIt != s_ompRuntimeCache.constEnd()) {
                hasOmpRuntime = ompIt.value();
            } else {
                if (s_ompRuntimeCache.size() >= 128) s_ompRuntimeCache.clear();
                hasOmpRuntime = gridlock::core::hpc::OmpdInspector::detectOpenMpRuntimeForTarget(binPath, livePid);
                s_ompRuntimeCache.insert(ompKey, hasOmpRuntime);
            }
            m_state->chrome.openMpInspectorWidget->setTargetProcessId(hasOmpRuntime ? livePid : 0);
            m_state->chrome.openMpInspectorWidget->updateFromDebuggerThreads(threads, stacksByTid, hasOmpRuntime);
        }
        if (m_state->chrome.osThreadsView) {
            if (auto* gdbCoord = dynamic_cast<GdbRankCoordinator*>(m_state->debug.coordinator)) {
                const QString tf = gdbCoord->activePthreadTraceFile();
                if (!tf.isEmpty()) m_state->chrome.osThreadsView->setTraceFilePath(tf);
            }
            m_state->chrome.osThreadsView->updateFromDebuggerThreads(rank, threads);
        }
    });
}

void MainWindow::openOpenMpInspector() {
    if (OpenMpInspectorWidget* omp = m_state->lazyRegistry->ensureOpenMpInspectorWidget()) {
        activateBottomTab(omp);
    }
    syncViewMenuCheckStates();
}

void MainWindow::openOsThreadsView() {
    if (OsThreadsView* view = m_state->lazyRegistry->ensureOsThreadsView()) {
        activateBottomTab(view);
    }
    syncViewMenuCheckStates();
}

void MainWindow::togglePthreadTracing() {
    auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
    ps.enablePthreadTracing = !ps.enablePthreadTracing;
    gridlock::core::ConfigManager::instance().saveProjectSettings(ps);
    if (m_state->chrome.osThreadsView) m_state->chrome.osThreadsView->setTracingEnabled(ps.enablePthreadTracing);
    if (statusBar()) {
        statusBar()->showMessage(
            ps.enablePthreadTracing
                ? tr("Pthread contention tracing (LD_PRELOAD) enabled for next launch.")
                : tr("Pthread contention tracing disabled."),
            3000);
    }
}

void MainWindow::openCaliperReport(const QString& filePath) {
    QString targetPath = filePath.trimmed();
    if (targetPath.isEmpty()) {
        if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
            const QString startDir = !m_state->debug.activeWorkspaceDir.isEmpty()
                                         ? m_state->debug.activeWorkspaceDir
                                         : gridlock::core::ConfigManager::instance().workspacePath();
            targetPath = QFileDialog::getOpenFileName(
                this, tr("Open Caliper Report (.cali)"), startDir,
                tr("Caliper Captures (*.cali);;All Files (*)")).trimmed();
        } else {
            const QString cfgPath = gridlock::core::ConfigManager::instance().caliperConfig().outputFilePath.trimmed();
            if (!cfgPath.isEmpty() && QFileInfo::exists(cfgPath)) {
                targetPath = cfgPath;
            }
        }
    }
    setBottomTabVisibleByName(QStringLiteral("CaliperReportWidget"), QStringLiteral("MPI"), true);
    if (CaliperReportWidget* cali = m_state->lazyRegistry->ensureCaliperReportWidget()) {
        activateBottomTab(cali);
        if (!targetPath.isEmpty()) {
            cali->loadCaliFile(targetPath);
        }
    }
    if (!gridlock::core::isCaliQueryAvailable() && statusBar()) {
        statusBar()->showMessage(tr("cali-query not found on PATH; install LLNL Caliper to inspect .cali files."), 5000);
    }
    syncViewMenuCheckStates();
}

void MainWindow::runCaliQueryInTerminal(const QString& filePath) {
    const QString cleaned = filePath.trimmed();
    if (cleaned.isEmpty()) return;
    if (!gridlock::core::isCaliQueryAvailable()) {
        if (statusBar()) {
            statusBar()->showMessage(
                tr("cali-query was not found on PATH. Install LLNL Caliper to run cali-query in Terminal."), 6000);
        }
        return;
    }
    setBottomTabVisibleByName(QStringLiteral("TerminalDock"), QStringLiteral("Terminal"), true);
    if (TerminalDockWidget* term = m_state->lazyRegistry->ensureTerminalDock()) {
        activateBottomTab(term);
        term->ensureShellStarted();
        QString escaped = cleaned;
        escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
        term->sendCommand(QStringLiteral("cali-query -t '%1'").arg(escaped));
    }
    syncViewMenuCheckStates();
}

/** @brief Binds `GdbConsoleWidget` REPL dispatch, hardware data watchpoint triggers, and `WATCH` dock controls. */
void MainWindow::bindConsoleAndWatchpointRoutes() {
    if (m_state->chrome.gdbConsoleWidget && !m_state->chrome.gdbConsoleWidget->property("gl_repl_bound").toBool()) {
        m_state->chrome.gdbConsoleWidget->setProperty("gl_repl_bound", true);
        connect(m_state->chrome.gdbConsoleWidget, &GdbConsoleWidget::commandEntered, this,
                [this](int rank, const QString& cmd) { if (m_state->debug.coordinator) m_state->debug.coordinator->sendDebuggerCommand(rank, cmd); });
    }
    if (auto* watchDock = findChild<QDockWidget*>(QStringLiteral("WatchExpressionsDock"));
        watchDock && !watchDock->property("gl_wp_controls_bound").toBool()) {
        if (auto* watchInput = watchDock->findChild<QLineEdit*>(QStringLiteral("watchExpressionInput"))) {
            QWidget* watchToolbar = watchInput->parentWidget();
            auto* controlsRow = watchToolbar ? watchToolbar->findChild<QHBoxLayout*>(QStringLiteral("watchControlsRowLayout")) : nullptr;
            if (!controlsRow && watchToolbar) {
                controlsRow = qobject_cast<QHBoxLayout*>(watchToolbar->layout());
            }
            if (controlsRow) {
                watchDock->setProperty("gl_wp_controls_bound", true);
                auto* modeCombo = new QComboBox(watchToolbar);
                modeCombo->setObjectName(QStringLiteral("watchpointAccessCombo"));
                modeCombo->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
                modeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
                modeCombo->addItem(QStringLiteral("Write"), static_cast<int>(WatchpointAccessMode::Write));
                modeCombo->addItem(QStringLiteral("Read"), static_cast<int>(WatchpointAccessMode::Read));
                modeCombo->addItem(QStringLiteral("R/W"), static_cast<int>(WatchpointAccessMode::ReadWrite));
                auto* wpBtn = new QPushButton(tr("+ Watchpoint"), watchToolbar);
                wpBtn->setObjectName(QStringLiteral("addHardwareWatchpointBtn"));
                wpBtn->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
                connect(wpBtn, &QPushButton::clicked, this, [this, watchInput, modeCombo]() {
                    const QString expr = watchInput->text().trimmed();
                    if (expr.isEmpty()) return;
                    if (m_state->debug.coordinator) m_state->debug.coordinator->setDataWatchpoint(expr, static_cast<WatchpointAccessMode>(modeCombo->currentData().toInt()), -1);
                    if (m_state->chrome.differentialGrid) m_state->chrome.differentialGrid->addVariableColumn(expr);
                    watchInput->clear();
                });
                controlsRow->addWidget(modeCombo);
                controlsRow->addWidget(wpBtn);
                updateDebugToolbarState();
            }
        }
    }
    if (!m_state->debug.coordinator) return;
    if (m_state->chrome.gdbConsoleWidget) {
        connect(m_state->debug.coordinator, &IBackendCoordinator::debuggerConsoleOutput, m_state->chrome.gdbConsoleWidget, &GdbConsoleWidget::appendDebuggerConsoleOutput, Qt::UniqueConnection);
    }
    connect(m_state->debug.coordinator, &IBackendCoordinator::debuggerConsoleOutput, this,
            [this](int rank, const QString& text, bool isError) {
                if (m_state->debug.isShuttingDown || m_state->debug.isClosing || m_state->chrome.gdbConsoleWidget) return;
                auto& buf = m_state->debug.pendingGdbConsoleReplay;
                while (buf.size() >= 500) buf.removeFirst();
                buf.append({rank, text, false, isError, true});
            });
    connect(m_state->debug.coordinator, &IBackendCoordinator::watchpointHit, this,
            [this](int rank, const QString& expr, const QString& oldVal, const QString& newVal) {
                const QString summary = QStringLiteral("Hardware watchpoint '%1' hit: %2 -> %3").arg(expr, oldVal, newVal);
                if (m_state->chrome.gdbConsoleWidget) {
                    m_state->chrome.gdbConsoleWidget->appendDebuggerConsoleOutput(rank, summary, false);
                } else {
                    auto& buf = m_state->debug.pendingGdbConsoleReplay;
                    while (buf.size() >= 500) buf.removeFirst();
                    buf.append({rank, summary, false, false, true});
                }
                if (networkLog()) networkLog()->appendText(QStringLiteral("WATCHPOINT"), summary + QLatin1Char('\n'));
                onRankSelected(rank);
                updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("WATCHPOINT (%1: %2 -> %3)").arg(expr, oldVal, newVal));
            });
}

/** @brief Binds `VariablesDockWidget`'s live + static ELF memory reader and Attach-to-Process menu hook at startup. */
void MainWindow::bindVariablesDockMemoryReader() {
    if (m_state->chrome.variablesDockWidget) {
        m_state->chrome.variablesDockWidget->setMemoryReader([this](int rank, uint64_t addr, int length) -> QByteArray {
            if (addr == 0ULL || length <= 0) return {};
            if (m_state->debug.debugSessionActive && m_state->debug.coordinator) {
                if (const qint64 pid = m_state->debug.coordinator->pidForRank(rank); pid > 0) {
                    try {
                        const std::vector<double> words = NativeMemoryReader::readDoubles(
                            static_cast<pid_t>(pid), static_cast<uintptr_t>(addr),
                            static_cast<size_t>((length + 7) / 8));
                        if (!words.empty()) {
                            QByteArray out(length, Qt::Uninitialized);
                            std::memcpy(out.data(), words.data(), static_cast<size_t>(length));
                            return out;
                        }
                    } catch (...) {}
                }
            }
            if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid()) {
                return m_state->debug.elfInspector->readVirtualMemory(addr, static_cast<size_t>(length));
            }
            return {};
        });
    }
    if (menuBar()) {
        for (QAction* topAct : menuBar()->actions()) {
            if (QMenu* menu = topAct->menu()) {
                for (QAction* act : menu->actions()) {
                    if (act->text().contains(QStringLiteral("Attach to Process"), Qt::CaseInsensitive)) {
                        act->setObjectName(QStringLiteral("actionAttachProcess"));
                        if (act->shortcut().isEmpty()) act->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P));
                        act->disconnect(this);
                        connect(act, &QAction::triggered, this, [this]() { attachToRunningProcesses(); });
                    }
                }
            }
        }
    }
}

/** @brief Binds `MemView` live rank address evaluation and `process_vm_readv` + debugger fallback callbacks. */
void MainWindow::bindLiveMemViewHandlers() {
    bindVariablesDockMemoryReader();
    if (!m_state->chrome.memView) return;
    auto resolver = [this](int rank, const QString& rawExpr, bool* okOut) -> uint64_t {
        if (okOut) *okOut = false;
        const QString expr = rawExpr.trimmed();
        if (expr.isEmpty()) return 0ULL;
        if (!expr.startsWith(QLatin1Char('$')) && !expr.startsWith(QLatin1Char('&'))) {
            const QString clean = expr.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? expr.mid(2) : expr;
            bool hexOk = false;
            if (const uint64_t val = clean.toULongLong(&hexOk, 16); hexOk && val != 0ULL) { if (okOut) *okOut = true; return val; }
        }
        if (expr.startsWith(QLatin1Char('$')) && m_state->debug.latestStates.count(rank)) {
            static const QHash<QString, int> kRegSlots = {
                {QStringLiteral("rax"), 0}, {QStringLiteral("rbx"), 1}, {QStringLiteral("rcx"), 2}, {QStringLiteral("rdx"), 3},
                {QStringLiteral("rsi"), 4}, {QStringLiteral("rdi"), 5}, {QStringLiteral("rbp"), 6}, {QStringLiteral("fp"), 6},
                {QStringLiteral("rsp"), 7}, {QStringLiteral("sp"), 7},  {QStringLiteral("rip"), 16}, {QStringLiteral("pc"), 16}};
            if (const int slot = kRegSlots.value(expr.mid(1).toLower(), -1); slot >= 0) {
                const QString tok = m_state->debug.latestStates[rank].registers.value(slot).section(QLatin1Char(' '), 0, 0);
                bool regOk = false;
                const uint64_t rv = tok.mid(tok.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(&regOk, 16);
                if (regOk && rv != 0ULL) { if (okOut) *okOut = true; return rv; }
            }
        }
        const auto stIt = m_state->debug.latestStates.find(rank);
        if (m_state->debug.debugSessionActive && m_state->debug.coordinator && stIt != m_state->debug.latestStates.end() && stIt->second.isStopped()) {
            const quint64 reqToken = ++m_state->debug.memInspectRequestSeq;
            const QPointer<MainWindow> self(this);
            auto connPtr = std::make_shared<QMetaObject::Connection>();
            *connPtr = QObject::connect(
                m_state->debug.coordinator, &IBackendCoordinator::expressionEvaluated, this,
                [self, reqToken, rank, expr, connPtr](int rId, const QString& evalExpr, const QString& result) {
                    if (rId != rank || (!evalExpr.trimmed().isEmpty() && evalExpr.trimmed() != expr)) return;
                    QObject::disconnect(*connPtr);
                    if (!self || self->m_state->debug.isClosing || self->m_state->debug.isShuttingDown ||
                        reqToken != self->m_state->debug.memInspectRequestSeq || !self->m_state->chrome.memView) {
                        return;
                    }
                    static const QRegularExpression hexRe(QStringLiteral("0x([0-9a-fA-F]+)"));
                    bool evalOk = false;
                    if (const auto m = hexRe.match(result); m.hasMatch()) {
                        const uint64_t evalAddr = m.captured(1).toULongLong(&evalOk, 16);
                        if (evalOk && evalAddr != 0ULL) self->m_state->chrome.memView->seekToAddress(evalAddr);
                    }
                });
            QTimer::singleShot(1200, this, [connPtr]() { QObject::disconnect(*connPtr); });
            m_state->debug.coordinator->evaluateExpression(rank, expr);
        }
        return 0ULL;
    };

    auto fetcher = [this](int rank, uint64_t addr, int length) -> QByteArray {
        if (!m_state->debug.debugSessionActive || !m_state->debug.coordinator || addr == 0ULL || length <= 0) return {};
        if (const qint64 pid = m_state->debug.coordinator->pidForRank(rank); pid > 0) {
            try {
                const std::vector<uint8_t> raw = NativeMemoryReader::readBytes(
                    static_cast<pid_t>(pid), static_cast<uintptr_t>(addr), static_cast<size_t>(length));
                if (raw.size() == static_cast<size_t>(length)) {
                    return QByteArray(reinterpret_cast<const char*>(raw.data()),
                                      static_cast<qsizetype>(raw.size()));
                }
            } catch (...) {}
        }
        const auto stIt = m_state->debug.latestStates.find(rank);
        if (stIt == m_state->debug.latestStates.end() || !stIt->second.isStopped()) return {};
        const quint64 reqToken = ++m_state->debug.memInspectRequestSeq;
        const QPointer<MainWindow> self(this);
        auto connPtr = std::make_shared<QMetaObject::Connection>();
        *connPtr = QObject::connect(
            m_state->debug.coordinator, &IBackendCoordinator::memoryRead, this,
            [self, reqToken, rank, addr, length, connPtr](int rId, const QString&, const QByteArray& data) {
                if (rId != rank) return;
                QObject::disconnect(*connPtr);
                if (!self || self->m_state->debug.isClosing || self->m_state->debug.isShuttingDown ||
                    reqToken != self->m_state->debug.memInspectRequestSeq || !self->m_state->chrome.memView) {
                    return;
                }
                QByteArray bytes = data;
                if (bytes.size() > length) bytes.truncate(length);
                if (!bytes.isEmpty()) {
                    self->m_state->chrome.memView->setMemoryData(static_cast<qint64>(addr), QString::fromLatin1(bytes.toHex()));
                }
            });
        QTimer::singleShot(1500, this, [connPtr]() { QObject::disconnect(*connPtr); });
        m_state->debug.coordinator->readMemory(rank, QStringLiteral("0x%1").arg(addr, 0, 16), length);
        return {};
    };

    m_state->chrome.memView->setLiveMemoryCallbacks(resolver, fetcher, [this](int rank) -> qint64 {
        return (m_state->debug.debugSessionActive && m_state->debug.coordinator) ? m_state->debug.coordinator->pidForRank(rank) : 0LL;
    });
}

QStringList collectExpressionCandidates(MainWindow* mw) {
    QStringList out;
    QSet<QString> seen;
    auto push = [&](const QString& raw) {
        const QString s = raw.trimmed();
        if (!s.isEmpty() && !seen.contains(s)) { seen.insert(s); out.append(s); }
    };
    if (!mw) return out;
    if (auto* model = mw->variablesDockWidget() ? mw->variablesDockWidget()->findChild<VariableTreeModel*>() : nullptr) {
        auto walk = [&](auto& self, const QModelIndex& parent, int depth) -> void {
            if (depth > 3) return;
            for (int r = 0, rows = model->rowCount(parent); r < rows; ++r) {
                const QModelIndex idx = model->index(r, 0, parent);
                const QString expr = model->expressionPath(idx);
                const QString name = model->data(idx).toString();
                const QString type = model->data(model->index(r, 2, parent)).toString();
                push(expr); push(name);
                if (!expr.isEmpty() && !expr.endsWith(QLatin1Char(']')) &&
                    (type.contains(QStringLiteral("vector")) || type.contains(QStringLiteral("array")) ||
                     type.contains(QLatin1Char('[')) || type.contains(QLatin1Char('*')))) {
                    push(expr + QStringLiteral("[0]"));
                }
                self(self, idx, depth + 1);
            }
        };
        walk(walk, QModelIndex(), 0);
    }
    const QList<SourceCodeView*> views = mw->editorTabManager()
                                             ? mw->editorTabManager()->openViews()
                                             : (mw->sourceCodeView() ? QList<SourceCodeView*>{mw->sourceCodeView()} : QList<SourceCodeView*>{});
    static const QRegularExpression kTypeRe(QStringLiteral(R"(\b(?:struct|class)\s+([A-Za-z_][A-Za-z0-9_]*)\b)"));
    static const QRegularExpression kVecDeclRe(QStringLiteral(R"(\b(?:(?:vector|array)\s*<[^>;]+>\s+([A-Za-z_][A-Za-z0-9_]*)|[A-Za-z_][A-Za-z0-9_]*\s+([A-Za-z_][A-Za-z0-9_]*)\s*\[[0-9]+\]))"));
    static const QRegularExpression kIdxRe(QStringLiteral(R"(\b([A-Za-z_][A-Za-z0-9_]*(?:\[[0-9]+\])+(?:\.[A-Za-z_][A-Za-z0-9_]*)*))"));
    static const QRegularExpression kDeclRe(QStringLiteral(R"(^\s*(?:const\s+)?(?:std::)?[A-Za-z_][A-Za-z0-9_:<>*&\s]*?\b([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[[^\]]*\]|\(|=|\{|;))"), QRegularExpression::MultilineOption);
    for (SourceCodeView* sv : views) {
        if (!sv) continue;
        const QString src = sv->toPlainText();
        for (auto it = kTypeRe.globalMatch(src); it.hasNext();) push(it.next().captured(1));
        for (auto it = kVecDeclRe.globalMatch(src); it.hasNext();) {
            const auto m = it.next();
            const QString v = !m.captured(1).isEmpty() ? m.captured(1) : m.captured(2);
            push(v); push(v + QStringLiteral("[0]"));
        }
        for (auto it = kIdxRe.globalMatch(src); it.hasNext();) push(it.next().captured(1));
        for (auto it = kDeclRe.globalMatch(src); it.hasNext();) {
            const QString id = it.next().captured(1);
            if (id != QLatin1String("return") && id != QLatin1String("if") && id != QLatin1String("for") &&
                id != QLatin1String("while") && id != QLatin1String("main")) push(id);
        }
    }
    if (auto* symTbl = mw->symbolsDockWidget() ? mw->symbolsDockWidget()->symbolsTable() : nullptr) {
        for (int r = 0, cap = (std::min)(250, symTbl->rowCount()); r < cap; ++r) {
            if (auto* it = symTbl->item(r, 0)) push(it->text());
        }
    }
    return out;
}

void refreshDialogCompleters(MainWindow* mw) {
    if (!mw || !mw->variablesDockWidget()) return;
    if (auto* model = mw->variablesDockWidget()->findChild<VariableTreeModel*>(); model && !model->property("gl_completer_wired").toBool()) {
        model->setProperty("gl_completer_wired", true);
        QPointer<MainWindow> safeMw(mw);
        QObject::connect(model, &QAbstractItemModel::modelReset, mw, [safeMw]() { if (safeMw && safeMw->variablesDockWidget()) refreshDialogCompleters(safeMw); }, Qt::QueuedConnection);
        QObject::connect(model, &QAbstractItemModel::rowsInserted, mw, [safeMw]() { if (safeMw && safeMw->variablesDockWidget()) refreshDialogCompleters(safeMw); }, Qt::QueuedConnection);
    }
    const auto pgs = mw->findChildren<PointerGraphDialog*>();
    const auto aps = mw->findChildren<ArrayPlotDialog*>();
    if (pgs.isEmpty() && aps.isEmpty()) return;
    const QStringList cands = collectExpressionCandidates(mw);
    for (auto* pg : pgs) pg->setCompletionCandidates(cands);
    for (auto* ap : aps) ap->setCompletionCandidates(cands);
}

void graphStructTypeFromSource(MainWindow* mw, const QString& typeName) {
    if (!mw || typeName.trimmed().isEmpty()) return;
    const QString cleanType = typeName.trimmed();
    QStringList matchedExprs;
    if (auto* model = mw->variablesDockWidget() ? mw->variablesDockWidget()->findChild<VariableTreeModel*>() : nullptr) {
        for (int r = 0; r < model->rowCount(); ++r) {
            const QModelIndex idx = model->index(r, 0);
            const QString expr = model->expressionPath(idx), tp = model->data(model->index(r, 2)).toString();
            if (tp.contains(cleanType)) {
                matchedExprs.append((tp.contains(QStringLiteral("vector")) || tp.contains(QStringLiteral("array")) || tp.contains(QLatin1Char('['))) ? (expr + QStringLiteral("[0]")) : expr);
            }
        }
    }
    if (matchedExprs.isEmpty() && mw->sourceCodeView()) {
        const QString src = mw->sourceCodeView()->toPlainText();
        const QRegularExpression arrInst(QStringLiteral(R"(\b(?:(?:vector|array)\s*<\s*(?:const\s+)?%1\b[^>]*>\s+([A-Za-z_][A-Za-z0-9_]*)|%1\s+([A-Za-z_][A-Za-z0-9_]*)\s*\[[0-9]+\]))").arg(QRegularExpression::escape(cleanType)));
        for (auto it = arrInst.globalMatch(src); it.hasNext();) {
            const auto m = it.next();
            const QString v = !m.captured(1).isEmpty() ? m.captured(1) : m.captured(2);
            matchedExprs.append(v + QStringLiteral("[0]"));
        }
        const QRegularExpression dirInst(QStringLiteral(R"(\b%1\s*[\*&]?\s+([A-Za-z_][A-Za-z0-9_]*)\b(?!\s*\[))").arg(QRegularExpression::escape(cleanType)));
        for (auto it = dirInst.globalMatch(src); it.hasNext();) {
            const QString v = it.next().captured(1);
            if (v != cleanType && !matchedExprs.contains(v)) matchedExprs.append(v);
        }
    }
    mw->openPointerGraphVisualizer();
    if (auto* pg = mw->findChild<PointerGraphDialog*>(QStringLiteral("PointerGraphDialog"))) {
        for (const QString& ex : matchedExprs) pg->addAndEvaluateRootExpression(ex, cleanType);
        pg->setRootInputText(matchedExprs.isEmpty() ? cleanType : matchedExprs.first());
    }
    refreshDialogCompleters(mw);
}

void bindSourceViewGraphSignals(MainWindow* mw, SourceCodeView* sv) {
    if (!mw || !sv || sv->property("gl_graph_ctx_wired").toBool()) return;
    sv->setProperty("gl_graph_ctx_wired", true);
    QObject::connect(sv, &SourceCodeView::graphExpressionRequested, mw, [mw](const QString& expr) { mw->openPointerGraphVisualizer(expr); });
    QObject::connect(sv, &SourceCodeView::graphStructTypeRequested, mw, [mw](const QString& tp) { graphStructTypeFromSource(mw, tp); });
    QObject::connect(sv, &SourceCodeView::sendToCalculatorRequested, mw, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
    QObject::connect(sv, &SourceCodeView::vimStateChanged, mw, &MainWindow::updateVimStatusIndicator, Qt::UniqueConnection);
    mw->updateVimStatusIndicator();
}

/** @brief Opens the modeless Pointer & Struct Graph Visualizer and optionally graphs @p exprPath. */
void MainWindow::openPointerGraphVisualizer(const QString& exprPath, const QString& varValue, const QString& varType) {
    if (!m_state->dialogs.pointerGraphDialog) m_state->dialogs.pointerGraphDialog = new PointerGraphDialog(m_state->debug.coordinator, this);
    m_state->dialogs.pointerGraphDialog->setCoordinator(m_state->debug.coordinator);
    m_state->dialogs.pointerGraphDialog->setFocusedRank(m_state->debug.focusedRank);
    refreshDialogCompleters(this);
    if (!exprPath.trimmed().isEmpty()) m_state->dialogs.pointerGraphDialog->addAndEvaluateRootExpression(exprPath.trimmed(), varType, varValue);
    m_state->dialogs.pointerGraphDialog->show(); m_state->dialogs.pointerGraphDialog->raise(); m_state->dialogs.pointerGraphDialog->activateWindow();
}

/** @brief Opens or raises the live 1D/2D Array & Field Plotter dialog and optionally plots @p exprPath. */
void MainWindow::openArrayPlotter(const QString& exprPath, const QString& typeHint) {
    if (!m_state->dialogs.arrayPlotDialog) {
        m_state->dialogs.arrayPlotDialog = new ArrayPlotDialog(m_state->debug.coordinator, this);
        connect(m_state->dialogs.arrayPlotDialog, &ArrayPlotDialog::multiRankPlotRequested, this,
                [this](const QString& baseExpr, int byteCount, ArrayPlotDialog::ElementType, int, int) {
                    if (!m_state->debug.coordinator || !m_state->dialogs.arrayPlotDialog || baseExpr.isEmpty() || byteCount <= 0) return;
                    const QString addr = (baseExpr.startsWith(QLatin1Char('&')) || baseExpr.startsWith(QStringLiteral("0x")))
                                             ? baseExpr : QStringLiteral("&(%1)[0]").arg(baseExpr);
                    for (int r : m_state->dialogs.arrayPlotDialog->selectedOverlayRanks(m_state->debug.coordinator->processCount())) {
                        m_state->dialogs.arrayPlotDialog->expectOverlayReadForRank(r);
                        m_state->debug.coordinator->readMemory(r, addr, byteCount);
                    }
                });
        if (auto* rc = m_state->dialogs.arrayPlotDialog->findChild<QComboBox*>(QStringLiteral("arrayPlotRankCombo"))) {
            connect(rc, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                    [this, rc](int idx) { if (idx >= 0) setFocusedRank(rc->itemData(idx).toInt()); });
        }
    }
    m_state->dialogs.arrayPlotDialog->setCoordinator(m_state->debug.coordinator);
    m_state->dialogs.arrayPlotDialog->setFocusedRank(m_state->debug.focusedRank);
    refreshDialogCompleters(this);
    if (!typeHint.trimmed().isEmpty()) m_state->dialogs.arrayPlotDialog->setElementTypeFromString(typeHint);
    if (!exprPath.trimmed().isEmpty()) { m_state->dialogs.arrayPlotDialog->setExpression(exprPath.trimmed()); m_state->dialogs.arrayPlotDialog->refreshPlot(); }
    m_state->dialogs.arrayPlotDialog->show(); m_state->dialogs.arrayPlotDialog->raise(); m_state->dialogs.arrayPlotDialog->activateWindow();
}

/** @brief Opens or raises the Signal Disposition Matrix & Catchpoints manager dialog (Ctrl+Alt+S). */
void MainWindow::openSignalsAndCatchpoints() {
    if (!m_state->dialogs.signalCatchpointDialog) m_state->dialogs.signalCatchpointDialog = new SignalCatchpointDialog(m_state->debug.coordinator, this);
    m_state->dialogs.signalCatchpointDialog->setCoordinator(m_state->debug.coordinator);
    m_state->dialogs.signalCatchpointDialog->reloadStyle();
    m_state->dialogs.signalCatchpointDialog->show(); m_state->dialogs.signalCatchpointDialog->raise(); m_state->dialogs.signalCatchpointDialog->activateWindow();
}

/** @brief Opens or raises the Copy-on-Write Process Checkpoints manager dialog (Ctrl+Alt+K). */
void MainWindow::openProcessCheckpoints() {
    if (!m_state->dialogs.checkpointDialog) {
        m_state->dialogs.checkpointDialog = new CheckpointDialog(m_state->debug.coordinator, this);
        if (auto* rs = m_state->dialogs.checkpointDialog->findChild<QSpinBox*>(QStringLiteral("checkpointRankSpin"))) {
            connect(rs, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::setFocusedRank);
        }
    }
    m_state->dialogs.checkpointDialog->setCoordinator(m_state->debug.coordinator);
    m_state->dialogs.checkpointDialog->setFocusedRank(m_state->debug.focusedRank);
    m_state->dialogs.checkpointDialog->reloadStyle();
    m_state->dialogs.checkpointDialog->show(); m_state->dialogs.checkpointDialog->raise(); m_state->dialogs.checkpointDialog->activateWindow();
}

}  // namespace gridlock::ui
