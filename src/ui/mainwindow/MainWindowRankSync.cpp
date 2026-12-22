/**
 * @file MainWindowRankSync.cpp
 * @brief Live MPI rank state dispatch, master rank-focus synchronization, per-rank breakpoint
 *        metadata, disassembly stop fallback, and MainWindow destructor teardown.
 */

#include "MainWindow.hpp"

#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/execution_control/EventPointRegistry.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/gdb/GdbMiParser.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/mcp/McpServerHost.hpp"
#include "../EditorTabManager.hpp"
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

#include <algorithm>

#include <QApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QLineEdit>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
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
    DisassemblyView* disasm = ensureDisassemblyView();
    if (!disasm) return;
    if (disasm->isHidden()) disasm->setVisible(true);
    if (auto* splitter = qobject_cast<QSplitter*>(m_disassemblyView->parentWidget())) {
        const int idx = splitter->indexOf(m_disassemblyView);
        QList<int> sizes = splitter->sizes();
        if (idx >= 0 && idx < sizes.size() && sizes[idx] <= 0) {
            const int total = (std::max)(splitter->width(), 960);
            if (sizes.size() == 2) {
                const bool editorHidden = (m_editorTabManager && m_editorTabManager->isHidden());
                sizes = editorHidden ? QList<int>{0, total} : QList<int>{total * 45 / 100, total - (total * 45 / 100)};
            } else {
                sizes[idx] = (std::max)(360, total / 2);
            }
            splitter->setSizes(sizes);
        }
    }
    if (m_elfInspector && m_elfInspector->isValid() &&
        (m_disassemblyView->toPlainText().isEmpty() || m_disassemblyView->lineForAddress(pcVal) < 0)) {
        const QString disasmText = m_elfInspector->disassembleRange(pcVal, 256);
        if (!disasmText.isEmpty() && m_disassemblyView->toPlainText() != disasmText) {
            m_disassemblyView->updateDisassembly(disasmText, m_elfInspector->lastDecodedInstructions());
        }
    }
    m_disassemblyView->setCurrentAddress(pcVal);
    m_disassemblyView->setActiveSteppingRank(rankId, pcVal);
    m_disassemblyView->raise(); m_disassemblyView->setFocus();
    if (m_stepModeController.isSourcelessFrame()) {
        if (m_editorTabManager) m_editorTabManager->clearAllExecutionLines();
        else if (SourceCodeView* sv = getSourceCodeView()) sv->highlightExecutionLine(-1);
    }
    const QString pcHex = QStringLiteral("0x%1").arg(pcVal, 0, 16);
    if (m_seekBar && m_seekBar->text() != pcHex) m_seekBar->setText(pcHex);
    const QString statusTag = (!funcName.isEmpty() && funcName != QLatin1String("??"))
                                  ? QStringLiteral("STOPPED (%1)").arg(funcName)
                                  : QStringLiteral("STOPPED (ASM)");
    updateStatusTelemetry(pcHex, statusTag);
}

/** @brief Updates workspace views upon receiving live state changes for an MPI rank. */
void MainWindow::onRankStateChanged(int rankId, const RankState& state) {
    const bool hadPrev = m_latestStates.contains(rankId);
    const RankState prev = hadPrev ? m_latestStates[rankId] : RankState{};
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
          gridlock::core::DeadlockAnalyzer::hasFinalizeFrame(m_cachedStackFrames.value(rankId)) ||
          (m_deadlockAnalyzer && m_deadlockAnalyzer->isRankFinalizing(rankId) && !effectiveState.isRunning())));
    if (isFinalizeRank) {
        effectiveState.setExecutionState(RankExecutionState::Finalizing);
        if (effectiveState.currentFunction.isEmpty() ||
            gridlock::core::DeadlockAnalyzer::isFinalizeFrame(effectiveState.currentFunction)) {
            effectiveState.currentFunction = QStringLiteral("MPI_Finalize");
        }
        uint64_t finAnchor = effectiveState.userAnchorAddress;
        if (finAnchor == 0ULL && effectiveState.userAnchorLine > 0) {
            if (m_elfInspector && m_elfInspector->isValid() && !effectiveState.userAnchorFile.isEmpty()) {
                finAnchor = m_elfInspector->sourceLocationToAddress(effectiveState.userAnchorFile, effectiveState.userAnchorLine);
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
    m_latestStates[rankId] = effectiveState;
    if (isNewStop) {
        auto& reg = gridlock::core::execution::EventPointRegistry::instance();
        const QString stopFileAbs = effectiveState.currentFile.trimmed().isEmpty()
                                        ? QString()
                                        : QFileInfo(effectiveState.currentFile.trimmed()).absoluteFilePath();
        const QString stopFileBase = stopFileAbs.isEmpty() ? QString() : QFileInfo(stopFileAbs).fileName();
        const QString stopFunc = effectiveState.currentFunction.trimmed();
        bool recordedAnyHit = false;
        for (const auto& ep : reg.allEventPoints()) {
            using gridlock::core::execution::EventPointType;
            if (!ep.enabled || ep.type == EventPointType::Timepoint) continue;
            if (!ep.scope.matchesRank(rankId)) continue;
            bool matched = false;
            if ((ep.type == EventPointType::SourceBreakpoint || ep.type == EventPointType::Tracepoint) &&
                ep.line > 0 && ep.line == effectiveState.currentLine && !stopFileAbs.isEmpty()) {
                const QString epAbs = QFileInfo(ep.file.trimmed()).absoluteFilePath();
                matched = (epAbs == stopFileAbs) || (!stopFileBase.isEmpty() && QFileInfo(epAbs).fileName() == stopFileBase);
            } else if (ep.type == EventPointType::SymbolicBreakpoint && !ep.symbol.trimmed().isEmpty() && !stopFunc.isEmpty()) {
                const QString sym = ep.symbol.trimmed();
                matched = (stopFunc == sym || stopFunc.endsWith(QStringLiteral("::") + sym));
            } else if (ep.type == EventPointType::MpiEvent && !ep.mpiSymbolFilter.trimmed().isEmpty() && !stopFunc.isEmpty()) {
                const QString msym = ep.mpiSymbolFilter.trimmed();
                matched = (stopFunc == msym || stopFunc == (QLatin1Char('P') + msym));
            }
            if (!matched) continue;
            const uint64_t hitNum = reg.incrementHitCount(ep.id);
            gridlock::core::execution::HitHistoryRecord rec;
            rec.eventPointId = ep.id;
            rec.displayCode = ep.displayCode;
            rec.type = ep.type;
            rec.target = ep.effectiveTargetLabel();
            rec.rank = rankId;
            rec.hitNumber = hitNum;
            rec.timestampMs = QDateTime::currentMSecsSinceEpoch();
            rec.suspended = true;
            (void)gridlock::core::execution::HitHistoryStore::instance().append(std::move(rec));
            for (uint64_t depId : reg.activateDependentsOf(ep.id)) {
                if (const auto depSpec = reg.eventPoint(depId); depSpec.has_value() && m_coordinator) {
                    EventPointEditorDialog::syncSpecToCoordinator(*depSpec, m_coordinator);
                }
            }
            recordedAnyHit = true;
        }
        if (recordedAnyHit && m_executionControlDock && m_executionControlDock->isUiBuilt()) {
            m_executionControlDock->refreshFromRegistry();
        }
    }
    if (effectiveState.isExited()) {
        m_cachedStackFrames.remove(rankId);
        if (m_callStackDockWidget) m_callStackDockWidget->removeParallelRank(rankId);
    }
    if (effectiveState.isRunning()) {
        m_cachedStackFrames.remove(rankId);
        m_selectedFrameLevel[rankId] = 0;
        effectiveState.registers.remove(16);
        effectiveState.currentFunction.clear();
        effectiveState.currentFile.clear();
        effectiveState.currentLine = 0;
        effectiveState.userAnchorAddress = 0ULL;
        effectiveState.userAnchorFile.clear();
        effectiveState.userAnchorLine = 0;
        m_latestStates[rankId] = effectiveState;
        if (rankId == m_focusedRank && m_editorTabManager) m_editorTabManager->clearInlineVariableValues();
        if (m_variablesDockWidget && m_variablesDockWidget->currentRankId() == rankId) {
            m_variablesDockWidget->clearForRunningRank(rankId);
        }
    }
    if (m_serverRackView) m_serverRackView->updateRankState(rankId, effectiveState);
    const QString pcAddr = effectiveState.isRunning()
                               ? QStringLiteral("RUNNING...")
                               : effectiveState.registers.value(16, effectiveState.isFinalizing() ? QStringLiteral("MPI_Finalize") : m_currentSeekOrPc);
    bool pcOk = false;
    const uint64_t pcVal = effectiveState.isRunning() ? 0ULL : parseHexToken(pcAddr, &pcOk);
    if (m_gdbConsoleWidget && m_coordinator && m_coordinator->processCount() > 0) m_gdbConsoleWidget->ensureRankCount(m_coordinator->processCount());
    if (m_mpiDiagnosticsWidget) {
        const QString diagStatus = effectiveState.isFinalizing()
                                       ? QStringLiteral("FINALIZING")
                                       : (effectiveState.isStopped()
                                              ? QStringLiteral("PAUSED")
                                              : effectiveState.displayStateName());
        const qint64 livePid = m_coordinator ? m_coordinator->pidForRank(rankId) : 0;
        QString activePrim = effectiveState.isFinalizing()
                                 ? QStringLiteral("MPI_Finalize")
                                 : (effectiveState.currentFunction.isEmpty() ? QStringLiteral("main") : effectiveState.currentFunction);
        if (!effectiveState.isFinalizing()) {
            for (const auto& fr : m_cachedStackFrames.value(rankId)) {
                if (fr.function.startsWith(QStringLiteral("MPI_")) || fr.function.startsWith(QStringLiteral("PMPI_")) ||
                    fr.function.contains(QStringLiteral("barrierWait"))) { activePrim = fr.function; break; }
            }
        }
        const QString locStr = (!gridlock::mi::isMissingSourceFile(effectiveState.currentFile) && effectiveState.currentLine > 0)
            ? QStringLiteral("%1:%2 (0x%3)").arg(QFileInfo(effectiveState.currentFile).fileName()).arg(effectiveState.currentLine).arg(pcOk ? pcVal : 0ULL, 8, 16, QChar('0'))
            : ((diagStatus == QLatin1String("RUNNING") && (!pcOk || pcVal == 0ULL)) ? QStringLiteral("running") : QStringLiteral("0x%1").arg(pcOk ? pcVal : 0ULL, 8, 16, QChar('0')));
        m_mpiDiagnosticsWidget->updateLiveRankRow(rankId, livePid, diagStatus.isEmpty() ? QStringLiteral("IDLE") : diagStatus,
            activePrim, effectiveState.isFinalizing() ? QStringLiteral("FINALIZE WAIT") : QStringLiteral("LIVE"),
            locStr, m_coordinator ? (std::max)(1, m_coordinator->processCount()) : 1);
    }
    if (rankId == m_focusedRank) {
        if (m_disassemblyView && !effectiveState.disassemblyText.isEmpty() && (!m_useRealBinaryTarget || !pcOk || pcVal == 0ULL || m_disassemblyView->lineForAddress(pcVal) < 0))
            m_disassemblyView->updateDisassembly(effectiveState.disassemblyText);
        if (m_disassemblyView) {
            if (effectiveState.isRunning()) {
                m_disassemblyView->setCurrentAddress(0ULL);
                m_disassemblyView->setActiveSteppingRank(rankId, 0ULL);
            } else if (pcOk && pcVal != 0ULL) {
                m_disassemblyView->setCurrentAddress(pcVal);
                m_disassemblyView->setActiveSteppingRank(rankId, pcVal);
            }
        }
        updateStatusTelemetry(pcAddr, effectiveState.isUnknown() ? m_currentTargetState : effectiveState.displayStateName());
        refreshStatusBarMemoryTelemetry();
        if (m_registerView && !state.registers.isEmpty()) m_registerView->updateRegisters(state);
        if (effectiveState.isStopped() || effectiveState.isFinalizing()) {
            const bool isFinalizing = effectiveState.isFinalizing();
            const QString stopFile = (isFinalizing && !effectiveState.userAnchorFile.isEmpty()) ? effectiveState.userAnchorFile : effectiveState.currentFile;
            const int stopLine = (isFinalizing && effectiveState.userAnchorLine > 0) ? effectiveState.userAnchorLine : effectiveState.currentLine;
            const bool asmStep = m_stepModeController.updateForStoppedFrame(stopFile, stopLine, gridlock::core::ConfigManager::instance().sourceSubstitutions());
            syncAssemblyStepModeBadge();
            if (!isFinalizing) {
                handleStoppedFrameViewMode(asmStep, rankId, pcOk ? pcVal : 0ULL, effectiveState.currentFunction);
                if (m_variablesDockWidget) {
                    const QList<std::pair<QString, QString>> regs =
                        m_registerView ? m_registerView->orderedRegisters() : QList<std::pair<QString, QString>>{};
                    const auto arch = m_registerView ? m_registerView->effectiveArchitecture()
                                                     : gridlock::core::hpc::CpuArch::Unknown;
                    m_variablesDockWidget->updateAssemblyInspectionContext(rankId, asmStep, arch, regs);
                }
            }
            if (!m_stepModeController.isSourcelessFrame() && stopLine > 0) {
                const QString resolvedFile = m_stepModeController.resolvedSourcePath();
                if (isNewStop && !m_suppressExecutionTabSwitch) {
                    SourceCodeView* view = (QFileInfo::exists(resolvedFile) && m_editorTabManager) ? m_editorTabManager->openFile(resolvedFile) : getSourceCodeView();
                    if (view) { syncTabBreakpointMetadata(view); view->highlightCurrentLine(stopLine); view->highlightExecutionLine(stopLine); refreshInlineRankLenses(); }
                    if (m_editorTabManager) for (SourceCodeView* sv : m_editorTabManager->viewsForFile(resolvedFile)) if (sv && sv != view) { syncTabBreakpointMetadata(sv); sv->setExecutionLineOnly(stopLine); }
                } else if (m_editorTabManager) {
                    for (SourceCodeView* sv : m_editorTabManager->viewsForFile(resolvedFile)) if (sv) sv->setExecutionLineOnly(stopLine);
                }
            }
        }
    }
    if (m_differentialGrid) m_differentialGrid->setVariableData(rankId, state.variableWatches);
    if (m_debugSessionActive && m_coordinator && m_coordinator->processCount() > 0) {
        const int procCount = m_coordinator->processCount();
        bool allExited = true;
        for (int r = 0; r < procCount; ++r)
            if (!m_latestStates.contains(r) || !m_latestStates[r].isExited()) { allExited = false; break; }
        if (allExited) {
            m_debugSessionActive = false; m_initialAsmMemSyncDone = false; m_stepModeController.reset(); syncAssemblyStepModeBadge(); m_cachedStackFrames.clear(); m_cachedThreads.clear(); m_selectedFrameLevel.clear();
            clearAllInspectionDocks(m_variablesDockWidget, m_registerView, m_callStackDockWidget, m_mpiDiagnosticsWidget, networkLog(), m_memView, m_differentialGrid);
            if (m_editorTabManager) { m_editorTabManager->clearInlineVariableValues(); m_editorTabManager->clearAllExecutionLines(); }
            else if (SourceCodeView* sv = getSourceCodeView()) sv->highlightExecutionLine(-1);
            updateDebugToolbarState(); syncRankCountChrome(procCount);
            if (m_remoteAttachSession) {
                const QString msg = QStringLiteral("[Remote Session] All %1 remote rank(s) exited cleanly.").arg(procCount);
                if (m_gdbConsoleWidget) m_gdbConsoleWidget->appendDebuggerConsoleOutput(-1, msg, false);
                appendProgramOutput(-1, msg, false); flushProgramOutputBatch();
                updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("EXITED (REMOTE - %1 RANK%2)").arg(procCount).arg(procCount > 1 ? QStringLiteral("S") : QString()));
            } else {
                updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("EXITED (0)"));
            }
        }
    }
    if (rankId == m_focusedRank && effectiveState.isStopped()) m_singleRankStepInFlight = false;
    if (!m_autoFocusCheckPending && !m_syncingFocusedRank && gridlock::core::ConfigManager::instance().autoFocusStoppedRank()) {
        m_autoFocusCheckPending = true;
        QTimer::singleShot(0, this, [this]() {
            m_autoFocusCheckPending = false;
            if (m_isClosing || m_isShuttingDown || m_syncingFocusedRank || m_singleRankStepInFlight ||
                !gridlock::core::ConfigManager::instance().autoFocusStoppedRank()) return;
            const auto focusedIt = m_latestStates.find(m_focusedRank);
            if (focusedIt != m_latestStates.end() && focusedIt->second.isStopped()) return;
            int nextStoppedRank = -1;
            for (const auto& [rk, st] : m_latestStates) {
                if (st.isStopped() && (nextStoppedRank < 0 || rk < nextStoppedRank)) nextStoppedRank = rk;
            }
            if (nextStoppedRank >= 0 && nextStoppedRank != m_focusedRank) setFocusedRank(nextStoppedRank);
        });
    }
}

/** @brief Delegates legacy rank-selection slots directly to the master `setFocusedRank()` hub. */
void MainWindow::onRankSelected(int rankId) { setFocusedRank(rankId); }

/** @brief Master rank-focus hub synchronizing all docks, dialogs, toolbar state, and views without signal loops. */
void MainWindow::setFocusedRank(int rank) {
    if (m_syncingFocusedRank) return;
    m_syncingFocusedRank = true;
    const int target = (std::max)(0, rank); const bool changed = (m_focusedRank != target); m_focusedRank = target;
    const int effRanks = (m_coordinator && m_coordinator->processCount() > 0) ? m_coordinator->processCount() : (std::max)(m_rankCountSpin ? m_rankCountSpin->value() : 1, target + 1);
    if (m_serverRackView && m_serverRackView->selectedRank() != target && target < m_serverRackView->count()) {
        QSignalBlocker sb(m_serverRackView); m_serverRackView->selectRank(target);
    }
    if (m_variablesDockWidget) m_variablesDockWidget->setFocusedRank(target, effRanks);
    if (m_registerView) m_registerView->setFocusedRank(target);
    if (m_memView) m_memView->setFocusedRank(target, effRanks);
    if (m_arrayPlotDialog) m_arrayPlotDialog->setFocusedRank(target);
    if (m_pointerGraphDialog) m_pointerGraphDialog->setFocusedRank(target);
    if (m_checkpointDialog) m_checkpointDialog->setFocusedRank(target);
    if (auto* recBtn = findChild<QPushButton*>(QStringLiteral("toolbarRecordHistoryBtn"))) {
        QSignalBlocker sb(recBtn); recBtn->setChecked(m_coordinator && m_coordinator->isReverseRecordingEnabled(target));
    }
    if (changed && m_editorTabManager) m_editorTabManager->clearInlineVariableValues();
    updateDebugToolbarState();
    syncExecutionScopeUi();
    if (m_editorTabManager) m_editorTabManager->setActiveFocusRank(target);
    if (m_callStackDockWidget) {
        m_callStackDockWidget->setThreads(m_cachedThreads.value(target));
        m_callStackDockWidget->setStackFrames(m_cachedStackFrames.value(target), m_selectedFrameLevel.value(target, 0));
    }
    if (m_latestStates.count(target)) {
        const auto& state = m_latestStates[target];
        const bool previewRunningWithPc = m_previewFixtureOnly && state.isRunning() && state.registers.contains(16);
        const QString pcAddr = (state.isRunning() && !previewRunningWithPc)
                                   ? QStringLiteral("RUNNING...")
                                   : state.registers.value(16, state.isFinalizing() ? QStringLiteral("MPI_Finalize") : m_currentSeekOrPc);
        bool pcOk = false;
        const uint64_t pcVal = (state.isRunning() && !previewRunningWithPc) ? 0ULL : parseHexToken(pcAddr, &pcOk);
        const uint64_t focusPc = (state.isFinalizing() && state.userAnchorAddress != 0ULL) ? state.userAnchorAddress : pcVal;
        const bool focusPcOk = (state.isFinalizing() && state.userAnchorAddress != 0ULL) ? true : pcOk;
        updateStatusTelemetry(pcAddr, state.isUnknown() ? m_currentTargetState : state.displayStateName());
        refreshStatusBarMemoryTelemetry();
        if (m_disassemblyView && !state.disassemblyText.isEmpty() && (!m_useRealBinaryTarget || !focusPcOk || focusPc == 0ULL || m_disassemblyView->lineForAddress(focusPc) < 0))
            m_disassemblyView->updateDisassembly(state.disassemblyText);
        if (m_disassemblyView) {
            if (state.isRunning() && !previewRunningWithPc) {
                m_disassemblyView->setCurrentAddress(0ULL);
                m_disassemblyView->setActiveSteppingRank(target, 0ULL);
            } else if (focusPcOk && focusPc != 0ULL) {
                m_disassemblyView->setCurrentAddress(focusPc);
                m_disassemblyView->setActiveSteppingRank(target, focusPc);
            }
        }
        if (state.isFinalizing()) {
            const QString anchorFile = !state.userAnchorFile.isEmpty() ? state.userAnchorFile : state.currentFile;
            const int anchorLine = (state.userAnchorLine > 0) ? state.userAnchorLine : state.currentLine;
            if (!gridlock::mi::isMissingSourceFile(anchorFile) && anchorLine > 0) {
                SourceCodeView* view = (QFileInfo::exists(anchorFile) && m_editorTabManager)
                                           ? m_editorTabManager->openFile(anchorFile) : getSourceCodeView();
                if (view) { syncTabBreakpointMetadata(view); view->highlightCurrentLine(anchorLine); view->highlightExecutionLine(anchorLine); }
            }
        }
        if (state.isStopped()) {
            if (state.disassemblyText.isEmpty())
                if (auto* gdbCoord = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) gdbCoord->requestDisassemblyFallback(target);
            if (m_coordinator) m_coordinator->requestStackAndThreads(target);
            if (gridlock::mi::isMissingSourceFile(state.currentFile)) {
                if (pcOk && pcVal != 0ULL) focusDisassemblyFallbackForStop(target, pcVal, state.currentFunction);
            } else if (state.currentLine > 0) {
                SourceCodeView* view = (QFileInfo::exists(state.currentFile) && m_editorTabManager)
                                           ? m_editorTabManager->openFile(state.currentFile) : getSourceCodeView();
                if (view) { syncTabBreakpointMetadata(view); view->highlightCurrentLine(state.currentLine); view->highlightExecutionLine(state.currentLine); }
                if (m_editorTabManager) {
                    for (SourceCodeView* sv : m_editorTabManager->viewsForFile(state.currentFile)) {
                        if (sv && sv != view) { syncTabBreakpointMetadata(sv); sv->setExecutionLineOnly(state.currentLine); }
                    }
                }
            }
        }
        if (m_differentialGrid) m_differentialGrid->setVariableData(target, state.variableWatches);
        if (m_registerView && !state.registers.isEmpty()) m_registerView->updateRegisters(state);
    } else {
        updateStatusTelemetry(); refreshStatusBarMemoryTelemetry();
    }
    m_syncingFocusedRank = false;
    if (changed) emit focusedRankChanged(m_focusedRank);
}

/** @brief Records per-rank breakpoint metadata and stages rank-filter hints for coordinator insertion. */
void MainWindow::onRankBreakpointChanged(const QString& file, int line, bool isSet, int rankFilter, const QString& condition) {
    if (file.isEmpty() || line <= 0) return;
    const QFileInfo fi(file);
    const QString absPath = fi.absoluteFilePath(), canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
    if (isSet) {
        auto meta = m_breakpointRankMeta[absPath].value(line);
        meta.rankFilter = rankFilter < 0 ? -1 : rankFilter;
        meta.condition = condition.trimmed();
        m_breakpointRankMeta[absPath][line] = meta;
        if (canonPath != absPath) m_breakpointRankMeta[canonPath][line] = meta;
        m_persistentBreakpoints[absPath].insert(line);
    } else {
        m_breakpointRankMeta[absPath].remove(line);
        if (canonPath != absPath) m_breakpointRankMeta[canonPath].remove(line);
        m_persistentBreakpoints[absPath].remove(line);
    }
    gridlock::core::ConfigManager::instance().saveBreakpoints(m_persistentBreakpoints);
    persistBreakpointMetadataToConfig();
    refreshBreakpointsDock();
    if (m_coordinator) {
        m_coordinator->setProperty("gl_pending_bp_rank_key", QString("%1:%2").arg(absPath).arg(line));
        m_coordinator->setProperty("gl_pending_bp_rank_val", rankFilter < 0 ? -1 : rankFilter);
    }
}

/** @brief Restores cached per-rank breakpoint colors/conditions onto an open SourceCodeView tab. */
void MainWindow::syncTabBreakpointMetadata(SourceCodeView* view) const {
    if (!view || view->currentFile().isEmpty()) return;
    QScopedValueRollback<bool> restoreGuard(m_restoringEventPoints, true);
    const QFileInfo fi(view->currentFile());
    const QString absPath = fi.absoluteFilePath(), canonPath = fi.canonicalFilePath().isEmpty() ? absPath : fi.canonicalFilePath();
    const QHash<int, BreakpointRankMeta>& stored = m_breakpointRankMeta.contains(canonPath) ? m_breakpointRankMeta[canonPath] : m_breakpointRankMeta.value(absPath);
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
    stopNonDebugRunProcess();
    if (!m_isShuttingDown) shutdownActiveSessionSync();
    m_isClosing = true;
    if (m_buildDiagnosticsDock) m_buildDiagnosticsDock->cancelBuild();
    if (qApp) qApp->removeEventFilter(this);
    if (m_mcpServerHost) { m_mcpServerHost->stopSseServer(); m_mcpServerHost->setCoordinator(nullptr); m_mcpServerHost->setAnalyzers(nullptr, nullptr, nullptr); }
    teardownMpiQueueRoutes(); setElfInspector(nullptr); delete m_deadlockAnalyzer; m_deadlockAnalyzer = nullptr; delete m_collectiveAnalyzer; m_collectiveAnalyzer = nullptr;
    if (m_coordinator) QObject::disconnect(m_coordinator, nullptr, this, nullptr);
    if (m_ownedCoordinator) {
        m_ownedCoordinator->blockSignals(true); m_ownedCoordinator->terminateSession();
        delete m_ownedCoordinator; m_ownedCoordinator = nullptr;
    }
    m_coordinator = nullptr; m_callStackDockWidget = nullptr; m_mpiDiagnosticsWidget = nullptr;
    m_gdbConsoleWidget = nullptr; m_variablesDockWidget = nullptr; m_serverRackView = nullptr;
    m_projectExplorerWidget = nullptr; m_symbolsDockWidget = nullptr; m_editorTabManager = nullptr; m_pointerGraphDialog = nullptr;
    m_arrayPlotDialog = nullptr; m_signalCatchpointDialog = nullptr; m_checkpointDialog = nullptr;
}

}  // namespace gridlock::ui
