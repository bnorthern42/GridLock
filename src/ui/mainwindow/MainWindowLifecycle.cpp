/**
 * @file MainWindowLifecycle.cpp
 * @brief Coordinator binding, session teardown, global event filtering, and telemetry for MainWindow.
 *
 * Implements backend coordinator signal wiring, preview fixture seeding, live status-bar
 * memory telemetry, graceful closeEvent() session/geometry persistence and synchronous
 * debugger/MPI/LSP reaping, and Double-Shift / global shortcut event filtering.
 */

#include "MainWindow.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../../core/analyzers/FloatingPointDiagnostics.hpp"
#include "../../core/utils/BufferRecoveryJournal.hpp"

#include <memory>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QDynamicPropertyChangeEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QHash>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QRegularExpression>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QSplitter>
#include <QTextBlock>
#include <QThreadPool>
#include <QTimer>

#include "MainWindowInternal.hpp"
#include "../../core/commands/DebugCommands.hpp"
#include "../../core/execution_control/ActionPipeline.hpp"
#include "../../core/execution_control/EventPointRegistry.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "../widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/gdb/GdbMiParser.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/lsp/ClangdLspClient.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../EditorTabManager.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../dialogs/debugger/CheckpointDialog.hpp"
#include "../dialogs/debugger/SignalCatchpointDialog.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/plotter/ArrayPlotDialog.hpp"
#include "../dialogs/preferences/PreferencesDialog.hpp"
#include "../dialogs/project/ProjectSettingsDialog.hpp"
#include "../dialogs/search/CommandPaletteDialog.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"

namespace gridlock::ui {

/**
 * @brief Generates synthetic telemetry fixture data for headless snapshots and testing.
 *
 * Populates 8 sample MPI ranks with stopped/running execution states and simulated
 * program counter registers across the .text segment.
 */
void MainWindow::loadPreviewFixture() {
    m_previewFixtureOnly = true;
    m_useRealBinaryTarget = false;
    if (m_workspacePerspective == WorkspacePerspective::Source) setWorkspacePerspective(QStringLiteral("Code"));
    syncRankCountChrome(8);
    if (SymbolsDockWidget* symDock = ensureSymbolsDockWidget()) {
        symDock->seedDefaultSymbols();
        symDock->seedDefaultStrings();
    }
    if (DisassemblyView* dv = ensureDisassemblyView()) dv->loadSampleDisassembly();
    if (RegisterView* rv = ensureRegisterView()) rv->seedPreviewRegisters();
    if (MpiDiagnosticsWidget* mpi = ensureMpiDiagnosticsWidget()) mpi->populateDefaultRankTelemetry();
    if (MemView* mv = ensureMemView()) {
        if (const QByteArray pm = synthesizeMemoryWindow(0x00401120ULL, 256); !pm.isEmpty()) {
            mv->setMemoryData(QStringLiteral("0x00401120"), pm);
        }
    }
    QList<RankState> fixtureRanks;
    fixtureRanks.reserve(8);
    for (int i = 0; i < 8; ++i) {
        RankState st;
        st.rankId = i;
        st.currentState = (i == 0) ? gridlock::RankExecutionState::Stopped : gridlock::RankExecutionState::Running;
        st.registers[16] = (i == 0) ? QStringLiteral("0x00401120")
                                    : (i == 1 ? QStringLiteral("0x00401155") : QStringLiteral("0x00401157"));
        st.totalRuntimeMs = 12 + i * 3;
        fixtureRanks.append(st);
        m_latestStates[i] = st;
    }
    if (ServerRackView* rack = ensureServerRackView()) {
        rack->updateRanks(fixtureRanks);
    } else if (m_disassemblyView) {
        QHash<int, uint64_t> pcs{{0, 0x00401120ULL}, {1, 0x00401155ULL}};
        for (int i = 2; i < 8; ++i) pcs.insert(i, 0x00401157ULL);
        m_disassemblyView->setRankAddresses(pcs);
    }
    // Seed stack-frame local variables into VariableTreeModel when empty so Variables tab displays 10+ rows.
    if (m_variablesDockWidget) {
        if (auto* varModel = m_variablesDockWidget->findChild<gridlock::VariableTreeModel*>()) {
            if (varModel->rowCount() == 0) {
                auto mkVar = [](const char* n, const char* v, const char* t) {
                    return QJsonObject{{QStringLiteral("name"), QLatin1String(n)},
                                       {QStringLiteral("value"), QLatin1String(v)},
                                       {QStringLiteral("type"), QLatin1String(t)}};
                };
                varModel->onLocalsUpdated(
                    0, 0,
                    QJsonArray{mkVar("mpi_rank", "0", "int"), mkVar("world_size", "8", "int"),
                               mkVar("argc", "1", "int"), mkVar("argv", "0x7fffffffe5a8", "char **"),
                               mkVar("data[0].id", "0", "int"), mkVar("data[0].coords.x", "0.0f", "float"),
                               mkVar("data[0].coords.y", "1.25f", "float"),
                               mkVar("send_buf", "0x00404040", "double *"),
                               mkVar("recv_buf", "0x00404140", "double *"), mkVar("tag", "42", "int"),
                               mkVar("comm", "MPI_COMM_WORLD", "MPI_Comm")});
            }
        }
    }
}

/** @brief Dispatches a polymorphic debugger command object. */
void MainWindow::executeCommand(std::unique_ptr<gridlock::core::commands::IDebugCommand> cmd) {
    if (cmd) cmd->execute();
}

/** @brief Attaches a backend coordinator (GDB or DAP) and establishes signal routes. */
void MainWindow::setCoordinator(IBackendCoordinator* coord) {
    if (m_coordinator == coord) {
        if (m_coordinator) {
            if (m_coordinator->processCount() > 0) {
                m_debugSessionActive = true;
                if (m_expressionEvaluatorWidget) {
                    m_expressionEvaluatorWidget->setAvailableRankCount(m_coordinator->processCount());
                }
            }
            if (!m_isShuttingDown && !m_isClosing) {
                updateDebugToolbarState();
                syncExecutionScopeUi();
            }
            if (m_arrayPlotDialog) m_arrayPlotDialog->setCoordinator(m_coordinator);
            if (m_pointerGraphDialog) m_pointerGraphDialog->setCoordinator(m_coordinator);
            if (m_signalCatchpointDialog) m_signalCatchpointDialog->setCoordinator(m_coordinator);
            if (m_checkpointDialog) m_checkpointDialog->setCoordinator(m_coordinator);
        }
        return;
    }
    if (m_deadlockAnalyzer) { delete m_deadlockAnalyzer; m_deadlockAnalyzer = nullptr; }
    if (m_collectiveAnalyzer) { delete m_collectiveAnalyzer; m_collectiveAnalyzer = nullptr; }
    teardownMpiQueueRoutes();
    if (m_pluginManager && m_pluginManager->hostBridge()) m_pluginManager->hostBridge()->setCollectiveAnalyzer(nullptr);
    if (m_coordinator) {
        for (QObject* child : {static_cast<QObject*>(this), static_cast<QObject*>(m_variablesDockWidget), static_cast<QObject*>(m_callStackDockWidget),
                               static_cast<QObject*>(m_disassemblyView), static_cast<QObject*>(m_memView), static_cast<QObject*>(m_registerView),
                               static_cast<QObject*>(m_differentialGrid), static_cast<QObject*>(m_arrayPlotDialog), static_cast<QObject*>(m_pointerGraphDialog),
                               static_cast<QObject*>(m_gdbConsoleWidget), static_cast<QObject*>(m_expressionEvaluatorWidget),
                               static_cast<QObject*>(m_signalCatchpointDialog), static_cast<QObject*>(m_checkpointDialog),
                               static_cast<QObject*>(m_executionControlDock)}) {
            if (child) {
                QObject::disconnect(m_coordinator, nullptr, child, nullptr);
                QObject::disconnect(child, nullptr, m_coordinator, nullptr);
            }
        }
    }
    m_coordinator = coord;
    if (m_coordinator) {
        connect(m_coordinator, &QObject::destroyed, this, [this, coord](QObject*) {
            if (m_coordinator == coord) m_coordinator = nullptr;
        });
    }
    if (!m_coordinator) m_debugSessionActive = false;
    else if (m_coordinator->processCount() > 0) m_debugSessionActive = true;
    if (!m_isShuttingDown && !m_isClosing) { updateDebugToolbarState(); syncExecutionScopeUi(); }
    const QPointer<MainWindow> self(this);

    if (auto* dapCoord = dynamic_cast<DapCoordinator*>(m_coordinator)) {
        const QPointer<DapCoordinator> dapGuard(dapCoord);
        connect(dapCoord, &DapCoordinator::stateChanged, this, [self, dapGuard](SessionState state) {
            if (!self || self->m_isShuttingDown || self->m_isClosing || !dapGuard) return;
            if (state == SessionState::Disconnected) {
                self->m_debugSessionActive = false; self->updateDebugToolbarState();
                self->updateStatusTelemetry(QString(), QStringLiteral("IDLE"));
            } else if (state == SessionState::Launching) { self->updateStatusTelemetry(QString(), QStringLiteral("LAUNCHING"));
            } else if (state == SessionState::Queued) { self->updateStatusTelemetry(QString(), QStringLiteral("QUEUED"));
            } else if (state == SessionState::Running) {
                self->updateStatusTelemetry(QString(), QStringLiteral("RUNNING"));
                for (int i = 0; i < dapGuard->processCount(); ++i) {
                    RankState rs = self->m_latestStates.contains(i) ? self->m_latestStates[i] : RankState{};
                    rs.rankId = i; rs.currentState = gridlock::RankExecutionState::Running; rs.executionTimer.start(); self->onRankStateChanged(i, rs);
                }
            } else if (state == SessionState::Paused) { self->updateStatusTelemetry(QString(), QStringLiteral("PAUSED")); }
        });
        connect(dapCoord, &DapCoordinator::executionStopped, this, [self](int rankId, const QString&) {
            if (!self || self->m_isShuttingDown || self->m_isClosing) return;
            RankState rs = self->m_latestStates.contains(rankId) ? self->m_latestStates[rankId] : RankState{};
            rs.rankId = rankId; rs.currentState = gridlock::RankExecutionState::Stopped;
            rs.totalRuntimeMs += rs.executionTimer.isValid() ? rs.executionTimer.elapsed() : 0;
            self->onRankStateChanged(rankId, rs);
        });
    }

    // Forward the new coordinator (or nullptr) to all persistent docks and modeless inspection dialogs.
    if (m_variablesDockWidget) m_variablesDockWidget->setCoordinator(m_coordinator);
    if (m_arrayPlotDialog) m_arrayPlotDialog->setCoordinator(m_coordinator);
    if (m_pointerGraphDialog) m_pointerGraphDialog->setCoordinator(m_coordinator);
    if (m_signalCatchpointDialog) m_signalCatchpointDialog->setCoordinator(m_coordinator);
    if (m_checkpointDialog) m_checkpointDialog->setCoordinator(m_coordinator);
    if (m_executionControlDock) m_executionControlDock->setCoordinator(m_coordinator);
    if (m_expressionEvaluatorWidget && m_coordinator && m_coordinator->processCount() > 0)
        m_expressionEvaluatorWidget->setAvailableRankCount(m_coordinator->processCount());
    if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) {
        connect(gdbCoord, &gridlock::GdbRankCoordinator::rankStateChanged, this, [self](int rankId, const RankState& st) {
            if (self && !self->m_isShuttingDown && !self->m_isClosing) self->onRankStateChanged(rankId, st);
        });
        connect(gdbCoord, &gridlock::GdbRankCoordinator::localsUpdated, this, [self](int rankId, const QJsonArray& locals) {
            if (!self || self->m_isShuttingDown || self->m_isClosing) return;
            if (rankId == self->m_focusedRank && self->m_variablesDockWidget) self->m_variablesDockWidget->applyLocalsForRank(rankId, locals);
        });
    }

    // Bind coordinator execution, call-stack, console REPL, watchpoints, and deadlock routes.
    if (m_coordinator) {
        if (m_expressionEvaluatorWidget)
            connect(m_coordinator, &IBackendCoordinator::expressionEvaluated, m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::appendResult, Qt::UniqueConnection);
        connect(m_coordinator, &IBackendCoordinator::sessionErrorOccurred, this, [self](const QString& errMsg) {
            if (!self || self->m_isShuttingDown || self->m_isClosing) return;
            if (self->m_debugSessionActive) self->stopTargetWorkflow();
            self->appendProgramOutput(-1, QStringLiteral("[Session Error] %1").arg(errMsg), true); self->flushProgramOutputBatch();
            self->updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("ATTACH / LAUNCH FAILED"));
        });
        if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) {
            connect(gdbCoord, &gridlock::GdbRankCoordinator::rankProcessCrashed, this,
                    [self](int rankId, const QString& reason) {
                        if (!self || self->m_isShuttingDown || self->m_isClosing) return;
                        if (self->m_mpiDiagnosticsWidget) self->m_mpiDiagnosticsWidget->onRankProcessCrashed(rankId, reason);
                        self->appendProgramOutput(rankId, QStringLiteral("[GDB Crash] %1").arg(reason), true);
                        self->flushProgramOutputBatch();
                    });
        }
        bindCallStackCoordinatorRoutes();
        bindConsoleAndWatchpointRoutes();
        m_deadlockAnalyzer = new gridlock::core::DeadlockAnalyzer(m_coordinator, this);
        m_collectiveAnalyzer = new gridlock::core::MpiCollectiveAnalyzer(m_coordinator, this);
        bindMpiQueueRoutes();
        if (m_pluginManager && m_pluginManager->hostBridge()) {
            m_pluginManager->hostBridge()->setCollectiveAnalyzer(m_collectiveAnalyzer);
        }
        connect(m_collectiveAnalyzer, &gridlock::core::MpiCollectiveAnalyzer::collectiveAlignmentUpdated,
                this, [self]() {
                    if (!self || self->m_isShuttingDown || self->m_isClosing || !self->m_collectiveAnalyzer) return;
                    const auto states = self->m_collectiveAnalyzer->rankStates();
                    if (self->m_serverRackView) {
                        for (const auto& cs : states) {
                            self->m_serverRackView->setRankCollectiveState(cs.rank, cs);
                        }
                    }
                    const auto groups = self->m_collectiveAnalyzer->alignmentGroups();
                    const bool mismatch = self->m_collectiveAnalyzer->hasCollectiveMismatch();
                    if (self->m_mpiDiagnosticsWidget && self->m_mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
                        self->m_mpiDiagnosticsWidget->collectiveAlignmentWidget()->updateGroups(groups, mismatch);
                    }
                    if (self->m_rackCollectiveWidget) {
                        self->m_rackCollectiveWidget->updateGroups(groups, mismatch);
                        self->m_rackCollectiveWidget->setVisible(
                            !groups.isEmpty() ||
                            self->m_rackCollectiveWidget->semanticFindingCount() > 0 ||
                            self->m_rackCollectiveWidget->lateRankId() >= 0);
                    }
                    if (mismatch) {
                        if (auto* rackDock = self->findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
                            rackDock && !rackDock->isHidden() && !self->isDockFloating(rackDock)) {
                            rackDock->raise();
                        }
                    }
                });
        if (m_mpiDiagnosticsWidget) {
            connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected, m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onDeadlockDetected, Qt::UniqueConnection);
            connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankCleared, m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankCleared, Qt::UniqueConnection);
            connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankFinalizingDetected, m_mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankFinalizing, Qt::UniqueConnection);
        } else {
            connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected, this, [self](const gridlock::core::DeadlockInfo& info) {
                if (!self || self->m_isShuttingDown || self->m_isClosing || self->m_mpiDiagnosticsWidget) return;
                if (MpiDiagnosticsWidget* mpi = self->ensureMpiDiagnosticsWidget()) mpi->onDeadlockDetected(info);
            });
        }
        connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankFinalizingDetected, this,
                [self](int rankId, const QString& primitive, const QString& file, int line) {
                    if (!self || self->m_isShuttingDown || self->m_isClosing) return;
                    RankState rs = self->m_latestStates.contains(rankId) ? self->m_latestStates[rankId] : RankState{};
                    if (rs.isExited()) return;
                    rs.rankId = rankId;
                    rs.setExecutionState(RankExecutionState::Finalizing);
                    rs.currentFunction = primitive.isEmpty() ? QStringLiteral("MPI_Finalize") : primitive;
                    if (!file.isEmpty() && line > 0) { rs.currentFile = file; rs.currentLine = line; }
                    if (self->m_deadlockAnalyzer) {
                        if (const auto anchor = self->m_deadlockAnalyzer->finalizingAnchorFrame(rankId); anchor.has_value()) {
                            rs.userAnchorFile = anchor->file;
                            rs.userAnchorLine = anchor->line;
                            rs.userAnchorFunction = anchor->function;
                            rs.userAnchorAddress = anchor->address;
                        }
                    }
                    if (rs.userAnchorFile.isEmpty() && !file.isEmpty() && line > 0) {
                        rs.userAnchorFile = file;
                        rs.userAnchorLine = line;
                    }
                    if (rs.userAnchorAddress == 0ULL && self->m_elfInspector && self->m_elfInspector->isValid() &&
                        !rs.userAnchorFile.isEmpty() && rs.userAnchorLine > 0) {
                        rs.userAnchorAddress = self->m_elfInspector->sourceLocationToAddress(rs.userAnchorFile, rs.userAnchorLine);
                    }
                    self->m_latestStates[rankId] = rs;
                    if (self->m_serverRackView) self->m_serverRackView->updateRankState(rankId, rs);
                    if (self->m_pluginManager && self->m_pluginManager->hostBridge()) {
                        self->m_pluginManager->hostBridge()->autocmdDispatcher()->dispatchFinalizeDetected(
                            static_cast<int32_t>(rankId), rs.currentFile,
                            static_cast<uint32_t>((std::max)(1, rs.currentLine)), rs.currentFunction);
                    }
                });
        connect(m_deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected, this, [self](const gridlock::core::DeadlockInfo& info) {
            if (!self || self->m_isShuttingDown || self->m_isClosing) return;
            RankState rs = self->m_latestStates.contains(info.rankId) ? self->m_latestStates[info.rankId] : RankState{};
            rs.rankId = info.rankId; rs.currentState = gridlock::RankExecutionState::Deadlock; rs.currentFunction = info.blockedFunction;
            self->m_latestStates[info.rankId] = rs;
            if (self->m_serverRackView) self->m_serverRackView->updateRankState(info.rankId, rs);
            if (auto* rackDock = self->findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
                rackDock && !rackDock->isHidden() && !self->isDockFloating(rackDock)) {
                rackDock->raise();
            }
        });
        // Route execution location updates (file:line) without hijacking user-focused secondary tabs.
        connect(m_coordinator, &IBackendCoordinator::locationChanged, this, [self](int rankId, const QString& file, int line) {
            if (!self || self->m_isShuttingDown || self->m_isClosing) return;
            const QString prevFile = self->m_latestStates.contains(rankId) ? self->m_latestStates[rankId].currentFile : QString();
            const int prevLine = self->m_latestStates.contains(rankId) ? self->m_latestStates[rankId].currentLine : -1;
            const bool sameLoc = (prevFile == file && prevLine == line && self->m_latestStates[rankId].isStopped());
            self->m_latestStates[rankId].currentFile = file; self->m_latestStates[rankId].currentLine = line;
            if (rankId != self->m_focusedRank || line <= 0) return;
            if (self->m_suppressExecutionTabSwitch || sameLoc) {
                if (self->m_editorTabManager && !file.isEmpty()) {
                    for (SourceCodeView* sv : self->m_editorTabManager->viewsForFile(file)) {
                        if (sv) sv->setExecutionLineOnly(line);
                    }
                }
                return;
            }
            SourceCodeView* view = (!file.isEmpty() && QFileInfo::exists(file) && self->m_editorTabManager) ? self->m_editorTabManager->openFile(file) : self->getSourceCodeView();
            if (view) { self->syncTabBreakpointMetadata(view); view->highlightExecutionLine(line); }
            if (self->m_editorTabManager && !file.isEmpty()) {
                for (SourceCodeView* sv : self->m_editorTabManager->viewsForFile(file)) {
                    if (sv && sv != view) { self->syncTabBreakpointMetadata(sv); sv->setExecutionLineOnly(line); }
                }
            }
        });
        connect(m_coordinator, &IBackendCoordinator::rankStopped, this,
                [self](int rankId, int threadId, const QString& reason, const QString& file, int line, const QString& func, uint64_t pc) {
                    if (!self || self->m_isShuttingDown || self->m_isClosing) return;
                    if (self->handleNonGdbTimepointStop(rankId, file, line)) return;
                    const QString rLow = reason.toLower();
                    if (rLow.contains(QStringLiteral("watchpoint")) || rLow.contains(QStringLiteral("catchpoint")) ||
                        rLow.contains(QStringLiteral("exception"))) {
                        auto& reg = gridlock::core::execution::EventPointRegistry::instance();
                        const auto wantType = rLow.contains(QStringLiteral("watchpoint"))
                                                  ? gridlock::core::execution::EventPointType::Watchpoint
                                                  : gridlock::core::execution::EventPointType::Catchpoint;
                        bool hitAny = false;
                        for (const auto& ep : reg.allEventPoints()) {
                            if (!ep.enabled || ep.type != wantType || !ep.scope.matchesRank(rankId)) continue;
                            const uint64_t hitNum = reg.incrementHitCount(ep.id);
                            gridlock::core::execution::HitHistoryRecord rec;
                            rec.eventPointId = ep.id; rec.displayCode = ep.displayCode; rec.type = ep.type;
                            rec.target = ep.effectiveTargetLabel(); rec.rank = rankId; rec.threadId = (std::max)(1, threadId);
                            rec.hitNumber = hitNum; rec.timestampMs = QDateTime::currentMSecsSinceEpoch(); rec.suspended = true;
                            (void)gridlock::core::execution::HitHistoryStore::instance().append(std::move(rec));
                            hitAny = true;
                        }
                        if (hitAny && self->m_executionControlDock && self->m_executionControlDock->isUiBuilt()) {
                            self->m_executionControlDock->refreshFromRegistry();
                        }
                    }
                    if (rankId == self->m_focusedRank && pc != 0ULL) {
                        if (gridlock::mi::isMissingSourceFile(file)) {
                            self->focusDisassemblyFallbackForStop(rankId, pc, func);
                        } else if (self->m_disassemblyView && !self->m_disassemblyView->isHidden()) {
                            if (self->m_elfInspector && self->m_elfInspector->isValid() &&
                                (self->m_disassemblyView->toPlainText().isEmpty() ||
                                 self->m_disassemblyView->lineForAddress(pc) < 0)) {
                                const QString disasm = self->m_elfInspector->disassembleRange(pc, 512, func);
                                if (!disasm.isEmpty() && self->m_disassemblyView->toPlainText() != disasm) {
                                    self->m_disassemblyView->updateDisassembly(disasm, self->m_elfInspector->lastDecodedInstructions());
                                }
                            }
                            self->m_disassemblyView->setCurrentAddress(pc);
                            self->m_disassemblyView->setActiveSteppingRank(rankId, pc);
                        }
                    }
                });

        // Wire GDB-specific hover, raw MI stream, and SIGFPE handlers when using GDB.
        if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) {
            connect(gdbCoord, &gridlock::GdbRankCoordinator::hoverEvaluationComplete, this, [self](const QString& varName, const QString& result, QPoint globalPos) {
                if (self && !self->m_isShuttingDown && !self->m_isClosing && self->getSourceCodeView() && self->m_plainJaneTooltip)
                    showPlainJaneTooltip(self->m_plainJaneTooltip, globalPos,
                                         QStringLiteral("<b>%1</b>: %2").arg(varName.toHtmlEscaped(), result.toHtmlEscaped()));
            });
            if (m_gdbConsoleWidget) {
                connect(gdbCoord, &gridlock::GdbRankCoordinator::gdbOutputReceived, m_gdbConsoleWidget, &GdbConsoleWidget::appendGdbOutput, Qt::UniqueConnection);
                connect(gdbCoord, &gridlock::GdbRankCoordinator::commandSentToGdb, m_gdbConsoleWidget, &GdbConsoleWidget::appendGdbInput, Qt::UniqueConnection);
                connect(m_gdbConsoleWidget, &GdbConsoleWidget::completionRequested, gdbCoord, &gridlock::GdbRankCoordinator::requestConsoleCompletions, Qt::UniqueConnection);
                connect(gdbCoord, &IBackendCoordinator::consoleCompletionsReady, m_gdbConsoleWidget, &GdbConsoleWidget::onConsoleCompletionsReady, Qt::UniqueConnection);
            }
            connect(gdbCoord, &gridlock::GdbRankCoordinator::gdbOutputReceived, this, [self](int rankId, const QString& output) {
                if (!self || self->m_isShuttingDown || self->m_isClosing) return;
                if (output.contains("reason=\"signal-received\"") && output.contains("signal-name=\"SIGFPE\"")) {
                    self->setFocusedRank(rankId);
                    const auto arch = self->m_registerView ? self->m_registerView->effectiveArchitecture() : core::hpc::CpuArch::X86_64;
                    const auto ordered = self->m_registerView ? self->m_registerView->orderedRegisters() : QList<std::pair<QString, QString>>{};
                    std::optional<uint64_t> statusVal = std::nullopt;
                    for (const auto& [rn, rv] : ordered) {
                        const QString low = rn.trimmed().toLower();
                        if (low == QLatin1String("mxcsr") || low == QLatin1String("fpcr")) {
                            uint64_t parsed = 0ULL;
                            if (core::hpc::RegisterCatalog::parseScalarValue(rv, &parsed)) statusVal = parsed;
                            break;
                        }
                    }
                    const auto report = core::analyzers::FloatingPointDiagnostics::parseSigfpeStop(rankId, output, statusVal, arch, ordered);
                    if (!report.filePath.isEmpty() && report.lineNumber > 0) {
                        (void)self->openFileAtLine(report.filePath, report.lineNumber);
                    }
                    if (report.faultingLane.has_value() && self->m_registerView) {
                        self->m_registerView->highlightFaultingSimdLane(
                            report.faultingLane->registerName, report.faultingLane->laneIndex, report.exceptionSummary);
                    }
                    if (self->networkLog()) {
                        QString msg = QStringLiteral("SIGFPE (%1) on Rank %2").arg(report.exceptionSummary).arg(rankId);
                        if (!report.filePath.isEmpty() && report.lineNumber > 0) msg += QStringLiteral(" at %1:%2").arg(report.filePath).arg(report.lineNumber);
                        if (report.faultingLane.has_value()) msg += QStringLiteral(" [lane %1[%2]=%3]").arg(report.faultingLane->registerName).arg(report.faultingLane->laneIndex).arg(report.faultingLane->formattedValue);
                        self->networkLog()->appendError(msg + QLatin1Char('\n'));
                    }
                }
            });
            connect(gdbCoord, &gridlock::GdbRankCoordinator::memoryDataReady, this, [self](int rankId, qint64 beginAddress, const QString& hexContents) {
                if (!self || self->m_isShuttingDown || self->m_isClosing) return;
                if (!self->m_suppressMemViewBroadcast && self->m_memView && rankId == self->m_memView->focusedRank()) {
                    self->m_memView->setMemoryData(beginAddress, hexContents);
                    self->m_memView->setSourceModeLabel(QStringLiteral("LIVE RANK %1 (PID %2)").arg(rankId).arg(self->m_coordinator ? self->m_coordinator->pidForRank(rankId) : 0LL));
                }
            });
        }
        connect(m_coordinator, &IBackendCoordinator::programOutputReceived, this, [self](int rank, const QString& text, bool isErr) {
            if (self && !self->m_isShuttingDown && !self->m_isClosing) self->appendProgramOutput(rank, text, isErr);
        });
        if (networkLog()) {
            connect(m_coordinator, &IBackendCoordinator::targetOutputReceived, this, [self](const QString& category, const QString& output) {
                if (self && !self->m_isShuttingDown && !self->m_isClosing && self->networkLog()) self->networkLog()->appendText(category, output);
            });
        }
        connect(m_coordinator, &IBackendCoordinator::memoryRead, this, [self](int rankId, const QString& address, const QByteArray& data) {
            if (!self || self->m_isShuttingDown || self->m_isClosing) return;
            if (!self->m_suppressMemViewBroadcast && self->m_memView && rankId == self->m_memView->focusedRank()) {
                self->m_memView->setMemoryData(address, data);
                self->m_memView->setSourceModeLabel(QStringLiteral("LIVE RANK %1 (PID %2)").arg(rankId).arg(self->m_coordinator ? self->m_coordinator->pidForRank(rankId) : 0LL));
            }
        });
        connect(m_coordinator, &IBackendCoordinator::registersUpdated, this, [self](int rankId, const QJsonArray& registers) {
            if (!self || self->m_isShuttingDown || self->m_isClosing) return;
            for (const QJsonValue& rv : registers) {
                const QJsonObject ro = rv.toObject();
                const QString rn = ro.value(QStringLiteral("name")).toString().toLower(), rval = ro.value(QStringLiteral("value")).toString();
                if (rn == QStringLiteral("rip") || rn == QStringLiteral("pc")) self->m_latestStates[rankId].registers[16] = rval;
                else if (rn == QStringLiteral("rsp") || rn == QStringLiteral("sp")) self->m_latestStates[rankId].registers[7] = rval;
                else if ((rn == QStringLiteral("mxcsr") || rn == QStringLiteral("fpcr")) && self->m_registerView) {
                    uint64_t regNum = 0ULL;
                    if (core::hpc::RegisterCatalog::parseScalarValue(rval, &regNum)) {
                        const auto stArch = (rn == QStringLiteral("fpcr")) ? core::hpc::CpuArch::AArch64 : core::hpc::CpuArch::X86_64;
                        self->m_registerView->recordFtzDazSample(rankId, QStringLiteral("Rank %1").arg(rankId), regNum, stArch);
                    }
                }
            }
            if (rankId == self->m_focusedRank) {
                if (self->m_registerView) self->m_registerView->updateRegisters(registers);
                const QString pcToken = self->m_latestStates[rankId].registers.value(16).section(QLatin1Char(' '), 0, 0);
                bool ok = false;
                const uint64_t pcVal = pcToken.mid(pcToken.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(&ok, 16);
                if (ok && pcVal != 0ULL && self->m_disassemblyView) {
                    if (!self->m_disassemblyView->isHidden() && self->m_elfInspector && self->m_elfInspector->isValid() &&
                        (self->m_disassemblyView->toPlainText().isEmpty() || self->m_disassemblyView->lineForAddress(pcVal) < 0)) {
                        const QString disasm = self->m_elfInspector->disassembleRange(pcVal, 512);
                        if (!disasm.isEmpty() && self->m_disassemblyView->toPlainText() != disasm) {
                            self->m_disassemblyView->updateDisassembly(disasm, self->m_elfInspector->lastDecodedInstructions());
                        }
                    }
                    self->m_disassemblyView->setCurrentAddress(pcVal); self->m_disassemblyView->setActiveSteppingRank(rankId, pcVal);
                }
            }
        });
    }
}

/** @brief Appends live per-rank Stack/Heap and host RAM/CPU telemetry to the bottom status bar label. */
void MainWindow::refreshStatusBarMemoryTelemetry() {
    if (m_isShuttingDown || m_isClosing || !m_statusTelemetryLabel) return;
    const qint64 rankPid = (m_debugSessionActive && m_coordinator) ? m_coordinator->pidForRank(m_focusedRank) : 0;
    quint64 currentRsp = 0, stackTop = 0;
    if (rankPid > 0 && m_latestStates.count(m_focusedRank)) {
        const QString rspStr = m_latestStates[m_focusedRank].registers.value(7).section(QLatin1Char(' '), 0, 0);
        bool ok = false;
        currentRsp = rspStr.trimmed().mid(rspStr.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(&ok, 16);
        if (ok && currentRsp > 0) {
            stackTop = gridlock::core::ElfBinaryInspector::queryStackTopAddress(rankPid);
            if (stackTop == 0) stackTop = (currentRsp & ~0xfffULL) + 0x1000ULL;
        }
    }
    const auto mem = gridlock::core::ElfBinaryInspector::queryProcessMemory(rankPid, currentRsp, stackTop);
    const QString summary = gridlock::core::ElfBinaryInspector::formatStatusBarSummary(
        mem, gridlock::core::ConfigManager::instance().telemetryDisplayFormat());
    QString base = m_statusTelemetryLabel->text();
    int cutIdx = base.indexOf(QStringLiteral(" | STACK:"));
    const int idleIdx = base.indexOf(QStringLiteral(" | TARGET: IDLE"));
    if (idleIdx >= 0 && (cutIdx < 0 || idleIdx < cutIdx)) cutIdx = idleIdx;
    if (cutIdx >= 0) base = base.left(cutIdx);
    m_statusTelemetryLabel->setText(base + QStringLiteral(" | ") + summary); m_statusTelemetryLabel->setToolTip(m_statusTelemetryLabel->text());
}

/** @brief Handles application termination, cleans up sessions, and persists layout. */
void MainWindow::closeEvent(QCloseEvent* event) {
    if (m_zenModeActive) setZenMode(false);
    const bool hadModified = m_editorTabManager && m_editorTabManager->hasModifiedTabs();
    if (m_editorTabManager && !m_editorTabManager->confirmCloseAllModifiedTabs()) {
        if (event) event->ignore();
        return;
    }
    const bool interactive = QGuiApplication::platformName() != QStringLiteral("offscreen");
    if (!hadModified && interactive &&
        gridlock::core::ConfigManager::instance().confirmQuitEnabled()) {
        if (QMessageBox::question(this, QStringLiteral("Quit GridLock"), QStringLiteral("Exit GridLock?"),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) != QMessageBox::Yes) {
            if (event) event->ignore();
            return;
        }
    }
    // Begin guarded teardown: set shutdown flags immediately, remove event filter, and stop all timers.
    m_isShuttingDown = true;
    m_isClosing = true;
    if (qApp) qApp->removeEventFilter(this);
    if (m_telemetryTimer) m_telemetryTimer->stop();
    if (m_activeCompileLoop && m_activeCompileLoop->isRunning()) m_activeCompileLoop->quit();
    if (m_tutorialCompileProcess) {
        m_tutorialCompileProcess->disconnect(this);
        if (m_tutorialCompileProcess->state() != QProcess::NotRunning) { m_tutorialCompileProcess->kill(); m_tutorialCompileProcess->waitForFinished(500); }
        m_tutorialCompileProcess->deleteLater(); m_tutorialCompileProcess.clear();
    }
    if (m_buildDiagnosticsDock) m_buildDiagnosticsDock->cancelBuild();
    for (auto* t : findChildren<QTimer*>()) if (t) t->stop();
    if (m_memView && m_memView->isPoppedOut()) m_memView->setPoppedOut(false);
    if (!m_activeWorkspaceDir.isEmpty()) {
        saveSession(false);
        if (m_differentialGrid) {
            auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
            ps.watchExpressions = m_differentialGrid->getWatchExpressions();
            gridlock::core::ConfigManager::instance().saveProjectSettings(ps);
        }
    } else if (!m_loadedBinaryPath.isEmpty()) {
        gridlock::core::ConfigManager::instance().recordRecentSession(m_loadedBinaryPath);
    }
    gridlock::core::ThemeManager::instance().savePersistedTheme();
    const bool persistLayout = interactive || property("gl_persist_window_state").toBool() ||
                               (qApp && qApp->property("gl_persist_window_state").toBool());
    if (persistLayout) {
        QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
        settings.setValue(QStringLiteral("MainWindow/Geometry_v9"), saveGeometry());
        settings.setValue(QStringLiteral("MainWindow/State_v9"), saveState());
        settings.setValue(QStringLiteral("MainWindow/Perspective_v9"), workspacePerspectiveToString(m_workspacePerspective));
        settings.setValue(QStringLiteral("MainWindow/DisassemblySplitPinned_v9"), m_disassemblySplitPinned);
        const int disOri = !m_disassemblySplitOrientationOverride.has_value() ? 0 : (*m_disassemblySplitOrientationOverride == Qt::Horizontal ? 1 : 2);
        settings.setValue(QStringLiteral("MainWindow/DisassemblySplitOrientation_v9"), disOri);
        settings.setValue(QStringLiteral("MainWindow/BottomRailGroup_v9"), m_activeBottomToolGroup);
        settings.setValue(QStringLiteral("MainWindow/BottomActiveTab_v9"),
                          (m_bottomTabs && m_bottomTabs->currentWidget()) ? effectiveTabObjectName(m_bottomTabs->currentWidget()) : QString());
        QStringList floatingDocks;
        for (QDockWidget* dock : findChildren<QDockWidget*>()) {
            if (!dock || dock->objectName().isEmpty() || dock->objectName() == QLatin1String("ExecutionControlDock")) continue;
            if (!dock->isHidden() && isDockFloating(dock)) {
                floatingDocks.append(dock->objectName());
                settings.setValue(QStringLiteral("MainWindow/FloatingDockRect_v9_") + dock->objectName(), dock->geometry());
            } else {
                settings.remove(QStringLiteral("MainWindow/FloatingDockRect_v9_") + dock->objectName());
            }
        }
        settings.setValue(QStringLiteral("MainWindow/FloatingDocks_v9"), floatingDocks);
        for (auto* splitter : findChildren<QSplitter*>())
            if (!splitter->objectName().isEmpty()) settings.setValue(QStringLiteral("MainWindow/Splitter_v9_") + splitter->objectName(), splitter->saveState());
        settings.sync();
    }
    if (interactive) { gridlock::core::utils::BufferRecoveryJournal journal; journal.markCleanShutdown(); }
    shutdownActiveSessionSync();
    if (m_terminalDock) m_terminalDock->shutdownTerminalSession();
    if (m_editorTabManager) QObject::disconnect(m_editorTabManager, nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::ClangdLspClient::instance(), nullptr, this, nullptr);
    gridlock::core::ClangdLspClient::instance().shutdown();
    QThreadPool::globalInstance()->waitForDone(500);
    if (event) QMainWindow::closeEvent(event);
}

/** @brief Clamps the restored window rectangle onto intersecting QGuiApplication::screens() availableGeometry(). */
void MainWindow::clampGeometryToAvailableScreens() {
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (screens.isEmpty()) return;
    const QRect fg = geometry();
    QScreen* bestScreen = nullptr;
    qint64 bestOverlapArea = 0;
    for (QScreen* scr : screens) {
        if (!scr) continue;
        const QRect inter = fg.intersected(scr->availableGeometry());
        const qint64 area = inter.isValid() ? static_cast<qint64>(inter.width()) * inter.height() : 0;
        if (area > bestOverlapArea) {
            bestOverlapArea = area;
            bestScreen = scr;
        }
    }
    QScreen* target = bestScreen ? bestScreen : QGuiApplication::primaryScreen();
    if (!target) return;
    const QRect avail = target->availableGeometry();
    if (!avail.isValid() || avail.isEmpty()) return;
    const QRect inter = fg.intersected(avail);
    const bool visibleEnough = inter.isValid() && inter.width() >= (std::min)(120, fg.width()) &&
                               inter.height() >= (std::min)(60, fg.height()) &&
                               fg.left() >= avail.left() - 32 && fg.top() >= avail.top() - 32 &&
                               fg.top() <= avail.bottom() - 40;
    if (!visibleEnough) {
        const int newW = std::clamp(width(), (std::min)(800, avail.width()), avail.width());
        const int newH = std::clamp(height(), (std::min)(600, avail.height()), avail.height());
        const int newX = std::clamp(x(), avail.left(), (std::max)(avail.left(), avail.right() - newW + 1));
        const int newY = std::clamp(y(), avail.top(), (std::max)(avail.top(), avail.bottom() - newH + 1));
        setGeometry(newX, newY, newW, newH);
    }
}

/** @brief Intercepts global dynamic properties, dialog polish/show hooks, Double-Shift, and IDE keybindings. */
bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (m_isShuttingDown || m_isClosing) return QMainWindow::eventFilter(watched, event);
    if (watched == qApp && event->type() == QEvent::DynamicPropertyChange) {
        const auto* dp = static_cast<QDynamicPropertyChangeEvent*>(event);
        if (dp->propertyName() == QByteArrayLiteral("gridlock_debugger_engine")) syncCoordinatorWithConfig();
        else if (dp->propertyName() == QByteArrayLiteral("gridlock_disasm_prefs_rev")) syncDisassemblyDecompilerVisibility(true);
        else if (dp->propertyName() == QByteArrayLiteral("gridlock_editor_highlight_rev") && m_editorTabManager) m_editorTabManager->rehighlightAllTabs();
        else if (dp->propertyName() == QByteArrayLiteral("gridlock_vim_mode_rev")) syncVimModeAcrossWorkspace();
        else if (dp->propertyName() == QByteArrayLiteral("gridlock_reduced_motion_rev")) propagateThemeToAllWidgets();
    }
    if (event->type() == QEvent::Show || event->type() == QEvent::Polish) {
        if (auto* sv = qobject_cast<SourceCodeView*>(watched)) bindSourceViewGraphSignals(this, sv);
        if (auto* fd = qobject_cast<QFileDialog*>(watched))
            FileDialogHelper::configureFileDialog(fd, !m_activeWorkspaceDir.isEmpty() ? m_activeWorkspaceDir : (m_projectExplorerWidget ? m_projectExplorerWidget->rootPath() : QString()));
        if (auto* psPre = qobject_cast<ProjectSettingsDialog*>(watched)) {
            if (m_terminalDock) m_terminalDock->ensureShellStarted();
            if (!psPre->property("_glWd").toBool()) {
                psPre->setProperty("_glWd", true);
                connect(psPre, &QDialog::accepted, this, [this]() {
                    if (m_terminalDock) m_terminalDock->setWorkingDirectory(QString::fromStdString(gridlock::core::ConfigManager::instance().projectSettings().workingDirectory));
                    if (!m_activeWorkspaceDir.isEmpty()) saveSession(false);
                });
            }
        }
        if (event->type() == QEvent::Show) {
            if (watched == this) {
                syncDockHeaderVisibility();
                QTimer::singleShot(0, this, &MainWindow::syncDockHeaderVisibility);
            }
            if (qobject_cast<PointerGraphDialog*>(watched) || qobject_cast<ArrayPlotDialog*>(watched)) refreshDialogCompleters(this);
            if (auto* prefs = qobject_cast<PreferencesDialog*>(watched)) {
                gridlock::core::ShortcutManager::instance().syncMenuActionsFromMainWindow();
                if (prefs->keybindingsPage()) prefs->keybindingsPage()->refreshBindings();
                connect(prefs, &PreferencesDialog::preferencesChanged, this, &MainWindow::propagateThemeToAllWidgets, Qt::UniqueConnection);
                connect(prefs, &PreferencesDialog::preferencesChanged, this, &MainWindow::syncCoordinatorWithConfig, Qt::UniqueConnection);
                connect(prefs, &PreferencesDialog::preferencesChanged, this, &MainWindow::syncVcsStatusConfig, Qt::UniqueConnection);
                connect(prefs, &PreferencesDialog::preferencesChanged, this, qOverload<>(&MainWindow::syncDisassemblyDecompilerVisibility), Qt::UniqueConnection);
                if (m_editorTabManager) connect(prefs, &PreferencesDialog::preferencesChanged, m_editorTabManager, &EditorTabManager::rehighlightAllTabs, Qt::UniqueConnection);
            }
        }
    }
    if (watched == m_statusTelemetryLabel && (event->type() == QEvent::Paint || event->type() == QEvent::Show) &&
        m_statusTelemetryLabel && !m_statusTelemetryLabel->text().contains(QStringLiteral("CPU:"))) refreshStatusBarMemoryTelemetry();
    if (handleDockHeaderEvent(watched, event)) return true;
    if (event->type() == QEvent::Resize)
        if (auto* dock = qobject_cast<QDockWidget*>(watched); dock && dock->parentWidget() == this && !dock->isFloating() && dock->width() > 155 && dock->height() > 155)
            for (QDockWidget* sib : tabifiedDockWidgets(dock)) if (sib && !sib->isFloating() && sib->size() != dock->size()) sib->resize(dock->size());
    if (event->type() == QEvent::MouseButtonPress) { m_bareShiftArmed = false; m_lastBareShiftReleaseMs = 0; }
    // Detect bare Double-Shift (<= 350 ms, no intervening keys/modifiers) to open Search Everywhere in All mode.
    if (watched && watched->isWidgetType() && event->type() == QEvent::KeyRelease) {
        if (auto* ke = static_cast<QKeyEvent*>(event); !ke->isAutoRepeat() && ke->key() == Qt::Key_Shift && m_bareShiftArmed) {
            m_bareShiftArmed = false; const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
            if (m_lastBareShiftReleaseMs > 0 && (nowMs - m_lastBareShiftReleaseMs) <= 350 && isVisible() &&
                !QApplication::activeModalWidget() && (!m_commandPaletteDialog || !m_commandPaletteDialog->isVisible())) {
                m_lastBareShiftReleaseMs = 0; openSearchEverywhere(0); return true;
            }
            m_lastBareShiftReleaseMs = nowMs;
        }
    }
    if (event->type() == QEvent::KeyPress) {
        auto* watchedWidget = qobject_cast<QWidget*>(watched);
        if (QApplication::activeModalWidget() != nullptr || !watchedWidget || watchedWidget->window() != this) {
            m_bareShiftArmed = false; m_lastBareShiftReleaseMs = 0;
            return QMainWindow::eventFilter(watched, event);
        }
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Escape && ke->modifiers() == Qt::NoModifier && shouldEscapeExitZenMode()) {
            setZenMode(false);
            return true;
        }
        const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
        if (!ke->isAutoRepeat()) {
            if (ke->key() == Qt::Key_Shift && (mods & ~Qt::ShiftModifier) == 0) m_bareShiftArmed = true;
            else { m_bareShiftArmed = false; m_lastBareShiftReleaseMs = 0; }
        }
        const bool inTerminal = m_terminalDock && (watchedWidget == m_terminalDock || m_terminalDock->isAncestorOf(watchedWidget));
        if (inTerminal && mods == Qt::ControlModifier && ke->key() >= Qt::Key_A && ke->key() <= Qt::Key_Z)
            return QMainWindow::eventFilter(watched, event);
        const auto isRecorder = [](const QObject* obj) {
            return obj && (obj->inherits("QKeySequenceEdit") || obj->inherits("KeySequenceRecorderWidget") || obj->inherits("gridlock::ui::KeySequenceRecorderWidget"));
        };
        if (isRecorder(watched) || isRecorder(watchedWidget->parent())) return false;
        const QKeySequence pressed(ke->key() | mods);
        auto matchesAct = [this, &pressed](const QString& objName, const QKeySequence& fallback) {
            if (pressed.isEmpty()) return false;
            if (auto* a = findChild<QAction*>(objName)) return !a->shortcut().isEmpty() && a->shortcut() == pressed;
            return !fallback.isEmpty() && fallback == pressed;
        };
        if (matchesAct(QStringLiteral("actionPauseAllRanks"), QKeySequence(Qt::Key_F6))) { pauseAllRanksWorkflow(); return true; }
        if (matchesAct(QStringLiteral("actionCommandPalette"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P))) { openCommandPalette(QStringLiteral(">")); return true; }
        if (matchesAct(QStringLiteral("actionGoToSymbol"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O))) { openCommandPalette(QStringLiteral("@")); return true; }
        if (matchesAct(QStringLiteral("actionExecutionControlCenter"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B))) { openExecutionControlCenter(); return true; }
        if (matchesAct(QStringLiteral("actionSplitEditorRight"), QKeySequence(Qt::CTRL | Qt::Key_Backslash))) { if (m_editorTabManager) m_editorTabManager->splitEditor(Qt::Horizontal); return true; }
        if (matchesAct(QStringLiteral("actionAttachProcess"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_P))) { attachToProcessWorkflow(); return true; }
        if (matchesAct(QStringLiteral("actionProgrammerCalculator"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C))) { openProgrammerCalculator(); return true; }
        if (matchesAct(QStringLiteral("actionSignalsAndCatchpoints"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S))) { openSignalsAndCatchpoints(); return true; }
        if (matchesAct(QStringLiteral("actionQuickOpen"), QKeySequence(Qt::CTRL | Qt::Key_P)) && (!m_commandPaletteDialog || !m_commandPaletteDialog->isVisible())) { openCommandPalette(QString()); return true; }
        if (watched && !watched->inherits("QKeySequenceEdit") && (!watched->parent() || !watched->parent()->inherits("QKeySequenceEdit")) &&
            matchesAct(QStringLiteral("actionFindInView"), QKeySequence(Qt::CTRL | Qt::Key_F)) && triggerEditMenuAction(QStringLiteral("Find in View"))) return true;
        if (gridlock::core::ShortcutManager::instance().handleKeyPress(watched, ke)) return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::resetForTestReuse(int width, int height) {
    stopNonDebugRunProcess();
    if (m_coordinator) stopTargetWorkflow();
    setCoordinator(nullptr);

    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString repoRoot = QFileInfo::exists(QStringLiteral("meson.build"))
                                 ? QDir::currentPath()
                                 : QDir(QStringLiteral("..")).absolutePath();
    cfg.setWorkspace(repoRoot);
    cfg.setDebuggerEngine(QStringLiteral("gdb"));
    gridlock::core::ProjectSettings cleanPs;
    cleanPs.mpiRanks = 8;
    cfg.saveProjectSettings(cleanPs);

    m_isClosing = false;
    m_isShuttingDown = false;
    m_previewFixtureOnly = false;
    m_useRealBinaryTarget = false;
    m_debugSessionActive = false;
    m_remoteAttachSession = false;
    m_attachingSlurmJob = false;
    m_stopAtMainOnLaunch = true;
    m_stopAtMainExplicit = false;
    m_sessionRestoredEmptyBps = false;
    m_showingDecompilerFallback = false;
    m_forceDecompilerFallback = false;
    m_activeWorkspaceDir.clear();
    m_loadedBinaryPath.clear();
    setElfInspector(nullptr);
    m_dynamicLineToAddress.clear();
    m_dynamicAddressToLine.clear();
    m_dwarfLineToAddress.clear();
    m_dwarfAddressToLine.clear();
    m_rankLoopCounter.clear();
    m_latestStates.clear();
    m_cachedStackFrames.clear();
    m_cachedThreads.clear();
    m_selectedFrameLevel.clear();
    m_breakpointRankMeta.clear();
    m_persistentBreakpoints.clear();
    m_seekHistory.clear();
    m_seekHistoryIndex = -1;
    m_customRankSubsetSpec.clear();
    m_currentSeekOrPc = QStringLiteral("0x00000000");
    m_currentTargetState = QStringLiteral("IDLE");

    if (qApp) {
        qApp->removeEventFilter(this);
        qApp->installEventFilter(this);
    }
    bindShortcutManagerHooks();
    syncCoordinatorWithConfig();

    if (m_pluginManager) m_pluginManager->unloadAll();
    rebuildToolsPluginsMenu();
    if (auto* b = findChild<QWidget*>(QStringLiteral("mainWindowPluginRestartBanner"))) b->hide();

    for (QDialog* d : findChildren<QDialog*>()) {
        if (d && d->isVisible()) d->close();
    }
    if (m_bottomConsoleMaximized) toggleMaximizeBottomConsole();
    redockAllFloatingPanels();
    if (auto* ecc = findChild<QDockWidget*>(QStringLiteral("ExecutionControlDock"))) { ecc->setFloating(true); ecc->resize(960, 660); ecc->setProperty("gl_exec_positioned", false); ecc->hide(); }
    if (m_disassemblySplitPinned) toggleDisassemblySplit();
    m_disassemblySplitOrientationOverride.reset();

    populateDefaultShowcaseTargets();
    if (m_launchOptionsArgsEdit) m_launchOptionsArgsEdit->clear();
    if (m_launchOptionsWorkDirEdit) m_launchOptionsWorkDirEdit->clear();
    if (m_launchOptionsStopAtMainCheck) m_launchOptionsStopAtMainCheck->setChecked(true);
    if (m_rankCountSpin) m_rankCountSpin->setValue(8);
    setExecutionScopeAllRanks(false);
    setFocusedRank(0);

    if (m_editorTabManager) {
        m_editorTabManager->setUnsavedPromptHandler(nullptr);
        for (auto* sv : m_editorTabManager->openViews()) {
            if (sv) sv->setModified(false);
        }
        if (m_editorTabManager->isSplitActive()) m_editorTabManager->closeSplit();
        m_editorTabManager->clearAllTabs();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    if (m_buildDiagnosticsDock) {
        m_buildDiagnosticsDock->cancelBuild();
        m_buildDiagnosticsDock->clearDiagnostics();
        updateBuildTabTitle();
    }
    if (m_differentialGrid) m_differentialGrid->clearWatches();
    if (m_variablesDockWidget) m_variablesDockWidget->clear();
    if (m_registerView) m_registerView->clearRegisters();
    if (m_callStackDockWidget) m_callStackDockWidget->clearFrames();
    if (m_memView) m_memView->clear();
    if (m_mpiDiagnosticsWidget) m_mpiDiagnosticsWidget->clear();
    if (auto* nl = networkLog()) nl->clear();
    if (m_serverRackView) m_serverRackView->setSessionIdle(8);
    if (m_disassemblyView) {
        m_disassemblyView->setSplitGraphDecompilerMode(false);
        m_disassemblyView->setDecompilerMode(false);
        m_disassemblyView->setGraphMode(false);
    }
    if (m_symbolsDockWidget) {
        m_symbolsDockWidget->setSymbols({});
        m_symbolsDockWidget->setStrings({});
        m_symbolsDockWidget->setStringsMode(false);
    }
    if (m_projectExplorerWidget) {
        m_projectExplorerWidget->setSymbolsMode(false);
        m_projectExplorerWidget->setVisible(true);
        if (m_projectExplorerWidget->rootPath() != repoRoot) m_projectExplorerWidget->setRootPath(repoRoot);
    }

    const QString initialSource = resolveTutorialTarget(QStringLiteral("tutorial/inspection_demo.cpp"));
    if (QFileInfo::exists(initialSource)) loadSourceFile(initialSource);
    bindSourceViewGraphSignals(this, sourceCodeView());
    rebuildDynamicSourceLineMap();
    if (auto* sv = sourceCodeView()) {
        sv->setBreakpoints({});
        sv->highlightExecutionLine(-1);
        sv->setInlineVariableValues({});
    }

    setWorkspacePerspective(QStringLiteral("Source"));
    selectBottomToolGroup(QStringLiteral("Debug"));
    if (m_bottomTabs && m_buildDiagnosticsDock) m_bottomTabs->setCurrentWidget(m_buildDiagnosticsDock);
    if (auto* bottomContainer = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) bottomContainer->setVisible(true);
    applyPreferredScreenRouting(QString(), false);
    updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("IDLE"));
    refreshStatusBarMemoryTelemetry();
    updateDebugToolbarState();
    resize(width, height);
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (!m_initialShowLayoutEnforced) {
        m_initialShowLayoutEnforced = true;
        if (m_editorViewMode == EditorViewMode::SourceOnly && !m_disassemblySplitPinned) {
            setEditorViewMode(EditorViewMode::SourceOnly);
        }
    }
}

}  // namespace gridlock::ui
