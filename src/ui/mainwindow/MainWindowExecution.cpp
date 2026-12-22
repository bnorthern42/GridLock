/**
 * @file MainWindowExecution.cpp
 * @brief Target validation, coordinator sync, execution scope control, and stepping workflows.
 *
 * Implements launch executable validation, backend engine synchronization, All Ranks vs Focused
 * Rank execution scope, and source/instruction/reverse/non-linear stepping workflows. Live rank
 * state dispatch, rank focus sync, per-rank breakpoint metadata, and destructor teardown live in
 * MainWindowRankSync.cpp.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"

#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/mpi/ServerRackView.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QSpinBox>

namespace gridlock::ui {

/** @brief Verifies that @p targetPath exists, is a regular file (not a directory), and is executable (`0755` if just built) before launching GDB/mpiexec. */
bool validateTargetExecutableForLaunch(const QString& targetPath, bool wasJustCompiled, QString* errorOut) {
    const QString trimmed = targetPath.trimmed();
    if (trimmed.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("No runnable target binary is selected.");
        return false;
    }
    QFileInfo fi(trimmed);
    if (!fi.exists()) {
        if (errorOut) *errorOut = QStringLiteral("Target binary does not exist: %1").arg(fi.absoluteFilePath());
        return false;
    }
    if (fi.isDir()) {
        if (errorOut) *errorOut = QStringLiteral("Target is a directory: %1").arg(fi.absoluteFilePath());
        return false;
    }
    if (!fi.isFile()) {
        if (errorOut) *errorOut = QStringLiteral("Target is not a regular file: %1").arg(fi.absoluteFilePath());
        return false;
    }
    if (wasJustCompiled && !fi.isExecutable()) {
        QFile::setPermissions(fi.absoluteFilePath(), QFile::permissions(fi.absoluteFilePath()) | QFileDevice::ReadOwner |
            QFileDevice::WriteOwner | QFileDevice::ExeOwner | QFileDevice::ReadGroup | QFileDevice::ExeGroup |
            QFileDevice::ReadOther | QFileDevice::ExeOther);
        fi.refresh();
    }
    if (!fi.isExecutable()) {
        if (errorOut) *errorOut = QStringLiteral("Target is not executable: %1").arg(fi.absoluteFilePath());
        return false;
    }
    return true;
}

/** @brief Synchronizes `m_coordinator` with `ConfigManager::instance().debuggerEngine()` when idle. */
void MainWindow::syncCoordinatorWithConfig() {
    if (m_state->debug.debugSessionActive) return;
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString desired = (cfg.debuggerEngine().trimmed().toLower() == QStringLiteral("lldb-dap")) ? QStringLiteral("lldb-dap") : QStringLiteral("gdb");
    auto pushExecutionContext = [&]() {
        if (!m_state->debug.coordinator) return;
        const auto ps = cfg.loadProjectSettings();
        const QString targetBin = activeTargetBinaryPath();
        QString args = cfg.programArgs(targetBin);
        if (args.isEmpty() && targetBin.isEmpty()) {
            args = !ps.targetArguments.isEmpty() ? ps.targetArguments : QString::fromStdString(ps.programArguments);
        }
        const QString wd = QString::fromStdString(ps.workingDirectory).trimmed();
        m_state->debug.coordinator->setTargetExecutionContext(args, wd.isEmpty() ? m_state->debug.activeWorkspaceDir : wd);
    };
    if (m_state->debug.coordinator && m_state->debug.coordinator->activeEngineName() == desired) { pushExecutionContext(); syncMcpServerFromSettings(); return; }
    setCoordinator(nullptr);
    if (m_state->debug.ownedCoordinator) { m_state->debug.ownedCoordinator->terminateSession(); delete m_state->debug.ownedCoordinator; m_state->debug.ownedCoordinator = nullptr; }
    m_state->debug.ownedCoordinator = (desired == QStringLiteral("lldb-dap")) ? static_cast<IBackendCoordinator*>(new DapCoordinator(this))
                                                                 : static_cast<IBackendCoordinator*>(new gridlock::GdbRankCoordinator(this));
    setCoordinator(m_state->debug.ownedCoordinator);
    pushExecutionContext();
    syncMcpServerFromSettings();
}

bool MainWindow::isAllRanksExecutionScope() const {
    const int ranks = (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0) ? m_state->debug.coordinator->processCount() : (m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : 1);
    return ranks > 1 && activeExecutionSubGroupKind() == gridlock::core::hpc::RankSubGroupKind::AllRanks;
}

int MainWindow::executionTargetRank() const { return isAllRanksExecutionScope() ? -1 : activeSteppingRank(); }

gridlock::core::hpc::RankSubGroupKind MainWindow::activeExecutionSubGroupKind() const {
    using SubGrp = gridlock::core::hpc::RankSubGroupKind;
    if (!m_state->chrome.executionScopeCombo || m_state->chrome.executionScopeCombo->currentIndex() < 0) return SubGrp::AllRanks;
    const int data = m_state->chrome.executionScopeCombo->currentData().toInt();
    if (data == static_cast<int>(SubGrp::AllRanks)) return SubGrp::AllRanks;
    if (data == static_cast<int>(SubGrp::Root)) return SubGrp::Root;
    if (data == static_cast<int>(SubGrp::Workers)) return SubGrp::Workers;
    if (data == static_cast<int>(SubGrp::Stopped)) return SubGrp::Stopped;
    if (data == static_cast<int>(SubGrp::Diverged)) return SubGrp::Diverged;
    if (data == static_cast<int>(SubGrp::Custom)) return SubGrp::Custom;
    return SubGrp::FocusedRank;
}

QSet<int> MainWindow::activeExecutionSubGroupRanks() const {
    const int ranks = (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0)
                          ? m_state->debug.coordinator->processCount()
                          : (m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : 1);
    return gridlock::core::hpc::RankSubGroupResolver::resolveRanks(
        activeExecutionSubGroupKind(), ranks, activeSteppingRank(), m_state->debug.latestStates, m_state->debug.customRankSubsetSpec);
}

void MainWindow::setExecutionRankSubGroup(gridlock::core::hpc::RankSubGroupKind kind, const QString& customSpec) {
    using SubGrp = gridlock::core::hpc::RankSubGroupKind;
    if (kind == SubGrp::Custom && !customSpec.trimmed().isEmpty()) {
        m_state->debug.customRankSubsetSpec = customSpec.trimmed();
    }
    if (m_state->chrome.executionScopeCombo) {
        QSignalBlocker sb(m_state->chrome.executionScopeCombo);
        const int targetVal = (kind == SubGrp::FocusedRank) ? activeSteppingRank() : static_cast<int>(kind);
        for (int i = 0; i < m_state->chrome.executionScopeCombo->count(); ++i) {
            if ((kind == SubGrp::FocusedRank && i == 1) || m_state->chrome.executionScopeCombo->itemData(i).toInt() == targetVal) {
                m_state->chrome.executionScopeCombo->setCurrentIndex(i);
                break;
            }
        }
    }
    syncExecutionScopeUi();
}

void MainWindow::handleExecutionScopeComboChanged(int index) {
    if (m_state->debug.syncingScopeUi || !m_state->chrome.executionScopeCombo || index < 0) return;
    if (m_state->chrome.executionScopeCombo->itemData(index).toInt() == static_cast<int>(gridlock::core::hpc::RankSubGroupKind::Custom)) {
        bool ok = false;
        const QString spec = QInputDialog::getText(
            this, QStringLiteral("Custom Rank Sub-Group"),
            QStringLiteral("Enter rank indices or ranges (e.g. 0, 2-5, 7):"),
            QLineEdit::Normal, m_state->debug.customRankSubsetSpec.isEmpty() ? QStringLiteral("0,1") : m_state->debug.customRankSubsetSpec, &ok).trimmed();
        if (ok && !spec.isEmpty()) {
            m_state->debug.customRankSubsetSpec = spec;
        } else if (m_state->debug.customRankSubsetSpec.isEmpty()) {
            QSignalBlocker sb(m_state->chrome.executionScopeCombo);
            m_state->chrome.executionScopeCombo->setCurrentIndex(0);
        }
    }
    syncExecutionScopeUi();
}

void MainWindow::setExecutionScopeAllRanks(bool allRanks) {
    if (m_state->chrome.executionScopeCombo) m_state->chrome.executionScopeCombo->setCurrentIndex(allRanks ? 0 : 1);
    syncExecutionScopeUi(); markSessionDirty();
}

void MainWindow::syncExecutionScopeUi() {
    if (m_state->debug.syncingScopeUi) return;
    m_state->debug.syncingScopeUi = true;
    const int ranks = (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0) ? m_state->debug.coordinator->processCount() : (m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : 1);
    const int focused = activeSteppingRank();
    if (m_state->chrome.executionScopeCombo && m_state->chrome.executionScopeCombo->count() >= 2) {
        QSignalBlocker sb(m_state->chrome.executionScopeCombo);
        m_state->chrome.executionScopeCombo->setItemText(1, QStringLiteral("Rank %1").arg(focused));
        m_state->chrome.executionScopeCombo->setItemData(1, focused);
        if (m_state->chrome.executionScopeCombo->count() >= 7) {
            m_state->chrome.executionScopeCombo->setItemText(6, gridlock::core::hpc::RankSubGroupResolver::displayLabel(
                                                      gridlock::core::hpc::RankSubGroupKind::Custom, focused, m_state->debug.customRankSubsetSpec));
        }
    }
    const bool active = m_state->debug.debugSessionActive || (m_state->debug.coordinator && m_state->debug.coordinator->processCount() > 0);
    const bool showMultiRankControls = active && ranks > 1;
    if (m_state->chrome.executionScopeAction) m_state->chrome.executionScopeAction->setVisible(showMultiRankControls);
    if (auto* paTbAct = findChild<QAction*>(QStringLiteral("actionToolbarPauseAllRanks"))) paTbAct->setVisible(showMultiRankControls);
    const auto subKind = activeExecutionSubGroupKind();
    const bool allRanks = (subKind == gridlock::core::hpc::RankSubGroupKind::AllRanks && ranks > 1);
    const QString scope = gridlock::core::hpc::RankSubGroupResolver::displayLabel(subKind, focused, m_state->debug.customRankSubsetSpec);
    if (m_state->chrome.executionScopeCombo) m_state->chrome.executionScopeCombo->setToolTip(tr("Execution Scope (%1) - governs Continue, Pause, Step Over, Step Into, and Step Out").arg(scope));
    if (m_state->debug.coordinator) m_state->debug.coordinator->setProperty("gl_scoped_continue_rank", allRanks ? -1 : focused);
    if (m_state->chrome.serverRackView) {
        if (subKind == gridlock::core::hpc::RankSubGroupKind::AllRanks || subKind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
            m_state->chrome.serverRackView->clearRankSubsetFilter();
        } else {
            m_state->chrome.serverRackView->setRankSubsetFilter(activeExecutionSubGroupRanks());
        }
    }
    if (m_state->chrome.pauseAllAction) m_state->chrome.pauseAllAction->setEnabled(active);
    syncExecutionToolbarTooltips();
    m_state->debug.syncingScopeUi = false;
}

/** @brief Dispatches a scoped source-level step-over (`-exec-next` / DAP `next`). */
bool MainWindow::stepOverWorkflow() {
    if (m_state->debug.previewFixtureOnly) return stepInstructionWorkflow();
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    m_state->debug.focusedRank = activeSteppingRank();
    const auto kind = activeExecutionSubGroupKind();
    if (kind == gridlock::core::hpc::RankSubGroupKind::AllRanks || kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
        const int target = executionTargetRank();
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, target < 0 ? QStringLiteral("STEPPING ALL") : QStringLiteral("STEPPING"));
        if (m_state->debug.stepModeController.isAssemblyStepMode()) m_state->debug.coordinator->nextInstruction(target); else m_state->debug.coordinator->stepOver(target < 0 ? -1 : (target + 1));
        return true;
    }
    const QSet<int> targets = activeExecutionSubGroupRanks();
    if (targets.isEmpty()) return false;
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("STEPPING GROUP (%1)").arg(targets.size()));
    for (int r : targets) { if (m_state->debug.stepModeController.isAssemblyStepMode()) m_state->debug.coordinator->nextInstruction(r); else m_state->debug.coordinator->stepOver(r + 1); }
    return true;
}

/** @brief Dispatches a scoped source-level step-into (`-exec-step` / DAP `stepIn`), or `stepi` in Auto-Assembly Step Mode. */
bool MainWindow::stepIntoWorkflow() {
    if (m_state->debug.previewFixtureOnly) return stepInstructionWorkflow();
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    m_state->debug.focusedRank = activeSteppingRank();
    const auto kind = activeExecutionSubGroupKind();
    if (kind == gridlock::core::hpc::RankSubGroupKind::AllRanks || kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
        const int target = executionTargetRank();
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, target < 0 ? QStringLiteral("STEPPING ALL") : QStringLiteral("STEPPING"));
        if (m_state->debug.stepModeController.isAssemblyStepMode()) m_state->debug.coordinator->stepInstruction(target < 0 ? -1 : (target + 1)); else m_state->debug.coordinator->stepInto(target < 0 ? -1 : (target + 1));
        return true;
    }
    const QSet<int> targets = activeExecutionSubGroupRanks();
    if (targets.isEmpty()) return false;
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("STEPPING GROUP (%1)").arg(targets.size()));
    for (int r : targets) { if (m_state->debug.stepModeController.isAssemblyStepMode()) m_state->debug.coordinator->stepInstruction(r + 1); else m_state->debug.coordinator->stepInto(r + 1); }
    return true;
}

/** @brief Dispatches a scoped source-level step-out (`-exec-finish` / DAP `stepOut`). */
bool MainWindow::stepOutWorkflow() {
    if (m_state->debug.previewFixtureOnly) return stepInstructionWorkflow();
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    m_state->debug.focusedRank = activeSteppingRank();
    const auto kind = activeExecutionSubGroupKind();
    if (kind == gridlock::core::hpc::RankSubGroupKind::AllRanks || kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
        const int target = executionTargetRank();
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, target < 0 ? QStringLiteral("STEPPING OUT ALL") : QStringLiteral("STEPPING OUT"));
        m_state->debug.coordinator->stepOut(target < 0 ? -1 : (target + 1));
        return true;
    }
    const QSet<int> targets = activeExecutionSubGroupRanks();
    if (targets.isEmpty()) return false;
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("STEPPING OUT GROUP (%1)").arg(targets.size()));
    for (int r : targets) m_state->debug.coordinator->stepOut(r + 1);
    return true;
}

/** @brief Interrupts execution on the active scope (`All Ranks`, focused `Rank k`, or dynamic sub-group). */
bool MainWindow::pauseRankWorkflow() {
    if (!m_state->debug.coordinator) return false;
    m_state->debug.focusedRank = activeSteppingRank();
    const auto kind = activeExecutionSubGroupKind();
    if (kind == gridlock::core::hpc::RankSubGroupKind::AllRanks || kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
        const int target = executionTargetRank();
        updateStatusTelemetry(m_state->debug.currentSeekOrPc, target < 0 ? QStringLiteral("PAUSED ALL") : QStringLiteral("PAUSED"));
        m_state->debug.coordinator->pauseRank(target);
        return true;
    }
    const QSet<int> targets = activeExecutionSubGroupRanks();
    if (targets.isEmpty()) return false;
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("PAUSED GROUP (%1)").arg(targets.size()));
    for (int r : targets) m_state->debug.coordinator->pauseRank(r);
    return true;
}

/** @brief Interrupts execution across all active ranks (`F6` -> `m_coordinator->haltAll()`). */
bool MainWindow::pauseAllRanksWorkflow() {
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("PAUSED ALL"));
    m_state->debug.coordinator->haltAll(); return true;
}

/** @brief Steps backward over the previous source statement (`-exec-next --reverse` / DAP `stepBack`). */
bool MainWindow::reverseStepOverWorkflow() {
    if (!m_state->debug.debugSessionActive || !m_state->debug.coordinator) return false;
    m_state->debug.focusedRank = activeSteppingRank(); updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("STEPPING BACK"));
    m_state->debug.coordinator->reverseStepOver(m_state->debug.focusedRank); return true;
}

/** @brief Runs backward in recorded execution history (`-exec-continue --reverse` / DAP `reverseContinue`). */
bool MainWindow::reverseContinueWorkflow() {
    if (!m_state->debug.debugSessionActive || !m_state->debug.coordinator) return false;
    m_state->debug.focusedRank = activeSteppingRank(); updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("REVERSE RUNNING"));
    m_state->debug.coordinator->reverseContinue(m_state->debug.focusedRank); return true;
}

/** @brief Steps over a single machine instruction (`nexti` / `-exec-next-instruction`) on the focused MPI rank. */
bool MainWindow::nextInstructionWorkflow() {
    if (m_state->debug.previewFixtureOnly) return stepInstructionWorkflow();
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    m_state->debug.focusedRank = activeSteppingRank(); updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("STEPPING (NEXTI)"));
    m_state->debug.coordinator->nextInstruction(m_state->debug.focusedRank); return true;
}

/** @brief Runs execution until `filePath:lineOneBased` (or active editor/disassembly cursor) is reached (`Ctrl+F10`). */
bool MainWindow::runToCursorWorkflow(const QString& filePath, int lineOneBased) {
    if (filePath.trimmed().isEmpty() && lineOneBased <= 0 && m_state->chrome.disassemblyView) {
        if (QWidget* fw = QApplication::focusWidget(); fw && (fw == m_state->chrome.disassemblyView || m_state->chrome.disassemblyView->isAncestorOf(fw))) {
            if (const uint64_t addr = m_state->chrome.disassemblyView->selectedInstructionAddress(); addr != 0ULL) return runToAddressWorkflow(addr);
        }
    }
    SourceCodeView* sv = sourceCodeView();
    const QString targetFile = !filePath.trimmed().isEmpty() ? filePath.trimmed() : (sv && !sv->currentFile().isEmpty() ? sv->currentFile() : activeTargetSourcePath());
    const int targetLine = (lineOneBased > 0) ? lineOneBased : (sv ? sv->currentLineNumber() : -1);
    if (targetFile.isEmpty() || targetLine <= 0) return false;
    if (m_state->debug.previewFixtureOnly) { if (sv) sv->highlightExecutionLine(targetLine); return true; }
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    m_state->debug.focusedRank = activeSteppingRank(); updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("RUNNING TO CURSOR"));
    m_state->debug.coordinator->runToCursor(targetFile, targetLine, m_state->debug.focusedRank); return true;
}

/** @brief Runs execution until instruction address `*0x<hex>` is reached (`-exec-until *0x...`). */
bool MainWindow::runToAddressWorkflow(uint64_t address) {
    if (address == 0ULL) return false;
    if (m_state->debug.previewFixtureOnly) { if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->seekToAddress(address); return true; }
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    m_state->debug.focusedRank = activeSteppingRank();
    updateStatusTelemetry(QStringLiteral("0x%1").arg(address, 0, 16), QStringLiteral("RUNNING TO ADDR"));
    m_state->debug.coordinator->runToAddress(address, m_state->debug.focusedRank);
    return true;
}

/** @brief Relocates execution PC to `filePath:lineOneBased` (`-exec-jump`) with lexical scope safety confirmation. */
bool MainWindow::jumpToLocationWorkflow(const QString& filePath, int lineOneBased, bool skipPrompt) {
    SourceCodeView* sv = sourceCodeView();
    const QString targetFile = !filePath.trimmed().isEmpty() ? filePath.trimmed() : (sv && !sv->currentFile().isEmpty() ? sv->currentFile() : activeTargetSourcePath());
    if (targetFile.isEmpty() || lineOneBased <= 0) return false;
    const int activeRank = activeSteppingRank();
    const auto stIt = m_state->debug.latestStates.find(activeRank);
    const QString curFunc = (stIt != m_state->debug.latestStates.end()) ? stIt->second.currentFunction : QString();
    int curLine = sv ? sv->executionLine() : -1;
    if (curLine <= 0 && stIt != m_state->debug.latestStates.end()) curLine = stIt->second.currentLine;
    QString srcText = sv ? sv->toPlainText() : QString();
    if (srcText.isEmpty() && QFileInfo::exists(targetFile)) {
        QFile f(targetFile); if (f.open(QIODevice::ReadOnly | QIODevice::Text)) srcText = QString::fromUtf8(f.readAll());
    }
    if (!skipPrompt) {
        if (const QString h = checkJumpLexicalScopeHazard(srcText, curLine, lineOneBased, curFunc);
            !h.isEmpty() && QMessageBox::warning(this, tr("Set Next Statement / Jump Hazard"), h + tr("\n\nProceed with jump anyway?"),
                                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return false;
    }
    if (m_state->debug.previewFixtureOnly) { if (sv) sv->highlightExecutionLine(lineOneBased); return true; }
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    m_state->debug.focusedRank = activeRank; m_state->debug.coordinator->jumpToLocation(targetFile, lineOneBased, activeRank); return true;
}

/** @brief Relocates execution PC to machine instruction @p address (`-exec-jump *0x...`) with safety confirmation. */
bool MainWindow::jumpToAddressWorkflow(uint64_t address, bool skipPrompt) {
    if (address == 0ULL) return false;
    if (!skipPrompt) {
        if (const int ml = addressToSourceLine(address); ml > 0) {
            if (SourceCodeView* sv = sourceCodeView()) {
                if (const QString h = checkJumpLexicalScopeHazard(sv->toPlainText(), sv->executionLine(), ml);
                    !h.isEmpty() && QMessageBox::warning(this, tr("Jump to Instruction Hazard"), h + tr("\n\nJump to 0x%1 anyway?").arg(address, 0, 16),
                                                         QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return false;
            }
        }
    }
    if (m_state->debug.previewFixtureOnly) { if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->seekToAddress(address); return true; }
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    m_state->debug.focusedRank = activeSteppingRank(); m_state->debug.coordinator->jumpToAddress(address, m_state->debug.focusedRank); return true;
}

/** @brief Forces an immediate return from the active/selected frame (`-exec-return [expr]`) on the focused MPI rank. */
bool MainWindow::forceEarlyReturnWorkflow(const QString& explicitExpr, bool promptIfEmpty) {
    if (!m_state->debug.coordinator || (!m_state->debug.debugSessionActive && m_state->debug.coordinator->processCount() <= 0)) return false;
    const int rank = activeSteppingRank();
    const int frameLvl = m_state->chrome.callStackDockWidget ? m_state->chrome.callStackDockWidget->activeFrameLevel() : m_state->debug.selectedFrameLevel.value(rank, 0);
    const QString funcName = (m_state->chrome.callStackDockWidget && !m_state->chrome.callStackDockWidget->activeFrameFunction().isEmpty())
                                 ? m_state->chrome.callStackDockWidget->activeFrameFunction() : QStringLiteral("current frame");
    QString expr = explicitExpr.trimmed();
    if (promptIfEmpty) {
        bool ok = false;
        expr = QInputDialog::getText(this, tr("Force Early Return (Rank %1)").arg(rank),
            tr("Return expression for Frame #%1 (%2) on Rank %3 (leave empty for void):").arg(frameLvl).arg(funcName).arg(rank),
            QLineEdit::Normal, expr, &ok).trimmed();
        if (!ok) return false;
        if (!property("gl_bypass_confirm").toBool() &&
            QMessageBox::warning(this, tr("Confirm Force Early Return"),
                tr("Force immediate return from Frame #%1 (%2) on Rank %3?\n\nRemaining instructions and local destructors in the unwound frame(s) will be skipped.")
                    .arg(frameLvl).arg(funcName).arg(rank), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return false;
    }
    m_state->debug.focusedRank = rank;
    if (m_state->chrome.callStackDockWidget) m_state->debug.coordinator->selectStackFrame(rank, m_state->chrome.callStackDockWidget->activeThreadId(), frameLvl);
    m_state->debug.coordinator->forceEarlyReturn(expr, rank); return true;
}

/** @brief Installs function-symbol regex breakpoints via GDB `rbreak <pattern>`. */
bool MainWindow::insertRegexBreakpointWorkflow(const QString& explicitPattern, bool promptIfEmpty) {
    QString pat = explicitPattern.trimmed();
    if (promptIfEmpty && pat.isEmpty()) {
        bool ok = false;
        pat = QInputDialog::getText(this, tr("Break on Function Regex (rbreak)"),
                                    tr("Function regex pattern (e.g. MPI_.*|Solver::step.*):"), QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok) return false;
    }
    if (pat.isEmpty() || !m_state->debug.coordinator) return false;
    m_state->debug.coordinator->insertRegexBreakpoint(pat); return true;
}

}  // namespace gridlock::ui
