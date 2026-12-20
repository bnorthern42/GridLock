/**
 * @file MainWindowActions.cpp
 * @brief Diagnostic trace export, HPC shared-memory cleanup, shortcut hook binding, and showcase targets for MainWindow.
 */

#include "MainWindow.hpp"

#include <QAction>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QRegularExpression>
#include <QShortcut>
#include <QStatusBar>
#include <QTextBlock>
#include <QTextCursor>

#include "../../core/Version.hpp"
#include "../../core/commands/DebugCommands.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../../core/hpc/system/HpcIpcCleaner.hpp"
#include "../EditorTabManager.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"

namespace gridlock::ui {

bool MainWindow::exportSanitizedMiTrace(const QString& explicitPath) {
    QString targetPath = explicitPath.trimmed();
    if (targetPath.isEmpty()) {
        targetPath = QFileDialog::getSaveFileName(
            this,
            QStringLiteral("Export Sanitized GDB/MI Trace"),
            QStringLiteral("gridlock_mi_trace.mi.log"),
            QStringLiteral("GDB/MI Trace Logs (*.mi.log *.txt);;All Files (*)"));
        if (targetPath.isEmpty()) return false;
    }

    QString errMsg;
    bool ok = false;
    if (auto* gdbCoord = qobject_cast<gridlock::GdbRankCoordinator*>(m_coordinator)) {
        gdbCoord->miTranscriptRecorder().setGridLockVersion(gridlock::core::Version::string());
        ok = gdbCoord->exportSanitizedMiTraceToFile(targetPath, &errMsg);
    } else {
        gridlock::core::GdbMiTranscriptRecorder emptyRecorder;
        emptyRecorder.setGridLockVersion(gridlock::core::Version::string());
        ok = emptyRecorder.exportToFile(targetPath, &errMsg);
    }

    if (ok) {
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("Exported sanitized GDB/MI trace to %1").arg(targetPath), 5000);
        }
    } else if (explicitPath.trimmed().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Export Sanitized GDB/MI Trace"),
                             QStringLiteral("Failed to write GDB/MI trace:\n%1").arg(errMsg));
    }
    return ok;
}

int MainWindow::cleanHpcFabricRemnants(const QString& explicitShmDir) {
    if (isDebugSessionActive()) {
        if (explicitShmDir.trimmed().isEmpty()) {
            QMessageBox::warning(
                this, QStringLiteral("Clean Stale HPC Shared Memory"),
                QStringLiteral("Stop the active debug session before cleaning /dev/shm/psm3_shm.* files."));
        }
        return -1;
    }

    const bool interactive = explicitShmDir.trimmed().isEmpty();
    if (interactive) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Clean Stale HPC Shared Memory"),
            QStringLiteral("Remove stale /dev/shm/psm3_shm.* files owned by your user account?\n\n"
                           "Tip: If Intel PSM3 fabric aborts recur on this cluster, set FI_PROVIDER=tcp "
                           "(or FI_PROVIDER='^psm3') in Preferences -> HPC / Cluster -> Environment Variables."),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes) return 0;
    }

    const QString targetDir = interactive ? QStringLiteral("/dev/shm") : explicitShmDir.trimmed();
    const auto res = gridlock::core::HpcIpcCleaner::cleanHpcFabricRemnants(targetDir);
    const QString summary = QStringLiteral("Removed %1 stale psm3_shm file(s), reclaiming %2 bytes.")
                                .arg(res.filesRemoved)
                                .arg(res.bytesReclaimed);
    if (statusBar()) {
        statusBar()->showMessage(summary, 5000);
    }
    if (interactive) {
        QString detail = summary;
        if (res.skippedOtherUser > 0) {
            detail += QStringLiteral("\nSkipped %1 file(s) owned by other users.").arg(res.skippedOtherUser);
        }
        if (!res.errors.isEmpty()) {
            detail += QStringLiteral("\nWarnings:\n") + res.errors.join(QLatin1Char('\n'));
        }
        QMessageBox::information(this, QStringLiteral("Clean Stale HPC Shared Memory"), detail);
    }
    return res.filesRemoved;
}

void MainWindow::bindShortcutManagerHooks() {
    QPointer<MainWindow> self(this);
    gridlock::core::ShortcutManager::HostHooks hooks;
    hooks.hostObject = self;
    hooks.menuBar = [self]() -> QMenuBar* { return self ? self->menuBar() : nullptr; };
    hooks.readyForMenuSync = [self]() -> bool { return self && self->variablesDockWidget() != nullptr; };
    hooks.continueExecution = [self]() {
        if (!self) return;
        if (!self->continueExecutionWorkflow() && self->coordinator()) {
            const int threadId = self->focusedRank() + 1;
            auto cmd = std::make_unique<gridlock::core::commands::ContinueCommand>(self->coordinator(), threadId);
            self->executeCommand(std::move(cmd));
        }
    };
    hooks.stepOver = [self]() { if (self) self->stepOverWorkflow(); };
    hooks.stepInto = [self]() { if (self) self->stepIntoWorkflow(); };
    hooks.stepOut = [self]() { if (self) self->stepOutWorkflow(); };
    hooks.stopSession = [self]() { if (self) self->stopTargetWorkflow(); };
    hooks.runWithoutDebugger = [self]() { if (self) (void)self->runTargetWithoutDebuggerWorkflow(); };
    hooks.newProject = [self]() { if (self) self->openNewProjectWizard(); };
    hooks.switchHeaderSource = [self]() {
        if (self && self->editorTabManager()) self->editorTabManager()->switchHeaderSource();
    };
    hooks.launchSession = [self]() {
        if (!self) return;
        const auto ps = gridlock::core::ConfigManager::instance().loadProjectSettings();
        const auto target = ps.targetBinary.empty() ? "build/mpi_mm_bin" : ps.targetBinary;
        auto launchFn = [self](const QString& bin, int ranks) -> IBackendCoordinator* {
            if (!self) return nullptr;
            self->startDebuggingSession(bin, ranks);
            return self->coordinator();
        };
        auto cmd = std::make_unique<gridlock::core::commands::LaunchCommand>(
            std::move(launchFn), QString::fromStdString(target),
            gridlock::core::ConfigManager::instance().defaultRanks());
        self->executeCommand(std::move(cmd));
    };
    hooks.toggleBreakpoint = [self]() {
        if (!self || !self->editorTabManager()) return;
        if (auto* view = self->editorTabManager()->currentSourceCodeView()) {
            view->toggleBreakpoint(view->currentLineNumber());
        }
    };
    hooks.editorToggleBreakpoint = hooks.toggleBreakpoint;
    hooks.focusEditor = [self]() {
        if (!self || !self->editorTabManager()) return;
        if (auto* sv = self->editorTabManager()->currentSourceCodeView()) sv->setFocus();
        else self->editorTabManager()->setFocus();
    };
    hooks.focusExplorer = [self]() {
        if (self && self->projectExplorerWidget()) self->projectExplorerWidget()->setFocus();
    };
    hooks.gotoAddress = [self]() { if (self) self->triggerEditMenuAction(QStringLiteral("Go to Address")); };
    hooks.lookupDocumentation = [self]() {
        if (!self) return;
        QString candidate;
        if (self->m_disassemblyView) {
            const QTextCursor cursor = self->m_disassemblyView->textCursor();
            candidate = cursor.selectedText().trimmed();
            if (candidate.isEmpty()) {
                static const QRegularExpression kSymRegex(QStringLiteral("(MPI_[A-Za-z0-9_]+|<[A-Za-z0-9_@]+>)"));
                const QRegularExpressionMatch match = kSymRegex.match(cursor.block().text());
                if (match.hasMatch()) candidate = match.captured(1);
            }
        }
        if (candidate.isEmpty() && self->m_seekBar && !self->m_seekBar->text().trimmed().isEmpty()) {
            candidate = self->m_seekBar->text().trimmed();
        }
        if (candidate.isEmpty()) candidate = QStringLiteral("MPI_Init");
        self->lookupSymbolDocumentation(candidate);
    };
    hooks.selectPerspective = [self](const QString& persp) { if (self) self->setWorkspacePerspective(persp); };
    hooks.selectBottomToolGroup = [self](const QString& groupId) { if (self) self->selectBottomToolGroup(groupId); };
    hooks.toggleMaximizeBottomConsole = [self]() { if (self) self->toggleMaximizeBottomConsole(); };
    hooks.toggleDisassemblySplit = [self]() { if (self) self->toggleDisassemblySplit(); };
    hooks.toggleZenMode = [self]() { if (self) self->toggleZenMode(); };
    hooks.revertAllPatches = [self]() { if (self) self->revertAllBinaryPatches(); };
    hooks.navigateBack = [self]() { if (self) self->navigateBack(); };
    hooks.navigateForward = [self]() { if (self) self->navigateForward(); };
    hooks.workspaceSearch = [self]() {
        if (!self) return;
        bool ok = false;
        const QString query = QInputDialog::getText(
            self, QObject::tr("Workspace Search"),
            QObject::tr("Search symbols, strings, disassembly, and decompiler:"),
            QLineEdit::Normal, QString(), &ok);
        if (ok && !query.trimmed().isEmpty()) {
            const auto matches = self->searchWorkspace(query.trimmed());
            if (!matches.isEmpty()) {
                self->seekToAddressOrExpression(QStringLiteral("0x%1").arg(matches.first().address, 8, 16, QChar('0')));
            }
        }
    };
    hooks.findInFiles = [self]() { if (self) self->openFindInFilesDock(false); };
    hooks.replaceInFiles = [self]() { if (self) self->openFindInFilesDock(true); };
    hooks.foldBlock = [self]() {
        if (self) if (SourceCodeView* sv = self->sourceCodeView()) sv->foldBlockAtLine(sv->currentLineNumber());
    };
    hooks.unfoldBlock = [self]() {
        if (self) if (SourceCodeView* sv = self->sourceCodeView()) sv->unfoldBlockAtLine(sv->currentLineNumber());
    };
    hooks.foldAll = [self]() { if (self) if (SourceCodeView* sv = self->sourceCodeView()) sv->foldAll(); };
    hooks.unfoldAll = [self]() { if (self) if (SourceCodeView* sv = self->sourceCodeView()) sv->unfoldAll(); };
    hooks.quickFix = [self]() { if (self) if (SourceCodeView* sv = self->sourceCodeView()) (void)sv->triggerCodeActionsAtCursor(); };
    hooks.signatureHelp = [self]() { if (self) if (SourceCodeView* sv = self->sourceCodeView()) (void)sv->triggerSignatureHelpAtCursor(); };
    hooks.callHierarchy = [self]() { if (self) if (SourceCodeView* sv = self->sourceCodeView()) sv->triggerCallHierarchyAtCursor(); };
    hooks.typeHierarchy = [self]() { if (self) if (SourceCodeView* sv = self->sourceCodeView()) sv->triggerTypeHierarchyAtCursor(); };
    for (QShortcut* sc : findChildren<QShortcut*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (sc->key() == QKeySequence(Qt::ALT | Qt::Key_Left) || sc->key() == QKeySequence(Qt::ALT | Qt::Key_Right)) {
            delete sc;
        }
    }
    gridlock::core::ShortcutManager::instance().initialize(std::move(hooks));
}

void MainWindow::populateDefaultShowcaseTargets() {
    if (!m_targetSelector) return;
    QSignalBlocker sb(m_targetSelector);
    m_targetSelector->clear();
    const QList<std::pair<QString, QString>> showcaseTargets = {
        {QStringLiteral("inspection_demo (MPI)"), QStringLiteral("tutorial/inspection_demo.cpp")},
        {QStringLiteral("deadlock_demo (C MPI)"), QStringLiteral("tutorial/deadlock_demo.c")},
        {QStringLiteral("deadlock_ring (MPI)"), QStringLiteral("tutorial/deadlock_ring.cpp")},
        {QStringLiteral("collective_mismatch (MPI)"), QStringLiteral("tutorial/collective_mismatch.cpp")},
        {QStringLiteral("ghost_cell_drift (MPI)"), QStringLiteral("tutorial/ghost_cell_drift.cpp")},
        {QStringLiteral("heap_imbalance (MPI)"), QStringLiteral("tutorial/heap_imbalance.cpp")},
        {QStringLiteral("tag_mismatch_stall (MPI)"), QStringLiteral("tutorial/tag_mismatch_stall.cpp")},
        {QStringLiteral("simd_struct_watch (MPI)"), QStringLiteral("tutorial/simd_struct_watch.cpp")},
        {QStringLiteral("catchpoint_exceptions (C++ Exceptions / MPI)"), QStringLiteral("tutorial/catchpoint_exceptions.cpp")},
        {QStringLiteral("memview_demo (Memory View MPI)"), QStringLiteral("tutorial/memview_demo.cpp")},
        {QStringLiteral("memview_diff_demo (Diff Memory View MPI)"), QStringLiteral("tutorial/memview_diff_demo.cpp")},
        {QStringLiteral("mpi_mm (C Master/Worker Matrix Multiply MPI)"), QStringLiteral("tutorial/mpi_mm.c")},
        {QStringLiteral("register_demo (Registers & ABI MPI)"), QStringLiteral("tutorial/register_demo.cpp")},
        {QStringLiteral("stencil_omp (Fortran MPI+OpenMP)"), QStringLiteral("tutorial/stencil_omp.f90")},
        {QStringLiteral("fortran_stencil_demo (Fortran 2008 Allocatable)"), QStringLiteral("tutorial/fortran_stencil_demo.f90")},
        {QStringLiteral("x86_64_asm_demo (x86-64 Assembly)"), QStringLiteral("tutorial/x86_64_asm_demo.s")},
        {QStringLiteral("armv8_asm_demo (ARM64 AArch64 Assembly)"), QStringLiteral("tutorial/armv8_asm_demo.s")}};
    for (const auto& entry : showcaseTargets) {
        const bool localExists = QFileInfo::exists(entry.second) || QFileInfo::exists(QStringLiteral("../") + entry.second);
        const QString targetData = localExists ? entry.second : resolveTutorialTarget(entry.second);
        const int idx = m_targetSelector->count();
        m_targetSelector->addItem(entry.first, targetData);
        const QString ext = QFileInfo(entry.second).suffix().toLower();
        const bool isAsmTarget = (ext == QLatin1String("s") || ext == QLatin1String("asm"));
        m_targetSelector->setItemData(
            idx,
            isAsmTarget ? QStringLiteral("Assembly Showcase Target (%1)").arg(entry.second)
                        : QStringLiteral("MPI Showcase Target (%1)").arg(entry.second),
            Qt::ToolTipRole);
    }
    m_targetSelector->addItem(tr("Open ELF / Binary..."), QStringLiteral("__open_binary__"));
    m_targetSelector->setCurrentIndex(0);
    m_targetSelector->setProperty("gl_confirmed_idx", 0);
}

}  // namespace gridlock::ui
