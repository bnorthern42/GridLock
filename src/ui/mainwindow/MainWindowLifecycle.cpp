/**
 * @file MainWindowLifecycle.cpp
 * @brief Coordinator binding, session teardown, global event filtering, and telemetry for MainWindow.
 *
 * Implements backend coordinator signal wiring, preview fixture seeding, live status-bar
 * memory telemetry, graceful closeEvent() session/geometry persistence and synchronous
 * debugger/MPI/LSP reaping, and Double-Shift / global shortcut event filtering.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "DockOwnershipGuard.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../views/memory/MemoryRankDiffCoordinator.hpp"
#include "../../core/analyzers/FloatingPointDiagnostics.hpp"
#include "../../core/execution_control/CheckpointManager.hpp"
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
#include <QStandardPaths>
#include <QStatusBar>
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
#include "../../core/config/InitLuaLoader.hpp"
#include "../../core/editor/SnippetRegistry.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../../core/managers/ThemeImporter.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../input/KeyChordDispatcher.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../../core/mcp/McpServerHost.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/lsp/ClangdLspClient.hpp"
#include "../../core/lsp/FortlsLspClient.hpp"
#include "../../core/lsp/LspClientRegistry.hpp"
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
    m_state->debug.previewFixtureOnly = true;
    m_state->debug.useRealBinaryTarget = false;
    if (m_state->zen.workspacePerspective == WorkspacePerspective::Source) setWorkspacePerspective(QStringLiteral("Code"));
    syncRankCountChrome(8);
    if (SymbolsDockWidget* symDock = m_state->lazyRegistry->ensureSymbolsDockWidget()) {
        symDock->seedDefaultSymbols();
        symDock->seedDefaultStrings();
    }
    if (DisassemblyView* dv = m_state->lazyRegistry->ensureDisassemblyView()) dv->loadSampleDisassembly();
    if (RegisterView* rv = m_state->lazyRegistry->ensureRegisterView()) rv->seedPreviewRegisters();
    if (MpiDiagnosticsWidget* mpi = m_state->lazyRegistry->ensureMpiDiagnosticsWidget()) mpi->populateDefaultRankTelemetry();
    if (MemView* mv = m_state->lazyRegistry->ensureMemView()) {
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
        m_state->debug.latestStates[i] = st;
    }
    if (ServerRackView* rack = m_state->lazyRegistry->ensureServerRackView()) {
        rack->updateRanks(fixtureRanks);
    } else if (m_state->chrome.disassemblyView) {
        QHash<int, uint64_t> pcs{{0, 0x00401120ULL}, {1, 0x00401155ULL}};
        for (int i = 2; i < 8; ++i) pcs.insert(i, 0x00401157ULL);
        m_state->chrome.disassemblyView->setRankAddresses(pcs);
    }
    // Seed stack-frame local variables into VariableTreeModel when empty so Variables tab displays 10+ rows.
    if (m_state->chrome.variablesDockWidget) {
        if (auto* varModel = m_state->chrome.variablesDockWidget->findChild<gridlock::VariableTreeModel*>()) {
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
    if (m_state->debug.coordinator == coord) {
        if (m_state->debug.coordinator) {
            if (m_state->debug.coordinator->processCount() > 0) {
                m_state->debug.debugSessionActive = true;
                if (m_state->chrome.expressionEvaluatorWidget) {
                    m_state->chrome.expressionEvaluatorWidget->setAvailableRankCount(m_state->debug.coordinator->processCount());
                }
            }
            if (!m_state->debug.isShuttingDown && !m_state->debug.isClosing) {
                updateDebugToolbarState();
                syncExecutionScopeUi();
            }
            if (m_state->dialogs.arrayPlotDialog) m_state->dialogs.arrayPlotDialog->setCoordinator(m_state->debug.coordinator);
            if (m_state->dialogs.pointerGraphDialog) m_state->dialogs.pointerGraphDialog->setCoordinator(m_state->debug.coordinator);
            if (m_state->dialogs.signalCatchpointDialog) m_state->dialogs.signalCatchpointDialog->setCoordinator(m_state->debug.coordinator);
            if (m_state->dialogs.checkpointDialog) m_state->dialogs.checkpointDialog->setCoordinator(m_state->debug.coordinator);
            if (m_state->chrome.memDiffCoordinator) m_state->chrome.memDiffCoordinator->setBackendCoordinator(m_state->debug.coordinator);
        }
        return;
    }
    if (m_state->debug.deadlockAnalyzer) { delete m_state->debug.deadlockAnalyzer; m_state->debug.deadlockAnalyzer = nullptr; }
    if (m_state->debug.collectiveAnalyzer) { delete m_state->debug.collectiveAnalyzer; m_state->debug.collectiveAnalyzer = nullptr; }
    teardownMpiQueueRoutes();
    if (m_state->debug.pluginManager && m_state->debug.pluginManager->hostBridge()) m_state->debug.pluginManager->hostBridge()->setCollectiveAnalyzer(nullptr);
    if (m_state->debug.coordinator) {
        QObject::disconnect(m_state->debug.tbreakHitConn);
        m_state->debug.tbreakHitConn = {};
        m_state->debug.coordinator->setProperty("gl_inline_eval_bound", false);
        for (QObject* child : {static_cast<QObject*>(this), static_cast<QObject*>(m_state->chrome.variablesDockWidget), static_cast<QObject*>(m_state->chrome.callStackDockWidget),
                               static_cast<QObject*>(m_state->chrome.disassemblyView), static_cast<QObject*>(m_state->chrome.memView), static_cast<QObject*>(m_state->chrome.registerView),
                               static_cast<QObject*>(m_state->chrome.differentialGrid), static_cast<QObject*>(m_state->dialogs.arrayPlotDialog), static_cast<QObject*>(m_state->dialogs.pointerGraphDialog),
                               static_cast<QObject*>(m_state->chrome.gdbConsoleWidget), static_cast<QObject*>(m_state->chrome.expressionEvaluatorWidget),
                               static_cast<QObject*>(m_state->dialogs.signalCatchpointDialog), static_cast<QObject*>(m_state->dialogs.checkpointDialog),
                               static_cast<QObject*>(m_state->chrome.executionControlDock),
                               static_cast<QObject*>(networkLog())}) {
            if (child) {
                QObject::disconnect(m_state->debug.coordinator, nullptr, child, nullptr);
                QObject::disconnect(child, nullptr, m_state->debug.coordinator, nullptr);
            }
        }
    }
    m_state->debug.coordinator = coord;
    if (m_state->chrome.memDiffCoordinator) m_state->chrome.memDiffCoordinator->setBackendCoordinator(m_state->debug.coordinator);
    gridlock::core::execution::CheckpointManager::instance().setCoordinator(m_state->debug.coordinator);
    if (m_state->debug.coordinator) {
        connect(m_state->debug.coordinator, &QObject::destroyed, this, [this, coord](QObject*) {
            if (m_state->debug.coordinator == coord) {
                m_state->debug.coordinator = nullptr;
                if (m_state->chrome.memDiffCoordinator) m_state->chrome.memDiffCoordinator->setBackendCoordinator(nullptr);
            }
            if (gridlock::core::execution::CheckpointManager::instance().coordinator() == coord) {
                gridlock::core::execution::CheckpointManager::instance().setCoordinator(nullptr);
            }
        });
    }
    if (!m_state->debug.coordinator) m_state->debug.debugSessionActive = false;
    else if (m_state->debug.coordinator->processCount() > 0) m_state->debug.debugSessionActive = true;
    if (!m_state->debug.isShuttingDown && !m_state->debug.isClosing) { updateDebugToolbarState(); syncExecutionScopeUi(); }
    const QPointer<MainWindow> self(this);

    if (m_state->debug.coordinator) {
        connect(m_state->debug.coordinator, &IBackendCoordinator::sessionStateChanged, this, [self](BackendSessionState state) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            if (state == BackendSessionState::Disconnected) {
                self->m_state->debug.debugSessionActive = false; self->updateDebugToolbarState();
                self->updateStatusTelemetry(QString(), QStringLiteral("IDLE"));
            } else if (state == BackendSessionState::Launching) { self->updateStatusTelemetry(QString(), QStringLiteral("LAUNCHING"));
            } else if (state == BackendSessionState::Queued) { self->updateStatusTelemetry(QString(), QStringLiteral("QUEUED"));
            } else if (state == BackendSessionState::Running) { self->updateStatusTelemetry(QString(), QStringLiteral("RUNNING"));
            } else if (state == BackendSessionState::Paused) { self->updateStatusTelemetry(QString(), QStringLiteral("PAUSED")); }
        });
    }

    // Forward the new coordinator (or nullptr) to all persistent docks and modeless inspection dialogs.
    if (m_state->chrome.variablesDockWidget) m_state->chrome.variablesDockWidget->setCoordinator(m_state->debug.coordinator);
    if (m_state->dialogs.arrayPlotDialog) m_state->dialogs.arrayPlotDialog->setCoordinator(m_state->debug.coordinator);
    if (m_state->dialogs.pointerGraphDialog) m_state->dialogs.pointerGraphDialog->setCoordinator(m_state->debug.coordinator);
    if (m_state->dialogs.signalCatchpointDialog) m_state->dialogs.signalCatchpointDialog->setCoordinator(m_state->debug.coordinator);
    if (m_state->dialogs.checkpointDialog) m_state->dialogs.checkpointDialog->setCoordinator(m_state->debug.coordinator);
    if (m_state->chrome.executionControlDock) {
        m_state->chrome.executionControlDock->setCoordinator(m_state->debug.coordinator);
        const auto kind = m_state->debug.coordinator
                              ? m_state->debug.coordinator->backendKind()
                              : gridlock::core::execution::DebuggerBackendKind::GdbMi3;
        m_state->chrome.executionControlDock->setBackendAndRankSummary(
            kind, m_state->debug.coordinator ? m_state->debug.coordinator->processCount() : 0);
    }
    if (m_state->chrome.expressionEvaluatorWidget && m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0)
        m_state->chrome.expressionEvaluatorWidget->setAvailableRankCount(m_state->debug.coordinator->processCount());
    if (m_state->debug.coordinator) {
        connect(m_state->debug.coordinator, &IBackendCoordinator::rankStateChanged, this, [self](int rankId, const RankState& st) {
            if (self && !self->m_state->debug.isShuttingDown && !self->m_state->debug.isClosing) self->onRankStateChanged(rankId, st);
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::localsUpdated, this, [self](int rankId, const QJsonArray& locals) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            if (rankId == self->m_state->debug.focusedRank && self->m_state->chrome.variablesDockWidget) self->m_state->chrome.variablesDockWidget->applyLocalsForRank(rankId, locals);
        });
    }

    // Bind coordinator execution, call-stack, console REPL, watchpoints, and deadlock routes.
    if (m_state->debug.coordinator) {
        if (m_state->chrome.expressionEvaluatorWidget)
            connect(m_state->debug.coordinator, &IBackendCoordinator::expressionEvaluated, m_state->chrome.expressionEvaluatorWidget, &ExpressionEvaluatorWidget::appendResult, Qt::UniqueConnection);
        connect(m_state->debug.coordinator, &IBackendCoordinator::expressionEvaluated, this,
                [self](int rankId, const QString& expr, const QString& val) {
                    if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
                    if (!self->m_state->chrome.differentialGrid || rankId < 0) return;
                    const std::string exprStd = expr.toStdString();
                    const auto watches = self->m_state->chrome.differentialGrid->getWatchExpressions();
                    if (std::find(watches.begin(), watches.end(), exprStd) == watches.end()) return;
                    auto& st = self->m_state->debug.latestStates[rankId];
                    st.rankId = rankId;
                    st.variableWatches[expr] = val;
                    self->m_state->chrome.differentialGrid->setVariableData(rankId, st.variableWatches);
                });
        connect(m_state->debug.coordinator, &IBackendCoordinator::sessionErrorOccurred, this, [self](const QString& errMsg) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            if (self->m_state->debug.debugSessionActive) self->stopTargetWorkflow();
            self->appendProgramOutput(-1, QStringLiteral("[Session Error] %1").arg(errMsg), true); self->flushProgramOutputBatch();
            self->updateStatusTelemetry(QStringLiteral("0x00000000"), QStringLiteral("ATTACH / LAUNCH FAILED"));
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::rankProcessCrashed, this,
                [self](int rankId, const QString& reason) {
                    if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
                    if (self->m_state->chrome.mpiDiagnosticsWidget) self->m_state->chrome.mpiDiagnosticsWidget->onRankProcessCrashed(rankId, reason);
                    self->appendProgramOutput(rankId, QStringLiteral("[GDB Crash] %1").arg(reason), true);
                    self->flushProgramOutputBatch();
                });
        bindCallStackCoordinatorRoutes();
        bindConsoleAndWatchpointRoutes();
        connect(m_state->debug.coordinator, &IBackendCoordinator::breakpointResolved,
                this, &MainWindow::onBackendBreakpointResolved, Qt::UniqueConnection);
        m_state->debug.deadlockAnalyzer = new gridlock::core::DeadlockAnalyzer(m_state->debug.coordinator, this);
        m_state->debug.collectiveAnalyzer = new gridlock::core::MpiCollectiveAnalyzer(m_state->debug.coordinator, this);
        bindMpiQueueRoutes();
        if (m_state->debug.mcpServerHost && m_state->debug.mcpServerHost->isSseRunning()) {
            m_state->debug.mcpServerHost->setCoordinator(m_state->debug.coordinator);
            m_state->debug.mcpServerHost->setAnalyzers(m_state->debug.deadlockAnalyzer, m_state->debug.collectiveAnalyzer, m_state->debug.queueAnalyzer);
        }
        if (m_state->debug.pluginManager && m_state->debug.pluginManager->hostBridge()) {
            m_state->debug.pluginManager->hostBridge()->setCollectiveAnalyzer(m_state->debug.collectiveAnalyzer);
        }
        connect(m_state->debug.collectiveAnalyzer, &gridlock::core::MpiCollectiveAnalyzer::collectiveAlignmentUpdated,
                this, [self]() {
                    if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing || !self->m_state->debug.collectiveAnalyzer) return;
                    const auto states = self->m_state->debug.collectiveAnalyzer->rankStates();
                    if (self->m_state->chrome.serverRackView) {
                        for (const auto& cs : states) {
                            self->m_state->chrome.serverRackView->setRankCollectiveState(cs.rank, cs);
                        }
                    }
                    const auto groups = self->m_state->debug.collectiveAnalyzer->alignmentGroups();
                    const bool mismatch = self->m_state->debug.collectiveAnalyzer->hasCollectiveMismatch();
                    if (self->m_state->chrome.mpiDiagnosticsWidget && self->m_state->chrome.mpiDiagnosticsWidget->collectiveAlignmentWidget()) {
                        self->m_state->chrome.mpiDiagnosticsWidget->collectiveAlignmentWidget()->updateGroups(groups, mismatch);
                    }
                    if (self->m_state->chrome.rackCollectiveWidget) {
                        self->m_state->chrome.rackCollectiveWidget->updateGroups(groups, mismatch);
                        self->m_state->chrome.rackCollectiveWidget->setVisible(
                            !groups.isEmpty() ||
                            self->m_state->chrome.rackCollectiveWidget->semanticFindingCount() > 0 ||
                            self->m_state->chrome.rackCollectiveWidget->lateRankId() >= 0);
                    }
                    if (mismatch) {
                        if (auto* rackDock = self->findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
                            rackDock && !rackDock->isHidden() && !self->isDockFloating(rackDock)) {
                            rackDock->raise();
                        }
                    }
                });
        if (m_state->chrome.mpiDiagnosticsWidget) {
            connect(m_state->debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected, m_state->chrome.mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onDeadlockDetected, Qt::UniqueConnection);
            connect(m_state->debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankCleared, m_state->chrome.mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankCleared, Qt::UniqueConnection);
            connect(m_state->debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankFinalizingDetected, m_state->chrome.mpiDiagnosticsWidget, &MpiDiagnosticsWidget::onRankFinalizing, Qt::UniqueConnection);
        } else {
            connect(m_state->debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected, this, [self](const gridlock::core::DeadlockInfo& info) {
                if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing || self->m_state->chrome.mpiDiagnosticsWidget) return;
                if (MpiDiagnosticsWidget* mpi = self->m_state->lazyRegistry->ensureMpiDiagnosticsWidget()) mpi->onDeadlockDetected(info);
            });
        }
        connect(m_state->debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::rankFinalizingDetected, this,
                [self](int rankId, const QString& primitive, const QString& file, int line) {
                    if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
                    RankState rs = self->m_state->debug.latestStates.contains(rankId) ? self->m_state->debug.latestStates[rankId] : RankState{};
                    if (rs.isExited()) return;
                    rs.rankId = rankId;
                    rs.setExecutionState(RankExecutionState::Finalizing);
                    rs.currentFunction = primitive.isEmpty() ? QStringLiteral("MPI_Finalize") : primitive;
                    if (!file.isEmpty() && line > 0) { rs.currentFile = file; rs.currentLine = line; }
                    if (self->m_state->debug.deadlockAnalyzer) {
                        if (const auto anchor = self->m_state->debug.deadlockAnalyzer->finalizingAnchorFrame(rankId); anchor.has_value()) {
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
                    if (rs.userAnchorAddress == 0ULL && self->m_state->debug.elfInspector && self->m_state->debug.elfInspector->isValid() &&
                        !rs.userAnchorFile.isEmpty() && rs.userAnchorLine > 0) {
                        rs.userAnchorAddress = self->m_state->debug.elfInspector->sourceLocationToAddress(rs.userAnchorFile, rs.userAnchorLine);
                    }
                    self->m_state->debug.latestStates[rankId] = rs;
                    if (self->m_state->chrome.serverRackView) self->m_state->chrome.serverRackView->updateRankState(rankId, rs);
                    if (self->m_state->debug.pluginManager && self->m_state->debug.pluginManager->hostBridge()) {
                        self->m_state->debug.pluginManager->hostBridge()->autocmdDispatcher()->dispatchFinalizeDetected(
                            static_cast<int32_t>(rankId), rs.currentFile,
                            static_cast<uint32_t>((std::max)(1, rs.currentLine)), rs.currentFunction);
                    }
                });
        connect(m_state->debug.deadlockAnalyzer, &gridlock::core::DeadlockAnalyzer::deadlockDetected, this, [self](const gridlock::core::DeadlockInfo& info) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            RankState rs = self->m_state->debug.latestStates.contains(info.rankId) ? self->m_state->debug.latestStates[info.rankId] : RankState{};
            rs.rankId = info.rankId; rs.currentState = gridlock::RankExecutionState::Deadlock; rs.currentFunction = info.blockedFunction;
            self->m_state->debug.latestStates[info.rankId] = rs;
            if (self->m_state->chrome.serverRackView) self->m_state->chrome.serverRackView->updateRankState(info.rankId, rs);
            if (auto* rackDock = self->findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
                rackDock && !rackDock->isHidden() && !self->isDockFloating(rackDock)) {
                rackDock->raise();
            }
        });
        // Route execution location updates (file:line) without hijacking user-focused secondary tabs.
        connect(m_state->debug.coordinator, &IBackendCoordinator::locationChanged, this, [self](int rankId, const QString& file, int line) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            const QString prevFile = self->m_state->debug.latestStates.contains(rankId) ? self->m_state->debug.latestStates[rankId].currentFile : QString();
            const int prevLine = self->m_state->debug.latestStates.contains(rankId) ? self->m_state->debug.latestStates[rankId].currentLine : -1;
            const bool sameLoc = (prevFile == file && prevLine == line && self->m_state->debug.latestStates[rankId].isStopped());
            self->m_state->debug.latestStates[rankId].currentFile = file; self->m_state->debug.latestStates[rankId].currentLine = line;
            if (rankId != self->m_state->debug.focusedRank || line <= 0) return;
            if (self->m_state->debug.suppressExecutionTabSwitch || sameLoc) {
                if (self->m_state->chrome.editorTabManager && !file.isEmpty()) {
                    for (SourceCodeView* sv : self->m_state->chrome.editorTabManager->viewsForFile(file)) {
                        if (sv) sv->setExecutionLineOnly(line);
                    }
                }
                return;
            }
            SourceCodeView* view = (!file.isEmpty() && QFileInfo::exists(file) && self->m_state->chrome.editorTabManager) ? self->m_state->chrome.editorTabManager->openFile(file) : self->getSourceCodeView();
            if (view) { self->syncTabBreakpointMetadata(view); view->highlightExecutionLine(line); }
            if (self->m_state->chrome.editorTabManager && !file.isEmpty()) {
                for (SourceCodeView* sv : self->m_state->chrome.editorTabManager->viewsForFile(file)) {
                    if (sv && sv != view) { self->syncTabBreakpointMetadata(sv); sv->setExecutionLineOnly(line); }
                }
            }
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::rankStopped, this,
                [self](int rankId, int threadId, const QString& reason, const QString& file, int line, const QString& func, uint64_t pc) {
                    if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
                    if (self->handleNonGdbTimepointStop(rankId, file, line)) return;
                    if (self->handleLiveEventPointStop(rankId, threadId, reason, file, line, func)) return;
                    if (rankId == self->m_state->debug.focusedRank && pc != 0ULL) {
                        if (gridlock::mi::isMissingSourceFile(file)) {
                            self->focusDisassemblyFallbackForStop(rankId, pc, func);
                        } else if (self->m_state->chrome.disassemblyView && !self->m_state->chrome.disassemblyView->isHidden()) {
                            if (self->m_state->debug.elfInspector && self->m_state->debug.elfInspector->isValid() &&
                                (self->m_state->chrome.disassemblyView->toPlainText().isEmpty() ||
                                 self->m_state->chrome.disassemblyView->lineForAddress(pc) < 0)) {
                                const QString disasm = self->m_state->debug.elfInspector->disassembleRange(pc, 512, func);
                                if (!disasm.isEmpty() && self->m_state->chrome.disassemblyView->toPlainText() != disasm) {
                                    self->m_state->chrome.disassemblyView->updateDisassembly(disasm, self->m_state->debug.elfInspector->lastDecodedInstructions());
                                }
                            }
                            self->m_state->chrome.disassemblyView->setCurrentAddress(pc);
                            self->m_state->chrome.disassemblyView->setActiveSteppingRank(rankId, pc);
                        }
                    }
                });

        // Wire polymorphic hover, raw protocol console stream, SIGFPE, and hex memory handlers.
        connect(m_state->debug.coordinator, &IBackendCoordinator::hoverEvaluationComplete, this, [self](const QString& varName, const QString& result, QPoint globalPos) {
            if (self && !self->m_state->debug.isShuttingDown && !self->m_state->debug.isClosing && self->getSourceCodeView() && self->m_state->dialogs.plainJaneTooltip)
                showPlainJaneTooltip(self->m_state->dialogs.plainJaneTooltip, globalPos,
                                     QStringLiteral("<b>%1</b>: %2").arg(varName.toHtmlEscaped(), result.toHtmlEscaped()));
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::hoverEvaluationUnavailable, this,
                [self](const QString&, const QString&, QPoint globalPos) {
                    if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
                    if (SourceCodeView* sv = self->getSourceCodeView()) {
                        (void)sv->requestLspSymbolHoverAtLastPos(globalPos);
                    }
                });
        if (m_state->chrome.gdbConsoleWidget) {
            connect(m_state->debug.coordinator, &IBackendCoordinator::consoleOutputReceived, m_state->chrome.gdbConsoleWidget, &GdbConsoleWidget::appendGdbOutput, Qt::UniqueConnection);
            connect(m_state->debug.coordinator, &IBackendCoordinator::consoleCommandSent, m_state->chrome.gdbConsoleWidget, &GdbConsoleWidget::appendGdbInput, Qt::UniqueConnection);
            connect(m_state->chrome.gdbConsoleWidget, &GdbConsoleWidget::completionRequested, m_state->debug.coordinator, &IBackendCoordinator::requestConsoleCompletions, Qt::UniqueConnection);
            connect(m_state->debug.coordinator, &IBackendCoordinator::consoleCompletionsReady, m_state->chrome.gdbConsoleWidget, &GdbConsoleWidget::onConsoleCompletionsReady, Qt::UniqueConnection);
        }
        connect(m_state->debug.coordinator, &IBackendCoordinator::consoleOutputReceived, this, [self](int rankId, const QString& output) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            if (!self->m_state->chrome.gdbConsoleWidget) {
                auto& buf = self->m_state->debug.pendingGdbConsoleReplay;
                while (buf.size() >= 500) buf.removeFirst();
                buf.append({rankId, output, false, false, false});
            }
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::consoleCommandSent, this, [self](int rankId, const QString& cmd) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            if (!self->m_state->chrome.gdbConsoleWidget) {
                auto& buf = self->m_state->debug.pendingGdbConsoleReplay;
                while (buf.size() >= 500) buf.removeFirst();
                buf.append({rankId, cmd, true, false, false});
            }
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::consoleOutputReceived, this, [self](int rankId, const QString& output) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            if (output.contains("reason=\"signal-received\"") && output.contains("signal-name=\"SIGFPE\"")) {
                self->setFocusedRank(rankId);
                core::hpc::CpuArch arch = self->m_state->chrome.registerView
                                              ? self->m_state->chrome.registerView->effectiveArchitecture()
                                              : core::hpc::CpuArch::Unknown;
                if (arch == core::hpc::CpuArch::Unknown && self->m_state->debug.elfInspector && self->m_state->debug.elfInspector->isValid()) {
                    arch = core::hpc::RegisterCatalog::architectureFromElfMachine(self->m_state->debug.elfInspector->elfMachine());
                }
                if (arch == core::hpc::CpuArch::Unknown) arch = core::hpc::CpuArch::X86_64;
                QList<std::pair<QString, QString>> ordered =
                    self->m_state->chrome.registerView ? self->m_state->chrome.registerView->orderedRegisters()
                                                       : QList<std::pair<QString, QString>>{};
                if (ordered.isEmpty()) {
                    const QJsonArray cachedRegs = self->m_state->debug.cachedRegisterSnapshots.value(rankId);
                    for (const QJsonValue& rv : cachedRegs) {
                        const QJsonObject ro = rv.toObject();
                        ordered.append({ro.value(QStringLiteral("name")).toString(), ro.value(QStringLiteral("value")).toString()});
                    }
                }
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
                if (report.faultingLane.has_value()) {
                    self->m_state->debug.cachedSigfpeHighlights.insert(
                        rankId, {report.faultingLane->registerName, report.faultingLane->laneIndex, report.exceptionSummary});
                    if (self->m_state->chrome.registerView) {
                        self->m_state->chrome.registerView->highlightFaultingSimdLane(
                            report.faultingLane->registerName, report.faultingLane->laneIndex, report.exceptionSummary);
                    }
                }
                QString msg = QStringLiteral("SIGFPE (%1) on Rank %2").arg(report.exceptionSummary).arg(rankId);
                if (!report.filePath.isEmpty() && report.lineNumber > 0) msg += QStringLiteral(" at %1:%2").arg(report.filePath).arg(report.lineNumber);
                if (report.faultingLane.has_value()) msg += QStringLiteral(" [lane %1[%2]=%3]").arg(report.faultingLane->registerName).arg(report.faultingLane->laneIndex).arg(report.faultingLane->formattedValue);
                if (self->networkLog()) {
                    self->networkLog()->appendError(msg + QLatin1Char('\n'));
                } else {
                    auto& buf = self->m_state->debug.pendingMpiNetworkLogReplay;
                    while (buf.size() >= 500) buf.removeFirst();
                    buf.append({QString(), msg + QLatin1Char('\n'), true});
                }
            }
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::memoryDataReady, this, [self](int rankId, qint64 beginAddress, const QString& hexContents) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            if (!self->m_state->debug.suppressMemViewBroadcast && self->m_state->chrome.memView && rankId == self->m_state->chrome.memView->focusedRank()) {
                self->m_state->chrome.memView->setMemoryData(beginAddress, hexContents);
                self->m_state->chrome.memView->setSourceModeLabel(QStringLiteral("LIVE RANK %1 (PID %2)").arg(rankId).arg(self->m_state->debug.coordinator ? self->m_state->debug.coordinator->pidForRank(rankId) : 0LL));
            }
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::programOutputReceived, this, [self](int rank, const QString& text, bool isErr) {
            if (self && !self->m_state->debug.isShuttingDown && !self->m_state->debug.isClosing) self->appendProgramOutput(rank, text, isErr);
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::targetOutputReceived, this, [self](const QString& tag, const QString& text) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing || self->m_state->chrome.mpiDiagnosticsWidget) return;
            auto& buf = self->m_state->debug.pendingMpiNetworkLogReplay;
            while (buf.size() >= 500) buf.removeFirst();
            buf.append({tag, text, false});
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::memoryRead, this, [self](int rankId, const QString& address, const QByteArray& data) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            if (!self->m_state->debug.suppressMemViewBroadcast && self->m_state->chrome.memView && rankId == self->m_state->chrome.memView->focusedRank()) {
                self->m_state->chrome.memView->setMemoryData(address, data);
                self->m_state->chrome.memView->setSourceModeLabel(QStringLiteral("LIVE RANK %1 (PID %2)").arg(rankId).arg(self->m_state->debug.coordinator ? self->m_state->debug.coordinator->pidForRank(rankId) : 0LL));
            }
        });
        connect(m_state->debug.coordinator, &IBackendCoordinator::registersUpdated, this, [self](int rankId, const QJsonArray& registers) {
            if (!self || self->m_state->debug.isShuttingDown || self->m_state->debug.isClosing) return;
            self->m_state->debug.cachedRegisterSnapshots.insert(rankId, registers);
            for (const QJsonValue& rv : registers) {
                const QJsonObject ro = rv.toObject();
                const QString rn = ro.value(QStringLiteral("name")).toString().toLower(), rval = ro.value(QStringLiteral("value")).toString();
                if (rn == QStringLiteral("rip") || rn == QStringLiteral("pc")) self->m_state->debug.latestStates[rankId].registers[16] = rval;
                else if (rn == QStringLiteral("rsp") || rn == QStringLiteral("sp")) self->m_state->debug.latestStates[rankId].registers[7] = rval;
                else if (rn == QStringLiteral("mxcsr") || rn == QStringLiteral("fpcr")) {
                    uint64_t regNum = 0ULL;
                    if (core::hpc::RegisterCatalog::parseScalarValue(rval, &regNum)) {
                        const auto stArch = (rn == QStringLiteral("fpcr")) ? core::hpc::CpuArch::AArch64 : core::hpc::CpuArch::X86_64;
                        self->m_state->debug.cachedFtzDazSamples.insert(rankId, {regNum, stArch});
                        if (self->m_state->chrome.registerView) {
                            self->m_state->chrome.registerView->recordFtzDazSample(rankId, QStringLiteral("Rank %1").arg(rankId), regNum, stArch);
                        }
                    }
                }
            }
            if (rankId == self->m_state->debug.focusedRank) {
                if (self->m_state->chrome.registerView) self->m_state->chrome.registerView->updateRegisters(registers);
                self->updateStatusTelemetry();
                const QString pcToken = self->m_state->debug.latestStates[rankId].registers.value(16).section(QLatin1Char(' '), 0, 0);
                bool ok = false;
                const uint64_t pcVal = pcToken.mid(pcToken.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(&ok, 16);
                if (ok && pcVal != 0ULL && self->m_state->chrome.disassemblyView) {
                    if (!self->m_state->chrome.disassemblyView->isHidden() && self->m_state->debug.elfInspector && self->m_state->debug.elfInspector->isValid() &&
                        (self->m_state->chrome.disassemblyView->toPlainText().isEmpty() || self->m_state->chrome.disassemblyView->lineForAddress(pcVal) < 0)) {
                        const QString disasm = self->m_state->debug.elfInspector->disassembleRange(pcVal, 512);
                        if (!disasm.isEmpty() && self->m_state->chrome.disassemblyView->toPlainText() != disasm) {
                            self->m_state->chrome.disassemblyView->updateDisassembly(disasm, self->m_state->debug.elfInspector->lastDecodedInstructions());
                        }
                    }
                    self->m_state->chrome.disassemblyView->setCurrentAddress(pcVal); self->m_state->chrome.disassemblyView->setActiveSteppingRank(rankId, pcVal);
                }
            }
        });
    }
}

/** @brief Appends live per-rank Stack/Heap and host RAM/CPU telemetry to the bottom status bar label. */
void MainWindow::refreshStatusBarMemoryTelemetry() {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing || !m_state->chrome.statusTelemetryLabel) return;
    const qint64 rankPid = (m_state->debug.debugSessionActive && m_state->debug.coordinator) ? m_state->debug.coordinator->pidForRank(m_state->debug.focusedRank) : 0;
    quint64 currentRsp = 0, stackTop = 0;
    if (rankPid > 0 && m_state->debug.latestStates.count(m_state->debug.focusedRank)) {
        const QString rspStr = m_state->debug.latestStates[m_state->debug.focusedRank].registers.value(7).section(QLatin1Char(' '), 0, 0);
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
    QString base = m_state->chrome.statusTelemetryLabel->text();
    int cutIdx = base.indexOf(QStringLiteral(" | STACK:"));
    const int idleIdx = base.indexOf(QStringLiteral(" | TARGET: IDLE"));
    if (idleIdx >= 0 && (cutIdx < 0 || idleIdx < cutIdx)) cutIdx = idleIdx;
    if (cutIdx >= 0) base = base.left(cutIdx);
    m_state->chrome.statusTelemetryLabel->setText(base + QStringLiteral(" | ") + summary); m_state->chrome.statusTelemetryLabel->setToolTip(m_state->chrome.statusTelemetryLabel->text());
}

bool MainWindow::confirmExitApplication() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    if (!cfg.confirmQuitEnabled()) return true;
    QMessageBox box(QMessageBox::Question, tr("Quit GridLock"), tr("Exit GridLock?"),
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setObjectName(QStringLiteral("exitConfirmDialog"));
    box.setDefaultButton(QMessageBox::Yes);
    auto* dontShowCheck = new QCheckBox(tr("Do not show again"), &box);
    dontShowCheck->setObjectName(QStringLiteral("exitConfirmDontShowAgainCheck"));
    dontShowCheck->setAccessibleName(tr("Do not show exit confirmation again"));
    box.setCheckBox(dontShowCheck);
    if (box.exec() != QMessageBox::Yes) {
        return false;
    }
    if (dontShowCheck->isChecked()) {
        cfg.setConfirmQuitEnabled(false);
    }
    return true;
}

/** @brief Handles application termination, cleans up sessions, and persists layout. */
void MainWindow::closeEvent(QCloseEvent* event) {
    if (m_state->zen.zenModeActive) setZenMode(false);
    // Stop debounced auto-snapshot timers before prompting so pending edits cannot race during exit dialogs.
    if (m_state->chrome.editorTabManager) {
        m_state->chrome.editorTabManager->stopAllRecoveryTimers();
    }
    const bool hadModified = m_state->chrome.editorTabManager && m_state->chrome.editorTabManager->hasModifiedTabs();
    if (m_state->chrome.editorTabManager && !m_state->chrome.editorTabManager->confirmCloseAllModifiedTabs()) {
        m_state->chrome.editorTabManager->setShuttingDown(false);
        if (event) event->ignore();
        return;
    }
    const bool interactive = QGuiApplication::platformName() != QStringLiteral("offscreen");
    const bool shouldConfirm = (interactive && isVisible()) || property("gl_force_exit_confirm").toBool();
    if (!hadModified && shouldConfirm && !confirmExitApplication()) {
        if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->setShuttingDown(false);
        if (event) event->ignore();
        return;
    }
    // Begin guarded teardown: set shutdown flags immediately, remove event filter, and stop all timers.
    m_state->debug.isShuttingDown = true;
    m_state->debug.isClosing = true;
    if (m_state->chrome.editorTabManager) {
        m_state->chrome.editorTabManager->setShuttingDown(true);
        m_state->chrome.editorTabManager->clearAllOpenRecoverySnapshots();
    }
    if (qApp) qApp->removeEventFilter(this);
    if (m_state->chrome.telemetryTimer) m_state->chrome.telemetryTimer->stop();
    if (m_state->debug.activeCompileLoop && m_state->debug.activeCompileLoop->isRunning()) m_state->debug.activeCompileLoop->quit();
    if (m_state->debug.tutorialCompileProcess) {
        m_state->debug.tutorialCompileProcess->disconnect(this);
        if (m_state->debug.tutorialCompileProcess->state() != QProcess::NotRunning) { m_state->debug.tutorialCompileProcess->kill(); m_state->debug.tutorialCompileProcess->waitForFinished(500); }
        m_state->debug.tutorialCompileProcess->deleteLater(); m_state->debug.tutorialCompileProcess.clear();
    }
    if (m_state->chrome.buildDiagnosticsDock) m_state->chrome.buildDiagnosticsDock->cancelBuild();
    for (auto* t : findChildren<QTimer*>()) if (t) t->stop();
    if (m_state->chrome.memView && m_state->chrome.memView->isPoppedOut()) m_state->chrome.memView->setPoppedOut(false);
    if (m_state->chrome.dockOwnershipGuard) m_state->chrome.dockOwnershipGuard->closeOwnedFloatingPopouts();
    if (!m_state->debug.activeWorkspaceDir.isEmpty()) {
        saveSession(false);
        if (m_state->chrome.differentialGrid) {
            auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
            ps.watchExpressions = m_state->chrome.differentialGrid->getWatchExpressions();
            gridlock::core::ConfigManager::instance().saveProjectSettings(ps);
        }
    } else if (!m_state->debug.loadedBinaryPath.isEmpty()) {
        gridlock::core::ConfigManager::instance().recordRecentSession(m_state->debug.loadedBinaryPath);
    }
    gridlock::core::ThemeManager::instance().savePersistedTheme();
    const bool persistLayout = interactive || property("gl_persist_window_state").toBool() ||
                               (qApp && qApp->property("gl_persist_window_state").toBool());
    if (persistLayout) {
        persistWindowLayoutState();
    }
    if (interactive || QStandardPaths::isTestModeEnabled() || !m_state->debug.recoveryJournalOverrideDir.isEmpty()) {
        gridlock::core::utils::BufferRecoveryJournal journal(m_state->debug.recoveryJournalOverrideDir);
        journal.markCleanShutdown();
    }
    shutdownActiveSessionSync();
    if (m_state->chrome.terminalDock) m_state->chrome.terminalDock->shutdownTerminalSession();
    if (m_state->chrome.editorTabManager) QObject::disconnect(m_state->chrome.editorTabManager, nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::ClangdLspClient::instance(), nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::FortlsLspClient::instance(), nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::LspClientRegistry::instance(), nullptr, this, nullptr);
    gridlock::core::LspClientRegistry::instance().shutdownAll();
    QThreadPool::globalInstance()->waitForDone(500);
    if (event) QMainWindow::closeEvent(event);
}

int MainWindow::runStartupCrashRecovery(const QString& journalOverrideDir) {
    if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return 0;
    const bool allowRecovery = !journalOverrideDir.trimmed().isEmpty() ||
                               QGuiApplication::platformName() != QStringLiteral("offscreen") ||
                               QStandardPaths::isTestModeEnabled();
    if (!allowRecovery) return 0;

    m_state->debug.recoveryJournalOverrideDir = journalOverrideDir;
    gridlock::core::utils::BufferRecoveryJournal journal(journalOverrideDir);
    int restoredCount = 0;
    if (journal.hasUncleanShutdownMarker() && m_state->chrome.editorTabManager) {
        QStringList restoredLabels;
        restoredCount = m_state->chrome.editorTabManager->restoreRecoverySnapshots(
            m_state->debug.activeWorkspaceDir, journalOverrideDir, &restoredLabels);
        if (restoredCount > 0) {
            if (auto* sv = sourceCodeView(); sv && !sv->currentFile().isEmpty()) {
                m_state->debug.currentFile = sv->currentFile();
            }
            if (statusBar()) {
                statusBar()->showMessage(
                    tr("Recovered %1 unsaved file(s) from previous session (%2). Review and save or close.")
                        .arg(restoredCount)
                        .arg(restoredLabels.join(QStringLiteral(", "))),
                    8000);
            }
        }
    }
    (void)journal.markSessionActive();
    return restoredCount;
}

void MainWindow::applyInitLuaStartupReport() {
    const auto& report = gridlock::core::config::InitLuaLoader::instance().lastReport();
    if (report.skipped || !report.found) return;

    // Apply deferred global shortcuts & multi-stroke chords now that MainWindow actions exist.
    auto& sm = gridlock::core::ShortcutManager::instance();
    for (const auto& km : report.keymapRequests) {
        if (km.mode == QLatin1String("global") || km.mode == QLatin1String("all")) {
            const QKeySequence seq = QKeySequence::fromString(km.chord, QKeySequence::PortableText);
            if (!seq.isEmpty()) {
                (void)sm.setShortcutForAction(km.commandId, seq, /*persist=*/false);
            }
        }
    }
    if (m_state->chrome.keyChordDispatcher) m_state->chrome.keyChordDispatcher->reloadBindings();
    if (!report.registeredSnippetPaths.isEmpty()) {
        gridlock::core::editor::SnippetRegistry::instance().reloadAndWatch(m_state->debug.activeWorkspaceDir);
    }

    // Load explicit distro-local plugin paths declared by init.lua.
    bool hasPathPlugin = false;
    for (const auto& req : report.pluginRequests) {
        if (req.isPath && req.enabled && QFileInfo::exists(req.resolvedPath)) {
            hasPathPlugin = true;
            break;
        }
    }
    if (hasPathPlugin) {
        initializePluginSubsystem();
        if (m_state->debug.pluginManager) {
            for (const auto& req : report.pluginRequests) {
                if (req.isPath && req.enabled && QFileInfo::exists(req.resolvedPath)) {
                    (void)m_state->debug.pluginManager->loadPluginFromPath(req.resolvedPath);
                }
            }
            rebuildToolsPluginsMenu();
        }
    }

    for (const QString& line : report.logs) {
        appendHpcConsoleMessage(QStringLiteral("[init.lua] %1").arg(line), false);
    }
    for (const QString& warn : report.warnings) {
        appendHpcConsoleMessage(QStringLiteral("[init.lua] Warning: %1").arg(warn), false);
    }
    if (!report.ok) {
        appendHpcConsoleMessage(QStringLiteral("[init.lua] Error: %1").arg(report.errorMessage), true);
        if (statusBar()) {
            statusBar()->showMessage(
                tr("init.lua error (see console log): %1").arg(report.errorMessage.section(QLatin1Char('\n'), 0, 0)),
                8000);
        }
    }
}

void MainWindow::reloadInitLua() {
#if !(defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA)
    if (statusBar()) {
        statusBar()->showMessage(tr("Lua scripting is disabled in this build."), 5000);
    }
    return;
#else
    gridlock::core::config::InitLuaHostHooks hooks;
    hooks.applyTheme = [](const QString& themeName, QString* warnOut) {
        auto& tm = gridlock::core::ThemeManager::instance();
        if (!tm.availableThemeIds().contains(themeName)) {
            if (warnOut) *warnOut = QStringLiteral("Theme '%1' is not installed.").arg(themeName);
            return false;
        }
        tm.setTheme(themeName, gridlock::core::ThemeManager::polarityForTheme(themeName),
                    gridlock::core::ThemeManager::ThemePersistence::Persist);
        return true;
    };
    hooks.importTheme = [](const QString& filePath, QString* errOut) {
        const auto res = gridlock::core::managers::ThemeImporter::importFromFile(filePath);
        if (!res.ok && errOut) *errOut = res.error;
        return res.ok;
    };
    hooks.loadPlugin = [this](const gridlock::core::config::InitLuaPluginRequest& req, QString* warnOut) {
        if (!req.isPath) return true;
        if (!req.enabled) return true;
        if (!QFileInfo::exists(req.resolvedPath)) {
            if (warnOut) *warnOut = QStringLiteral("Plugin path does not exist: %1").arg(req.resolvedPath);
            return false;
        }
        initializePluginSubsystem();
        if (!m_state->debug.pluginManager) return false;
        const bool ok = m_state->debug.pluginManager->loadPluginFromPath(req.resolvedPath);
        if (!ok && warnOut) *warnOut = QStringLiteral("Failed to load plugin: %1").arg(req.resolvedPath);
        rebuildToolsPluginsMenu();
        return ok;
    };
    hooks.logMessage = [this](const QString& level, const QString& msg) {
        appendHpcConsoleMessage(QStringLiteral("[init.lua][%1] %2").arg(level, msg),
                                level == QLatin1String("error"));
    };

    const auto report = gridlock::core::config::InitLuaLoader::instance().load(hooks);
    gridlock::core::editor::SnippetRegistry::instance().reloadAndWatch(m_state->debug.activeWorkspaceDir);
    if (m_state->chrome.keyChordDispatcher) m_state->chrome.keyChordDispatcher->reloadBindings();
    if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->findChildren<SourceCodeView*>()) {
            if (sv) sv->update();
        }
    }

    for (const QString& warn : report.warnings) {
        appendHpcConsoleMessage(QStringLiteral("[init.lua] Warning: %1").arg(warn), false);
    }

    if (!report.found) {
        if (statusBar()) {
            statusBar()->showMessage(tr("No init.lua found at %1").arg(report.initFilePath), 5000);
        }
        return;
    }
    if (!report.ok) {
        appendHpcConsoleMessage(QStringLiteral("[init.lua] Reload error: %1").arg(report.errorMessage), true);
        if (statusBar()) {
            statusBar()->showMessage(
                tr("Failed to reload init.lua: %1").arg(report.errorMessage.section(QLatin1Char('\n'), 0, 0)),
                8000);
        }
        return;
    }
    if (statusBar()) {
        const QString suffix = report.warnings.isEmpty()
                                   ? QString()
                                   : tr(" (%1 warning(s))").arg(report.warnings.size());
        statusBar()->showMessage(tr("Reloaded %1%2").arg(report.initFilePath, suffix), 5000);
    }
#endif
}

void MainWindow::openOrCreateInitLua() {
#if !(defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA)
    if (statusBar()) {
        statusBar()->showMessage(tr("Lua scripting is disabled in this build."), 5000);
    }
    return;
#else
    const QString path = gridlock::core::config::InitLuaLoader::initLuaFilePath();
    const QFileInfo fi(path);
    if (!fi.exists()) {
        QDir().mkpath(fi.absolutePath());
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            if (statusBar()) {
                statusBar()->showMessage(tr("Failed to create %1: %2").arg(path, f.errorString()), 6000);
            }
            return;
        }
        f.write(gridlock::core::config::InitLuaLoader::starterTemplateContent().toUtf8());
        f.close();
        if (statusBar()) statusBar()->showMessage(tr("Created starter %1").arg(path), 5000);
    }
    loadSourceFile(path);
#endif
}

}  // namespace gridlock::ui
