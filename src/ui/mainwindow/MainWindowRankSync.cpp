/**
 * @file MainWindowRankSync.cpp
 * @brief Live MPI rank state dispatch, master rank-focus synchronization, per-rank breakpoint
 *        metadata, disassembly stop fallback, and MainWindow destructor teardown.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/execution_control/EventPointRegistry.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/gdb/GdbMiParser.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/openmp/OmpdInspector.hpp"
#include "../../core/lsp/ClangdLspClient.hpp"
#include "../../core/lsp/FortlsLspClient.hpp"
#include "../../core/lsp/LspClientRegistry.hpp"
#include "../../core/managers/BreakpointManager.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/SessionManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/mcp/McpServerHost.hpp"
#include "../../core/plugins/PluginHostBridge.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"
#include "../../core/plugins/ui_surfaces/DeclarativeUiRegistry.hpp"
#include "../EditorTabManager.hpp"
#include "../widgets/DetachablePaneHost.hpp"
#include "../widgets/PaneLayoutController.hpp"
#include "../dialogs/debugger/CheckpointDialog.hpp"
#include "../dialogs/debugger/EventPointEditorDialog.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/plotter/ArrayPlotDialog.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/OpenMpInspectorWidget.hpp"

#include <algorithm>

#include <QApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QThreadPool>
#include <QTimer>

namespace gridlock::ui {

namespace {

uint64_t parseHexToken(const QString& raw, bool* okOut) {
    const QString tok = raw.section(QLatin1Char(' '), 0, 0);
    return tok.mid(tok.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(okOut, 16);
}

}  // namespace

/** @brief Opens and focuses DisassemblyView at @p pcVal when a stopped rank has no source file info. */
void MainWindow::focusDisassemblyFallbackForStop(int rankId, uint64_t pcVal, const QString& funcName) {
    if (pcVal == 0ULL) return;
    DisassemblyView* disasm = m_state->lazyRegistry->ensureDisassemblyView();
    if (!disasm) return;
    if (disasm->isHidden()) disasm->setVisible(true);
    if (auto* splitter = qobject_cast<QSplitter*>(m_state->chrome.disassemblyView->parentWidget())) {
        const int idx = splitter->indexOf(m_state->chrome.disassemblyView);
        QList<int> sizes = splitter->sizes();
        if (idx >= 0 && idx < sizes.size() && sizes[idx] <= 0) {
            const int total = (std::max)(splitter->width(), 960);
            if (sizes.size() == 2) {
                const bool editorHidden = (m_state->chrome.editorTabManager && m_state->chrome.editorTabManager->isHidden());
                sizes = editorHidden ? QList<int>{0, total} : QList<int>{total * 45 / 100, total - (total * 45 / 100)};
            } else {
                sizes[idx] = (std::max)(360, total / 2);
            }
            splitter->setSizes(sizes);
        }
    }
    if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid() &&
        (m_state->chrome.disassemblyView->toPlainText().isEmpty() || m_state->chrome.disassemblyView->lineForAddress(pcVal) < 0)) {
        const QString disasmText = m_state->debug.elfInspector->disassembleRange(pcVal, 256);
        if (!disasmText.isEmpty() && m_state->chrome.disassemblyView->toPlainText() != disasmText) {
            m_state->chrome.disassemblyView->updateDisassembly(disasmText, m_state->debug.elfInspector->lastDecodedInstructions());
        }
    }
    m_state->chrome.disassemblyView->setCurrentAddress(pcVal);
    m_state->chrome.disassemblyView->setActiveSteppingRank(rankId, pcVal);
    m_state->chrome.disassemblyView->raise(); m_state->chrome.disassemblyView->setFocus();
    if (m_state->debug.stepModeController.isSourcelessFrame()) {
        if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->clearAllExecutionLines();
        else if (SourceCodeView* sv = getSourceCodeView()) sv->highlightExecutionLine(-1);
    }
    const QString pcHex = QStringLiteral("0x%1").arg(pcVal, 0, 16);
    if (m_state->chrome.seekBar && m_state->chrome.seekBar->text() != pcHex) m_state->chrome.seekBar->setText(pcHex);
    const QString statusTag = (!funcName.isEmpty() && funcName != QLatin1String("??"))
                                  ? QStringLiteral("STOPPED (%1)").arg(funcName)
                                  : QStringLiteral("STOPPED (ASM)");
    updateStatusTelemetry(pcHex, statusTag);
}

/** @brief Updates workspace views upon receiving live state changes for an MPI rank. */
void MainWindow::onRankStateChanged(int rankId, const RankState& state) {
    const bool hadPrev = m_state->debug.latestStates.contains(rankId);
    const RankState prev = hadPrev ? m_state->debug.latestStates[rankId] : RankState{};
    RankState effectiveState = state;
    StackFrameEntry curLeafFrame;
    curLeafFrame.function = effectiveState.currentFunction;
    curLeafFrame.file = effectiveState.currentFile.isEmpty() ? QStringLiteral("<user>") : effectiveState.currentFile;
    curLeafFrame.line = (effectiveState.currentLine > 0) ? effectiveState.currentLine : 1;
    const bool inUserFuncStop =
        effectiveState.isStopped() && !effectiveState.currentFunction.isEmpty() &&
        !gridlock::core::DeadlockAnalyzer::isFinalizeFrame(effectiveState.currentFunction) &&
        !gridlock::core::DeadlockAnalyzer::isSystemRuntimeFrame(curLeafFrame);
    const bool isFinalizeRank =
        effectiveState.isFinalizing() ||
        (!effectiveState.isExited() && !inUserFuncStop &&
         (gridlock::core::DeadlockAnalyzer::isFinalizeFrame(effectiveState.currentFunction) ||
          gridlock::core::DeadlockAnalyzer::hasFinalizeFrame(m_state->debug.cachedStackFrames.value(rankId)) ||
          (m_state->debug.deadlockAnalyzer && m_state->debug.deadlockAnalyzer->isRankFinalizing(rankId) && !effectiveState.isRunning())));
    if (isFinalizeRank) {
        effectiveState.setExecutionState(RankExecutionState::Finalizing);
        if (effectiveState.currentFunction.isEmpty() ||
            gridlock::core::DeadlockAnalyzer::isFinalizeFrame(effectiveState.currentFunction)) {
            effectiveState.currentFunction = QStringLiteral("MPI_Finalize");
        }
        uint64_t finAnchor = effectiveState.userAnchorAddress;
        if (finAnchor == 0ULL && effectiveState.userAnchorLine > 0) {
            if (m_state->debug.elfInspector && m_state->debug.elfInspector->isValid() && !effectiveState.userAnchorFile.isEmpty()) {
                finAnchor = m_state->debug.elfInspector->sourceLocationToAddress(effectiveState.userAnchorFile, effectiveState.userAnchorLine);
            }
            if (finAnchor == 0ULL) finAnchor = sourceLineToAddress(effectiveState.userAnchorLine);
            effectiveState.userAnchorAddress = finAnchor;
        }
        effectiveState.registers[16] = (finAnchor != 0ULL)
                                           ? QStringLiteral("0x%1").arg(finAnchor, 8, 16, QChar('0'))
                                           : QStringLiteral("MPI_Finalize");
    }
    const bool isNewStop = effectiveState.isStopped() &&
                           (!hadPrev || !prev.isStopped() || prev.currentFile != effectiveState.currentFile ||
                            prev.currentLine != effectiveState.currentLine || prev.registers.value(16) != effectiveState.registers.value(16));
    m_state->debug.latestStates[rankId] = effectiveState;
    if (effectiveState.isExited()) {
        m_state->debug.cachedStackFrames.remove(rankId);
        if (m_state->chrome.callStackDockWidget) m_state->chrome.callStackDockWidget->removeParallelRank(rankId);
    }
    if (effectiveState.isRunning()) {
        m_state->debug.cachedStackFrames.remove(rankId);
        m_state->debug.selectedFrameLevel[rankId] = 0;
        effectiveState.registers.remove(16);
        effectiveState.currentFunction.clear();
        effectiveState.currentFile.clear();
        effectiveState.currentLine = 0;
        effectiveState.userAnchorAddress = 0ULL;
        effectiveState.userAnchorFile.clear();
        effectiveState.userAnchorLine = 0;
        m_state->debug.latestStates[rankId] = effectiveState;
        if (rankId == m_state->debug.focusedRank && m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->clearInlineVariableValues();
        if (m_state->chrome.variablesDockWidget && m_state->chrome.variablesDockWidget->currentRankId() == rankId) {
            m_state->chrome.variablesDockWidget->clearForRunningRank(rankId);
        }
    }
    if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->updateRankState(rankId, effectiveState);
    const QString pcAddr = effectiveState.isRunning()
                               ? QStringLiteral("RUNNING...")
                               : effectiveState.registers.value(16, effectiveState.isFinalizing() ? QStringLiteral("MPI_Finalize") : m_state->debug.currentSeekOrPc);
    bool pcOk = false;
    const uint64_t pcVal = effectiveState.isRunning() ? 0ULL : parseHexToken(pcAddr, &pcOk);
    if (m_state->chrome.gdbConsoleWidget && m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0) m_state->chrome.gdbConsoleWidget->ensureRankCount(m_state->debug.coordinator->processCount());
    if (m_state->chrome.mpiDiagnosticsWidget) {
        const QString diagStatus = effectiveState.isFinalizing()
                                       ? QStringLiteral("FINALIZING")
                                       : (effectiveState.isStopped()
                                              ? QStringLiteral("PAUSED")
                                              : effectiveState.displayStateName());
        const qint64 livePid = m_state->debug.coordinator ? m_state->debug.coordinator->pidForRank(rankId) : 0;
        QString activePrim = effectiveState.isFinalizing()
                                 ? QStringLiteral("MPI_Finalize")
                                 : (effectiveState.currentFunction.isEmpty() ? QStringLiteral("main") : effectiveState.currentFunction);
        if (!effectiveState.isFinalizing()) {
            for (const auto& fr : m_state->debug.cachedStackFrames.value(rankId)) {
                if (fr.function.startsWith(QStringLiteral("MPI_")) || fr.function.startsWith(QStringLiteral("PMPI_")) ||
                    fr.function.contains(QStringLiteral("barrierWait"))) { activePrim = fr.function; break; }
            }
        }
        const QString locStr = (!gridlock::mi::isMissingSourceFile(effectiveState.currentFile) && effectiveState.currentLine > 0)
            ? QStringLiteral("%1:%2 (0x%3)").arg(QFileInfo(effectiveState.currentFile).fileName()).arg(effectiveState.currentLine).arg(pcOk ? pcVal : 0ULL, 8, 16, QChar('0'))
            : ((diagStatus == QLatin1String("RUNNING") && (!pcOk || pcVal == 0ULL)) ? QStringLiteral("running") : QStringLiteral("0x%1").arg(pcOk ? pcVal : 0ULL, 8, 16, QChar('0')));
        m_state->chrome.mpiDiagnosticsWidget->updateLiveRankRow(rankId, livePid, diagStatus.isEmpty() ? QStringLiteral("IDLE") : diagStatus,
            activePrim, effectiveState.isFinalizing() ? QStringLiteral("FINALIZE WAIT") : QStringLiteral("LIVE"),
            locStr, m_state->debug.coordinator ? (std::max)(1, m_state->debug.coordinator->processCount()) : 1);
    }
    if (rankId == m_state->debug.focusedRank) {
        if (m_state->chrome.disassemblyView && !effectiveState.disassemblyText.isEmpty() && (!m_state->debug.useRealBinaryTarget || !pcOk || pcVal == 0ULL || m_state->chrome.disassemblyView->lineForAddress(pcVal) < 0))
            m_state->chrome.disassemblyView->updateDisassembly(effectiveState.disassemblyText);
        if (m_state->chrome.disassemblyView) {
            if (effectiveState.isRunning()) {
                m_state->chrome.disassemblyView->setCurrentAddress(0ULL);
                m_state->chrome.disassemblyView->setActiveSteppingRank(rankId, 0ULL);
            } else if (pcOk && pcVal != 0ULL) {
                m_state->chrome.disassemblyView->setCurrentAddress(pcVal);
                m_state->chrome.disassemblyView->setActiveSteppingRank(rankId, pcVal);
            }
        }
        if (m_state->chrome.registerView && !state.registers.isEmpty()) m_state->chrome.registerView->updateRegisters(state);
        updateStatusTelemetry(pcAddr, effectiveState.isUnknown() ? m_state->debug.currentTargetState : effectiveState.displayStateName());
        refreshStatusBarMemoryTelemetry();
        if (effectiveState.isStopped() || effectiveState.isFinalizing()) {
            const bool isFinalizing = effectiveState.isFinalizing();
            const QString stopFile = (isFinalizing && !effectiveState.userAnchorFile.isEmpty()) ? effectiveState.userAnchorFile : effectiveState.currentFile;
            const int stopLine = (isFinalizing && effectiveState.userAnchorLine > 0) ? effectiveState.userAnchorLine : effectiveState.currentLine;
            const bool asmStep = m_state->debug.stepModeController.updateForStoppedFrame(stopFile, stopLine, gridlock::core::ConfigManager::instance().sourceSubstitutions());
            syncAssemblyStepModeBadge();
            if (!isFinalizing) {
                handleStoppedFrameViewMode(asmStep, rankId, pcOk ? pcVal : 0ULL, effectiveState.currentFunction);
                if (m_state->chrome.variablesDockWidget) {
                    QList<std::pair<QString, QString>> regs =
                        m_state->chrome.registerView ? m_state->chrome.registerView->orderedRegisters() : QList<std::pair<QString, QString>>{};
                    if (regs.isEmpty()) {
                        const QJsonArray cachedRegs = m_state->debug.cachedRegisterSnapshots.value(rankId);
                        for (const QJsonValue& rv : cachedRegs) {
                            const QJsonObject ro = rv.toObject();
                            regs.append({ro.value(QStringLiteral("name")).toString(), ro.value(QStringLiteral("value")).toString()});
                        }
                    }
                    auto arch = m_state->chrome.registerView ? m_state->chrome.registerView->effectiveArchitecture()
                                                             : gridlock::core::hpc::CpuArch::Unknown;
                    if (arch == gridlock::core::hpc::CpuArch::Unknown && m_state->debug.elfInspector &&
                        m_state->debug.elfInspector->isValid()) {
                        arch = gridlock::core::hpc::RegisterCatalog::architectureFromElfMachine(
                            m_state->debug.elfInspector->elfMachine());
                    }
                    m_state->chrome.variablesDockWidget->updateAssemblyInspectionContext(rankId, asmStep, arch, regs);
                }
            }
            if (!m_state->debug.stepModeController.isSourcelessFrame() && stopLine > 0) {
                const QString resolvedFile = m_state->debug.stepModeController.resolvedSourcePath();
                if (isNewStop && !m_state->debug.suppressExecutionTabSwitch) {
                    SourceCodeView* view = (QFileInfo::exists(resolvedFile) && m_state->chrome.editorTabManager) ? m_state->chrome.editorTabManager->openFile(resolvedFile) : getSourceCodeView();
                    if (view) { syncTabBreakpointMetadata(view); view->highlightCurrentLine(stopLine); view->highlightExecutionLine(stopLine); refreshInlineRankLenses(); }
                    if (m_state->chrome.editorTabManager) for (SourceCodeView* sv : m_state->chrome.editorTabManager->viewsForFile(resolvedFile)) if (sv && sv != view) { syncTabBreakpointMetadata(sv); sv->setExecutionLineOnly(stopLine); }
                } else if (m_state->chrome.editorTabManager) {
                    for (SourceCodeView* sv : m_state->chrome.editorTabManager->viewsForFile(resolvedFile)) if (sv) sv->setExecutionLineOnly(stopLine);
                }
            }
        }
    }
    if (m_state->chrome.differentialGrid) m_state->chrome.differentialGrid->setVariableData(rankId, state.variableWatches);
    if (m_state->debug.debugSessionActive && m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0) {
        const int procCount = m_state->debug.coordinator->processCount();
        bool allExited = true;
        for (int r = 0; r < procCount; ++r)
            if (!m_state->debug.latestStates.contains(r) || !m_state->debug.latestStates[r].isExited()) { allExited = false; break; }
        if (allExited) {
            m_state->debug.debugSessionActive = false; m_state->zen.initialAsmMemSyncDone = false; m_state->debug.stepModeController.reset(); syncAssemblyStepModeBadge(); m_state->debug.cachedStackFrames.clear(); m_state->debug.cachedThreads.clear(); m_state->debug.selectedFrameLevel.clear();
            clearAllInspectionDocks(m_state->chrome.variablesDockWidget, m_state->chrome.registerView, m_state->chrome.callStackDockWidget, m_state->chrome.mpiDiagnosticsWidget, networkLog(), m_state->chrome.memView, m_state->chrome.differentialGrid);
            if (m_state->chrome.editorTabManager) { m_state->chrome.editorTabManager->clearInlineVariableValues(); m_state->chrome.editorTabManager->clearAllExecutionLines(); }
            else if (SourceCodeView* sv = getSourceCodeView()) sv->highlightExecutionLine(-1);
            updateDebugToolbarState(); syncRankCountChrome(procCount);
            if (m_state->debug.remoteAttachSession) {
                const QString msg = QStringLiteral("[Remote Session] All %1 remote rank(s) exited cleanly.").arg(procCount);
                if (m_state->chrome.gdbConsoleWidget) m_state->chrome.gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, false);
                appendProgramOutput(-1, msg, false); flushProgramOutputBatch();
                updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("EXITED (REMOTE - %1 RANK%2)").arg(procCount).arg(procCount > 1 ? QStringLiteral("S") : QString()));
            } else {
                updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("EXITED (0)"));
            }
        }
    }
    if (rankId == m_state->debug.focusedRank && effectiveState.isStopped()) m_state->debug.singleRankStepInFlight = false;
    if (!m_state->debug.autoFocusCheckPending && !m_state->debug.syncingFocusedRank && gridlock::core::ConfigManager::instance().autoFocusStoppedRank()) {
        m_state->debug.autoFocusCheckPending = true;
        QTimer::singleShot(0, this, [this]() {
            m_state->debug.autoFocusCheckPending = false;
            if (m_state->debug.isClosing || m_state->debug.isShuttingDown || m_state->debug.syncingFocusedRank || m_state->debug.singleRankStepInFlight ||
                !gridlock::core::ConfigManager::instance().autoFocusStoppedRank()) return;
            const auto focusedIt = m_state->debug.latestStates.find(m_state->debug.focusedRank);
            if (focusedIt != m_state->debug.latestStates.end() && focusedIt->second.isStopped()) return;
            int nextStoppedRank = -1;
            for (const auto& [rk, st] : m_state->debug.latestStates) {
                if (st.isStopped() && (nextStoppedRank < 0 || rk < nextStoppedRank)) nextStoppedRank = rk;
            }
            if (nextStoppedRank >= 0 && nextStoppedRank != m_state->debug.focusedRank) setFocusedRank(nextStoppedRank);
        });
    }
}

/** @brief Delegates legacy rank-selection slots directly to the master `setFocusedRank()` hub. */
void MainWindow::onRankSelected(int rankId) { setFocusedRank(rankId); }

/** @brief Master rank-focus hub synchronizing all docks, dialogs, toolbar state, and views without signal loops. */
void MainWindow::setFocusedRank(int rank) {
    if (m_state->debug.syncingFocusedRank) return;
    m_state->debug.syncingFocusedRank = true;
    const int target = (std::max)(0, rank); const bool changed = (m_state->debug.focusedRank != target); m_state->debug.focusedRank = target;
    const int effRanks = (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0) ? m_state->debug.coordinator->processCount() : (std::max)(m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : 1, target + 1);
    if (m_state->chrome.serverRackView && m_state->chrome.serverRackView->selectedRank() != target && target < m_state->chrome.serverRackView->count()) {
        QSignalBlocker sb(m_state->chrome.serverRackView); m_state->chrome.serverRackView->selectRank(target);
    }
    if (m_state->chrome.variablesDockWidget) m_state->chrome.variablesDockWidget->setFocusedRank(target, effRanks);
    if (m_state->chrome.registerView) m_state->chrome.registerView->setFocusedRank(target);
    if (m_state->chrome.memView) m_state->chrome.memView->setFocusedRank(target, effRanks);
    if (m_state->dialogs.arrayPlotDialog) m_state->dialogs.arrayPlotDialog->setFocusedRank(target);
    if (m_state->dialogs.pointerGraphDialog) m_state->dialogs.pointerGraphDialog->setFocusedRank(target);
    if (m_state->dialogs.checkpointDialog) m_state->dialogs.checkpointDialog->setFocusedRank(target);
    if (auto* recBtn = findChild<QPushButton*>(QStringLiteral("toolbarRecordHistoryBtn"))) {
        QSignalBlocker sb(recBtn); recBtn->setChecked(m_state->debug.coordinator && m_state->debug.coordinator->isReverseRecordingEnabled(target));
    }
    if (changed && m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->clearInlineVariableValues();
    updateDebugToolbarState();
    syncExecutionScopeUi();
    if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->setActiveFocusRank(target);
    if (m_state->chrome.callStackDockWidget) {
        m_state->chrome.callStackDockWidget->setThreads(m_state->debug.cachedThreads.value(target));
        m_state->chrome.callStackDockWidget->setStackFrames(m_state->debug.cachedStackFrames.value(target), m_state->debug.selectedFrameLevel.value(target, 0));
    }
    if (m_state->chrome.openMpInspectorWidget) {
        const auto threads = m_state->debug.cachedThreads.value(target);
        QHash<int, QVector<StackFrameEntry>> stacksByTid;
        const auto& focusedFrames = m_state->debug.cachedStackFrames.value(target);
        for (const auto& th : threads) {
            if (th.isCurrent && !focusedFrames.isEmpty()) stacksByTid.insert(th.threadId, focusedFrames);
        }
        const qint64 livePid = m_state->debug.coordinator ? m_state->debug.coordinator->pidForRank(target) : 0;
        const QString binPath = m_state->debug.coordinator ? m_state->debug.coordinator->currentBinaryPath() : QString();
        const bool hasOmpRuntime = gridlock::core::hpc::OmpdInspector::detectOpenMpRuntimeForTarget(binPath, livePid);
        m_state->chrome.openMpInspectorWidget->setTargetProcessId(hasOmpRuntime ? livePid : 0);
        m_state->chrome.openMpInspectorWidget->updateFromDebuggerThreads(threads, stacksByTid, hasOmpRuntime);
    }
    if (m_state->debug.latestStates.count(target)) {
        const auto& state = m_state->debug.latestStates[target];
        const bool previewRunningWithPc = m_state->debug.previewFixtureOnly && state.isRunning() && state.registers.contains(16);
        const QString pcAddr = (state.isRunning() && !previewRunningWithPc)
                                   ? QStringLiteral("RUNNING...")
                                   : state.registers.value(16, state.isFinalizing() ? QStringLiteral("MPI_Finalize") : m_state->debug.currentSeekOrPc);
        bool pcOk = false;
        const uint64_t pcVal = (state.isRunning() && !previewRunningWithPc) ? 0ULL : parseHexToken(pcAddr, &pcOk);
        const uint64_t focusPc = (state.isFinalizing() && state.userAnchorAddress != 0ULL) ? state.userAnchorAddress : pcVal;
        const bool focusPcOk = (state.isFinalizing() && state.userAnchorAddress != 0ULL) ? true : pcOk;
        updateStatusTelemetry(pcAddr, state.isUnknown() ? m_state->debug.currentTargetState : state.displayStateName());
        refreshStatusBarMemoryTelemetry();
        if (m_state->chrome.disassemblyView && !state.disassemblyText.isEmpty() && (!m_state->debug.useRealBinaryTarget || !focusPcOk || focusPc == 0ULL || m_state->chrome.disassemblyView->lineForAddress(focusPc) < 0))
            m_state->chrome.disassemblyView->updateDisassembly(state.disassemblyText);
        if (m_state->chrome.disassemblyView) {
            if (state.isRunning() && !previewRunningWithPc) {
                m_state->chrome.disassemblyView->setCurrentAddress(0ULL);
                m_state->chrome.disassemblyView->setActiveSteppingRank(target, 0ULL);
            } else if (focusPcOk && focusPc != 0ULL) {
                m_state->chrome.disassemblyView->setCurrentAddress(focusPc);
                m_state->chrome.disassemblyView->setActiveSteppingRank(target, focusPc);
            }
        }
        if (state.isFinalizing()) {
            const QString anchorFile = !state.userAnchorFile.isEmpty() ? state.userAnchorFile : state.currentFile;
            const int anchorLine = (state.userAnchorLine > 0) ? state.userAnchorLine : state.currentLine;
            if (!gridlock::mi::isMissingSourceFile(anchorFile) && anchorLine > 0) {
                SourceCodeView* view = (QFileInfo::exists(anchorFile) && m_state->chrome.editorTabManager)
                                           ? m_state->chrome.editorTabManager->openFile(anchorFile) : getSourceCodeView();
                if (view) { syncTabBreakpointMetadata(view); view->highlightCurrentLine(anchorLine); view->highlightExecutionLine(anchorLine); }
            }
        }
        if (state.isStopped()) {
            if (state.disassemblyText.isEmpty() && m_state->debug.coordinator)
                m_state->debug.coordinator->requestDisassemblyFallback(target);
            if (m_state->debug.coordinator) m_state->debug.coordinator->requestStackAndThreads(target);
            if (gridlock::mi::isMissingSourceFile(state.currentFile)) {
                if (pcOk && pcVal != 0ULL) focusDisassemblyFallbackForStop(target, pcVal, state.currentFunction);
            } else if (state.currentLine > 0) {
                SourceCodeView* view = (QFileInfo::exists(state.currentFile) && m_state->chrome.editorTabManager)
                                           ? m_state->chrome.editorTabManager->openFile(state.currentFile) : getSourceCodeView();
                if (view) { syncTabBreakpointMetadata(view); view->highlightCurrentLine(state.currentLine); view->highlightExecutionLine(state.currentLine); }
                if (m_state->chrome.editorTabManager) {
                    for (SourceCodeView* sv : m_state->chrome.editorTabManager->viewsForFile(state.currentFile)) {
                        if (sv && sv != view) { syncTabBreakpointMetadata(sv); sv->setExecutionLineOnly(state.currentLine); }
                    }
                }
            }
        }
        if (m_state->chrome.differentialGrid) m_state->chrome.differentialGrid->setVariableData(target, state.variableWatches);
        if (m_state->chrome.registerView && !state.registers.isEmpty()) m_state->chrome.registerView->updateRegisters(state);
    } else {
        updateStatusTelemetry(); refreshStatusBarMemoryTelemetry();
    }
    m_state->debug.syncingFocusedRank = false;
    if (changed) emit focusedRankChanged(m_state->debug.focusedRank);
}

/** @brief Records per-rank breakpoint metadata and stages rank-filter hints for coordinator insertion. */
void MainWindow::onRankBreakpointChanged(const QString& file, int line, bool isSet, int rankFilter, const QString& condition) {
    if (file.isEmpty() || line <= 0) return;
    const QFileInfo fi(file);
    const QString absPath = fi.absoluteFilePath(), canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
    if (isSet) {
        auto meta = m_state->debug.breakpointRankMeta[absPath].value(line);
        meta.rankFilter = rankFilter < 0 ? -1 : rankFilter;
        meta.condition = condition.trimmed();
        m_state->debug.breakpointRankMeta[absPath][line] = meta;
        if (canonPath != absPath) m_state->debug.breakpointRankMeta[canonPath][line] = meta;
        m_state->debug.persistentBreakpoints[absPath].insert(line);
    } else {
        m_state->debug.breakpointRankMeta[absPath].remove(line);
        if (canonPath != absPath) m_state->debug.breakpointRankMeta[canonPath].remove(line);
        m_state->debug.persistentBreakpoints[absPath].remove(line);
    }
    gridlock::core::ConfigManager::instance().saveBreakpoints(m_state->debug.persistentBreakpoints);
    persistBreakpointMetadataToConfig();
    refreshBreakpointsDock();
    if (m_state->debug.coordinator) {
        m_state->debug.coordinator->setPendingBreakpointRankFilter(absPath, line, rankFilter < 0 ? -1 : rankFilter);
    }
}

/** @brief Restores cached per-rank breakpoint colors/conditions onto an open SourceCodeView tab. */
void MainWindow::syncTabBreakpointMetadata(SourceCodeView* view) const {
    if (!view || view->currentFile().isEmpty()) return;
    QScopedValueRollback<bool> restoreGuard(m_state->debug.restoringEventPoints, true);
    const QFileInfo fi(view->currentFile());
    const QString absPath = fi.absoluteFilePath(), canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
    const QHash<int, BreakpointRankMeta>& stored = m_state->debug.breakpointRankMeta.contains(canonPath) ? m_state->debug.breakpointRankMeta[canonPath] : m_state->debug.breakpointRankMeta.value(absPath);
    if (stored.isEmpty()) return;
    QHash<int, SourceCodeView::BreakpointVisualInfo> meta;
    for (int line : view->breakpoints()) {
        const auto s = stored.value(line, BreakpointRankMeta{view->breakpointCondition(line), QString(), -1, 0, true});
        meta[line] = SourceCodeView::BreakpointVisualInfo{s.rankFilter, s.condition, s.ignoreCount, s.logMessage, s.enabled};
    }
    for (auto it = stored.constBegin(); it != stored.constEnd(); ++it)
        meta[it.key()] = SourceCodeView::BreakpointVisualInfo{it.value().rankFilter, it.value().condition, it.value().ignoreCount, it.value().logMessage, it.value().enabled};
    view->syncBreakpointMetadata(meta);
}

/** @brief Safely shuts down live coordinators and disconnects signals before Qt destroys child docks. */
MainWindow::~MainWindow() {
    m_state->debug.isShuttingDown = true;
    m_state->debug.isClosing = true;
    for (QTimer* t : findChildren<QTimer*>()) {
        if (t) t->stop();
    }
    if (m_state->debug.tutorialCompileProcess) {
        m_state->debug.tutorialCompileProcess->disconnect(this);
        if (m_state->debug.tutorialCompileProcess->state() != QProcess::NotRunning) {
            m_state->debug.tutorialCompileProcess->kill();
            m_state->debug.tutorialCompileProcess->waitForFinished(500);
        }
        m_state->debug.tutorialCompileProcess->deleteLater();
        m_state->debug.tutorialCompileProcess.clear();
    }
    stopNonDebugRunProcess();
    shutdownActiveSessionSync();
    // Redock/close floating DetachablePaneHost standalone windows before disconnecting children
    // so unparented top-level popouts never outlive MainWindow or invoke callbacks on destruction.
    if (m_state->chrome.gitPaneLayoutController) {
        m_state->chrome.gitPaneLayoutController->redockAllFloatingPanes();
    }
    for (DetachablePaneHost* host : findChildren<DetachablePaneHost*>()) {
        if (host && host->isFloating()) (void)host->redock(false);
    }
    // Disconnect external singletons targeting `this` before `m_state` is destroyed.
    QObject::disconnect(&gridlock::core::ThemeManager::instance(), nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::execution::EventPointRegistry::instance(), nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::BreakpointManager::instance(), nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::managers::SessionManager::instance(), nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::ClangdLspClient::instance(), nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::FortlsLspClient::instance(), nullptr, this, nullptr);
    QObject::disconnect(&gridlock::core::LspClientRegistry::instance(), nullptr, this, nullptr);
    if (m_state->debug.pluginManager && m_state->debug.pluginManager->hostBridge() &&
        m_state->debug.pluginManager->hostBridge()->uiRegistry()) {
        QObject::disconnect(m_state->debug.pluginManager->hostBridge()->uiRegistry(), nullptr, this, nullptr);
    }
    // Disconnect child signals targeting `this` and hide while `m_state` is still alive
    // so `~QWidget()` teardown cannot invoke lambdas after `m_state` is destroyed.
    for (QObject* child : findChildren<QObject*>()) {
        QObject::disconnect(child, nullptr, this, nullptr);
    }
    hide();
    if (m_state->chrome.buildDiagnosticsDock) m_state->chrome.buildDiagnosticsDock->cancelBuild();
    gridlock::core::LspClientRegistry::instance().shutdownAll();
    QThreadPool::globalInstance()->waitForDone(500);
    if (qApp) {
        qApp->removeEventFilter(this);
        qApp->disconnect(this);
    }
    if (m_state->debug.mcpServerHost) { m_state->debug.mcpServerHost->stopSseServer(); m_state->debug.mcpServerHost->setCoordinator(nullptr); m_state->debug.mcpServerHost->setAnalyzers(nullptr, nullptr, nullptr); }
    teardownMpiQueueRoutes(); setElfInspector(nullptr); delete m_state->debug.deadlockAnalyzer; m_state->debug.deadlockAnalyzer = nullptr; delete m_state->debug.collectiveAnalyzer; m_state->debug.collectiveAnalyzer = nullptr;
    if (m_state->debug.coordinator) QObject::disconnect(m_state->debug.coordinator, nullptr, this, nullptr);
    if (m_state->debug.ownedCoordinator) {
        m_state->debug.ownedCoordinator->blockSignals(true); m_state->debug.ownedCoordinator->terminateSession();
        delete m_state->debug.ownedCoordinator; m_state->debug.ownedCoordinator = nullptr;
    }
    m_state->debug.coordinator = nullptr; m_state->chrome.callStackDockWidget = nullptr; m_state->chrome.mpiDiagnosticsWidget = nullptr;
    m_state->chrome.gdbConsoleWidget = nullptr; m_state->chrome.variablesDockWidget = nullptr; m_state->chrome.serverRackView = nullptr;
    m_state->chrome.projectExplorerWidget = nullptr; m_state->chrome.symbolsDockWidget = nullptr; m_state->chrome.editorTabManager = nullptr; m_state->dialogs.pointerGraphDialog = nullptr;
    m_state->dialogs.arrayPlotDialog = nullptr; m_state->dialogs.signalCatchpointDialog = nullptr; m_state->dialogs.checkpointDialog = nullptr;
}

}  // namespace gridlock::ui
