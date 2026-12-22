/**
 * @file MainWindowExecution.cpp
 * @brief Execution scope control, stepping workflows, rank focus sync, and rank state dispatch.
 *
 * Implements backend engine synchronization, All Ranks vs Focused Rank execution scope,
 * source/instruction/reverse/non-linear stepping workflows, live rank state updates,
 * the master setFocusedRank() synchronization hub, per-rank breakpoint metadata, and teardown.
 */

#include "MainWindow.hpp"

#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../core/hpc/analysis/ParallelStackTrie.hpp"
#include "../../core/hpc/gdb/GdbMiParser.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/LaunchConfigManager.hpp"
#include "../../core/mcp/McpServerHost.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/execution_control/ActionPipeline.hpp"
#include "../../core/execution_control/EventPointRegistry.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/debugger/EventPointEditorDialog.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../widgets/console/GdbConsoleWidget.hpp"
#include "../dialogs/plotter/ArrayPlotDialog.hpp"
#include "../dialogs/debugger/CheckpointDialog.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/project/LaunchConfigDialog.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"

#include <algorithm>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QToolBar>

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
    if (m_debugSessionActive) return;
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString desired = (cfg.debuggerEngine().trimmed().toLower() == QStringLiteral("lldb-dap")) ? QStringLiteral("lldb-dap") : QStringLiteral("gdb");
    auto pushExecutionContext = [&]() {
        if (!m_coordinator) return;
        const auto ps = cfg.loadProjectSettings();
        const QString targetBin = activeTargetBinaryPath();
        QString args = cfg.programArgs(targetBin);
        if (args.isEmpty() && targetBin.isEmpty()) {
            args = !ps.targetArguments.isEmpty() ? ps.targetArguments : QString::fromStdString(ps.programArguments);
        }
        const QString wd = QString::fromStdString(ps.workingDirectory).trimmed();
        m_coordinator->setTargetExecutionContext(args, wd.isEmpty() ? m_activeWorkspaceDir : wd);
    };
    if (m_coordinator && m_coordinator->activeEngineName() == desired) { pushExecutionContext(); syncMcpServerFromSettings(); return; }
    setCoordinator(nullptr);
    if (m_ownedCoordinator) { m_ownedCoordinator->terminateSession(); delete m_ownedCoordinator; m_ownedCoordinator = nullptr; }
    m_ownedCoordinator = (desired == QStringLiteral("lldb-dap")) ? static_cast<IBackendCoordinator*>(new DapCoordinator(this))
                                                                 : static_cast<IBackendCoordinator*>(new gridlock::GdbRankCoordinator(this));
    setCoordinator(m_ownedCoordinator);
    pushExecutionContext();
    syncMcpServerFromSettings();
}

bool MainWindow::isAllRanksExecutionScope() const {
    const int ranks = (m_coordinator && m_coordinator->processCount() > 0) ? m_coordinator->processCount() : (m_rankCountSpin ? m_rankCountSpin->value() : 1);
    return ranks > 1 && activeExecutionSubGroupKind() == gridlock::core::hpc::RankSubGroupKind::AllRanks;
}

int MainWindow::executionTargetRank() const { return isAllRanksExecutionScope() ? -1 : activeSteppingRank(); }

gridlock::core::hpc::RankSubGroupKind MainWindow::activeExecutionSubGroupKind() const {
    using SubGrp = gridlock::core::hpc::RankSubGroupKind;
    if (!m_executionScopeCombo || m_executionScopeCombo->currentIndex() < 0) return SubGrp::AllRanks;
    const int data = m_executionScopeCombo->currentData().toInt();
    if (data == static_cast<int>(SubGrp::AllRanks)) return SubGrp::AllRanks;
    if (data == static_cast<int>(SubGrp::Root)) return SubGrp::Root;
    if (data == static_cast<int>(SubGrp::Workers)) return SubGrp::Workers;
    if (data == static_cast<int>(SubGrp::Stopped)) return SubGrp::Stopped;
    if (data == static_cast<int>(SubGrp::Diverged)) return SubGrp::Diverged;
    if (data == static_cast<int>(SubGrp::Custom)) return SubGrp::Custom;
    return SubGrp::FocusedRank;
}

QSet<int> MainWindow::activeExecutionSubGroupRanks() const {
    const int ranks = (m_coordinator && m_coordinator->processCount() > 0)
                          ? m_coordinator->processCount()
                          : (m_rankCountSpin ? m_rankCountSpin->value() : 1);
    return gridlock::core::hpc::RankSubGroupResolver::resolveRanks(
        activeExecutionSubGroupKind(), ranks, activeSteppingRank(), m_latestStates, m_customRankSubsetSpec);
}

void MainWindow::setExecutionRankSubGroup(gridlock::core::hpc::RankSubGroupKind kind, const QString& customSpec) {
    using SubGrp = gridlock::core::hpc::RankSubGroupKind;
    if (kind == SubGrp::Custom && !customSpec.trimmed().isEmpty()) {
        m_customRankSubsetSpec = customSpec.trimmed();
    }
    if (m_executionScopeCombo) {
        QSignalBlocker sb(m_executionScopeCombo);
        const int targetVal = (kind == SubGrp::FocusedRank) ? activeSteppingRank() : static_cast<int>(kind);
        for (int i = 0; i < m_executionScopeCombo->count(); ++i) {
            if ((kind == SubGrp::FocusedRank && i == 1) || m_executionScopeCombo->itemData(i).toInt() == targetVal) {
                m_executionScopeCombo->setCurrentIndex(i);
                break;
            }
        }
    }
    syncExecutionScopeUi();
}

void MainWindow::handleExecutionScopeComboChanged(int index) {
    if (m_syncingScopeUi || !m_executionScopeCombo || index < 0) return;
    if (m_executionScopeCombo->itemData(index).toInt() == static_cast<int>(gridlock::core::hpc::RankSubGroupKind::Custom)) {
        bool ok = false;
        const QString spec = QInputDialog::getText(
            this, QStringLiteral("Custom Rank Sub-Group"),
            QStringLiteral("Enter rank indices or ranges (e.g. 0, 2-5, 7):"),
            QLineEdit::Normal, m_customRankSubsetSpec.isEmpty() ? QStringLiteral("0,1") : m_customRankSubsetSpec, &ok).trimmed();
        if (ok && !spec.isEmpty()) {
            m_customRankSubsetSpec = spec;
        } else if (m_customRankSubsetSpec.isEmpty()) {
            QSignalBlocker sb(m_executionScopeCombo);
            m_executionScopeCombo->setCurrentIndex(0);
        }
    }
    syncExecutionScopeUi();
}

void MainWindow::setExecutionScopeAllRanks(bool allRanks) {
    if (m_executionScopeCombo) m_executionScopeCombo->setCurrentIndex(allRanks ? 0 : 1);
    syncExecutionScopeUi(); markSessionDirty();
}

void MainWindow::syncExecutionScopeUi() {
    if (m_syncingScopeUi) return;
    m_syncingScopeUi = true;
    const int ranks = (m_coordinator && m_coordinator->processCount() > 0) ? m_coordinator->processCount() : (m_rankCountSpin ? m_rankCountSpin->value() : 1);
    const int focused = activeSteppingRank();
    if (m_executionScopeCombo && m_executionScopeCombo->count() >= 2) {
        QSignalBlocker sb(m_executionScopeCombo);
        m_executionScopeCombo->setItemText(1, QStringLiteral("Rank %1").arg(focused));
        m_executionScopeCombo->setItemData(1, focused);
        if (m_executionScopeCombo->count() >= 7) {
            m_executionScopeCombo->setItemText(6, gridlock::core::hpc::RankSubGroupResolver::displayLabel(
                                                      gridlock::core::hpc::RankSubGroupKind::Custom, focused, m_customRankSubsetSpec));
        }
    }
    const bool active = m_debugSessionActive || (m_coordinator && m_coordinator->processCount() > 0);
    const bool showMultiRankControls = active && ranks > 1;
    if (m_executionScopeAction) m_executionScopeAction->setVisible(showMultiRankControls);
    if (auto* paTbAct = findChild<QAction*>(QStringLiteral("actionToolbarPauseAllRanks"))) paTbAct->setVisible(showMultiRankControls);
    const auto subKind = activeExecutionSubGroupKind();
    const bool allRanks = (subKind == gridlock::core::hpc::RankSubGroupKind::AllRanks && ranks > 1);
    const QString scope = gridlock::core::hpc::RankSubGroupResolver::displayLabel(subKind, focused, m_customRankSubsetSpec);
    if (m_executionScopeCombo) m_executionScopeCombo->setToolTip(tr("Execution Scope (%1) - governs Continue, Pause, Step Over, Step Into, and Step Out").arg(scope));
    if (m_coordinator) m_coordinator->setProperty("gl_scoped_continue_rank", allRanks ? -1 : focused);
    if (m_serverRackView) {
        if (subKind == gridlock::core::hpc::RankSubGroupKind::AllRanks || subKind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
            m_serverRackView->clearRankSubsetFilter();
        } else {
            m_serverRackView->setRankSubsetFilter(activeExecutionSubGroupRanks());
        }
    }
    if (m_pauseAllAction) m_pauseAllAction->setEnabled(active);
    syncExecutionToolbarTooltips();
    m_syncingScopeUi = false;
}

static uint64_t parseHexToken(const QString& raw, bool* okOut) {
    const QString tok = raw.section(QLatin1Char(' '), 0, 0);
    return tok.mid(tok.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? 2 : 0).toULongLong(okOut, 16);
}

/** @brief Dispatches a scoped source-level step-over (`-exec-next` / DAP `next`). */
bool MainWindow::stepOverWorkflow() {
    if (m_previewFixtureOnly) return stepInstructionWorkflow();
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    m_focusedRank = activeSteppingRank();
    const auto kind = activeExecutionSubGroupKind();
    if (kind == gridlock::core::hpc::RankSubGroupKind::AllRanks || kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
        const int target = executionTargetRank();
        updateStatusTelemetry(m_currentSeekOrPc, target < 0 ? QStringLiteral("STEPPING ALL") : QStringLiteral("STEPPING"));
        if (m_stepModeController.isAssemblyStepMode()) m_coordinator->nextInstruction(target); else m_coordinator->stepOver(target < 0 ? -1 : (target + 1));
        return true;
    }
    const QSet<int> targets = activeExecutionSubGroupRanks();
    if (targets.isEmpty()) return false;
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("STEPPING GROUP (%1)").arg(targets.size()));
    for (int r : targets) { if (m_stepModeController.isAssemblyStepMode()) m_coordinator->nextInstruction(r); else m_coordinator->stepOver(r + 1); }
    return true;
}

/** @brief Dispatches a scoped source-level step-into (`-exec-step` / DAP `stepIn`), or `stepi` in Auto-Assembly Step Mode. */
bool MainWindow::stepIntoWorkflow() {
    if (m_previewFixtureOnly) return stepInstructionWorkflow();
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    m_focusedRank = activeSteppingRank();
    const auto kind = activeExecutionSubGroupKind();
    if (kind == gridlock::core::hpc::RankSubGroupKind::AllRanks || kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
        const int target = executionTargetRank();
        updateStatusTelemetry(m_currentSeekOrPc, target < 0 ? QStringLiteral("STEPPING ALL") : QStringLiteral("STEPPING"));
        if (m_stepModeController.isAssemblyStepMode()) m_coordinator->stepInstruction(target < 0 ? -1 : (target + 1)); else m_coordinator->stepInto(target < 0 ? -1 : (target + 1));
        return true;
    }
    const QSet<int> targets = activeExecutionSubGroupRanks();
    if (targets.isEmpty()) return false;
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("STEPPING GROUP (%1)").arg(targets.size()));
    for (int r : targets) { if (m_stepModeController.isAssemblyStepMode()) m_coordinator->stepInstruction(r + 1); else m_coordinator->stepInto(r + 1); }
    return true;
}

/** @brief Dispatches a scoped source-level step-out (`-exec-finish` / DAP `stepOut`). */
bool MainWindow::stepOutWorkflow() {
    if (m_previewFixtureOnly) return stepInstructionWorkflow();
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    m_focusedRank = activeSteppingRank();
    const auto kind = activeExecutionSubGroupKind();
    if (kind == gridlock::core::hpc::RankSubGroupKind::AllRanks || kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
        const int target = executionTargetRank();
        updateStatusTelemetry(m_currentSeekOrPc, target < 0 ? QStringLiteral("STEPPING OUT ALL") : QStringLiteral("STEPPING OUT"));
        m_coordinator->stepOut(target < 0 ? -1 : (target + 1));
        return true;
    }
    const QSet<int> targets = activeExecutionSubGroupRanks();
    if (targets.isEmpty()) return false;
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("STEPPING OUT GROUP (%1)").arg(targets.size()));
    for (int r : targets) m_coordinator->stepOut(r + 1);
    return true;
}

/** @brief Interrupts execution on the active scope (`All Ranks`, focused `Rank k`, or dynamic sub-group). */
bool MainWindow::pauseRankWorkflow() {
    if (!m_coordinator) return false;
    m_focusedRank = activeSteppingRank();
    const auto kind = activeExecutionSubGroupKind();
    if (kind == gridlock::core::hpc::RankSubGroupKind::AllRanks || kind == gridlock::core::hpc::RankSubGroupKind::FocusedRank) {
        const int target = executionTargetRank();
        updateStatusTelemetry(m_currentSeekOrPc, target < 0 ? QStringLiteral("PAUSED ALL") : QStringLiteral("PAUSED"));
        m_coordinator->pauseRank(target);
        return true;
    }
    const QSet<int> targets = activeExecutionSubGroupRanks();
    if (targets.isEmpty()) return false;
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("PAUSED GROUP (%1)").arg(targets.size()));
    for (int r : targets) m_coordinator->pauseRank(r);
    return true;
}

/** @brief Interrupts execution across all active ranks (`F6` -> `m_coordinator->haltAll()`). */
bool MainWindow::pauseAllRanksWorkflow() {
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("PAUSED ALL"));
    m_coordinator->haltAll(); return true;
}

/** @brief Steps backward over the previous source statement (`-exec-next --reverse` / DAP `stepBack`). */
bool MainWindow::reverseStepOverWorkflow() {
    if (!m_debugSessionActive || !m_coordinator) return false;
    m_focusedRank = activeSteppingRank(); updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("STEPPING BACK"));
    m_coordinator->reverseStepOver(m_focusedRank); return true;
}

/** @brief Runs backward in recorded execution history (`-exec-continue --reverse` / DAP `reverseContinue`). */
bool MainWindow::reverseContinueWorkflow() {
    if (!m_debugSessionActive || !m_coordinator) return false;
    m_focusedRank = activeSteppingRank(); updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("REVERSE RUNNING"));
    m_coordinator->reverseContinue(m_focusedRank); return true;
}

/** @brief Steps over a single machine instruction (`nexti` / `-exec-next-instruction`) on the focused MPI rank. */
bool MainWindow::nextInstructionWorkflow() {
    if (m_previewFixtureOnly) return stepInstructionWorkflow();
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    m_focusedRank = activeSteppingRank(); updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("STEPPING (NEXTI)"));
    m_coordinator->nextInstruction(m_focusedRank); return true;
}

/** @brief Runs execution until `filePath:lineOneBased` (or active editor/disassembly cursor) is reached (`Ctrl+F10`). */
bool MainWindow::runToCursorWorkflow(const QString& filePath, int lineOneBased) {
    if (filePath.trimmed().isEmpty() && lineOneBased <= 0 && m_disassemblyView) {
        if (QWidget* fw = QApplication::focusWidget(); fw && (fw == m_disassemblyView || m_disassemblyView->isAncestorOf(fw))) {
            if (const uint64_t addr = m_disassemblyView->selectedInstructionAddress(); addr != 0ULL) return runToAddressWorkflow(addr);
        }
    }
    SourceCodeView* sv = sourceCodeView();
    const QString targetFile = !filePath.trimmed().isEmpty() ? filePath.trimmed() : (sv && !sv->currentFile().isEmpty() ? sv->currentFile() : activeTargetSourcePath());
    const int targetLine = (lineOneBased > 0) ? lineOneBased : (sv ? sv->currentLineNumber() : -1);
    if (targetFile.isEmpty() || targetLine <= 0) return false;
    if (m_previewFixtureOnly) { if (sv) sv->highlightExecutionLine(targetLine); return true; }
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    m_focusedRank = activeSteppingRank(); updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("RUNNING TO CURSOR"));
    m_coordinator->runToCursor(targetFile, targetLine, m_focusedRank); return true;
}

/** @brief Runs execution until instruction address `*0x<hex>` is reached (`-exec-until *0x...`). */
bool MainWindow::runToAddressWorkflow(uint64_t address) {
    if (address == 0ULL) return false;
    if (m_previewFixtureOnly) { if (m_disassemblyView) m_disassemblyView->seekToAddress(address); return true; }
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    m_focusedRank = activeSteppingRank();
    updateStatusTelemetry(QStringLiteral("0x%1").arg(address, 0, 16), QStringLiteral("RUNNING TO ADDR"));
    m_coordinator->runToAddress(address, m_focusedRank);
    return true;
}

/** @brief Relocates execution PC to `filePath:lineOneBased` (`-exec-jump`) with lexical scope safety confirmation. */
bool MainWindow::jumpToLocationWorkflow(const QString& filePath, int lineOneBased, bool skipPrompt) {
    SourceCodeView* sv = sourceCodeView();
    const QString targetFile = !filePath.trimmed().isEmpty() ? filePath.trimmed() : (sv && !sv->currentFile().isEmpty() ? sv->currentFile() : activeTargetSourcePath());
    if (targetFile.isEmpty() || lineOneBased <= 0) return false;
    const int activeRank = activeSteppingRank();
    const auto stIt = m_latestStates.find(activeRank);
    const QString curFunc = (stIt != m_latestStates.end()) ? stIt->second.currentFunction : QString();
    int curLine = sv ? sv->executionLine() : -1;
    if (curLine <= 0 && stIt != m_latestStates.end()) curLine = stIt->second.currentLine;
    QString srcText = sv ? sv->toPlainText() : QString();
    if (srcText.isEmpty() && QFileInfo::exists(targetFile)) {
        QFile f(targetFile); if (f.open(QIODevice::ReadOnly | QIODevice::Text)) srcText = QString::fromUtf8(f.readAll());
    }
    if (!skipPrompt) {
        if (const QString h = checkJumpLexicalScopeHazard(srcText, curLine, lineOneBased, curFunc);
            !h.isEmpty() && QMessageBox::warning(this, tr("Set Next Statement / Jump Hazard"), h + tr("\n\nProceed with jump anyway?"),
                                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return false;
    }
    if (m_previewFixtureOnly) { if (sv) sv->highlightExecutionLine(lineOneBased); return true; }
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    m_focusedRank = activeRank; m_coordinator->jumpToLocation(targetFile, lineOneBased, activeRank); return true;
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
    if (m_previewFixtureOnly) { if (m_disassemblyView) m_disassemblyView->seekToAddress(address); return true; }
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    m_focusedRank = activeSteppingRank(); m_coordinator->jumpToAddress(address, m_focusedRank); return true;
}

/** @brief Forces an immediate return from the active/selected frame (`-exec-return [expr]`) on the focused MPI rank. */
bool MainWindow::forceEarlyReturnWorkflow(const QString& explicitExpr, bool promptIfEmpty) {
    if (!m_coordinator || (!m_debugSessionActive && m_coordinator->processCount() <= 0)) return false;
    const int rank = activeSteppingRank();
    const int frameLvl = m_callStackDockWidget ? m_callStackDockWidget->activeFrameLevel() : m_selectedFrameLevel.value(rank, 0);
    const QString funcName = (m_callStackDockWidget && !m_callStackDockWidget->activeFrameFunction().isEmpty())
                                 ? m_callStackDockWidget->activeFrameFunction() : QStringLiteral("current frame");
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
    m_focusedRank = rank;
    if (m_callStackDockWidget) m_coordinator->selectStackFrame(rank, m_callStackDockWidget->activeThreadId(), frameLvl);
    m_coordinator->forceEarlyReturn(expr, rank); return true;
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
    if (pat.isEmpty() || !m_coordinator) return false;
    m_coordinator->insertRegexBreakpoint(pat); return true;
}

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
        const QString disasm = m_elfInspector->disassembleRange(pcVal, 256);
        if (!disasm.isEmpty() && m_disassemblyView->toPlainText() != disasm) {
            m_disassemblyView->updateDisassembly(disasm, m_elfInspector->lastDecodedInstructions());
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
                updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("EXITED (REMOTE — %1 RANK%2)").arg(procCount).arg(procCount > 1 ? QStringLiteral("S") : QString()));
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
