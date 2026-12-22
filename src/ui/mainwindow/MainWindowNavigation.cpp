/**
 * @file MainWindowNavigation.cpp
 * @brief Source file I/O, dialog launchers, workspace snapshot capture, and tutorial launch flows.
 *
 * Implements PNG workspace snapshot capturing, source file opening and ProjectExplorer
 * CRUD synchronization, Preferences/Search Everywhere/Find in Files/Programmer Calculator/
 * Struct Layout/UI Showcase dialog triggers, and tutorial compilation/launching.
 */

#include "MainWindow.hpp"

#include <algorithm>
#include <memory>

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLayout>
#include <QPixmap>
#include <QPointer>
#include <QProcess>
#include <QScopedValueRollback>
#include <QToolTip>

#include "../../core/lsp/ClangdLspClient.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/project/BuildProfileManager.hpp"
#include "../../core/utils/SearchEverywhereEngine.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/calculator/ProgrammerCalculatorDialog.hpp"
#include "../dialogs/memory/StructLayoutDialog.hpp"
#include "../dialogs/preferences/PreferencesDialog.hpp"
#include "../dialogs/project/UiShowcaseDialog.hpp"
#include "../dialogs/search/CommandPaletteDialog.hpp"
#include "../dialogs/tutorial/TutorialDialog.hpp"
#include "../docks/FindInFilesDockWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"

namespace gridlock::ui {

/**
 * @brief Renders the entire workspace offscreen to a high-resolution PNG snapshot.
 * @param outputPath Target file system path for output image.
 * @return True on clean image grab and save, false on failure.
 */
bool MainWindow::captureWorkspaceSnapshot(const QString& outputPath) {
    if (qEnvironmentVariableIntValue("GRIDLOCK_ARM64_SPLIT_SNAPSHOT") > 0) {
        resize(1600, 960);
        setWorkspacePerspective(QStringLiteral("Debug"));
        setEditorViewMode(EditorViewMode::SplitSourceAsm);
        const QString cPath = QDir::tempPath() + QStringLiteral("/arm64_stencil_kernel.c");
        const QString binPath = QDir::tempPath() + QStringLiteral("/arm64_stencil_kernel");
        {
            QFile cf(cPath);
            if (cf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                cf.write(
                    "/* ARMv8-A AArch64 1D Halo AXPY Stencil Kernel (Orange Pi 4 Pro) */\n"
                    "#include <stddef.h>\n"
                    "#include <stdio.h>\n\n"
                    "double stencil_axpy_arm64(const double* restrict x,\n"
                    "                          double* restrict y,\n"
                    "                          double alpha, size_t n) {\n"
                    "  double l2_sum = 0.0;\n"
                    "  for (size_t i = 1; i + 1 < n; ++i) {\n"
                    "    const double lap = x[i - 1] - 2.0 * x[i] + x[i + 1];\n"
                    "    y[i] += alpha * lap;\n"
                    "    l2_sum += y[i] * y[i];\n"
                    "  }\n"
                    "  return l2_sum;\n"
                    "}\n\n"
                    "int main(void) {\n"
                    "  double x[64] = {0}, y[64] = {0};\n"
                    "  for (int i = 0; i < 64; ++i) x[i] = (double)(i + 1) * 0.25;\n"
                    "  double norm = stencil_axpy_arm64(x, y, 0.125, 64);\n"
                    "  printf(\"ARM64 L2 norm = %.6f\\n\", norm);\n"
                    "  return 0;\n"
                    "}\n");
            }
        }
        QProcess cc;
        cc.start(QStringLiteral("gcc"), {QStringLiteral("-g"), QStringLiteral("-O1"), QStringLiteral("-fno-inline"), cPath, QStringLiteral("-o"), binPath});
        cc.waitForFinished(10000);

        QString disasmOut;
        uint64_t activePc = 0;
        QProcess objd;
        objd.start(QStringLiteral("objdump"), {QStringLiteral("-d"), QStringLiteral("--no-show-raw-insn"), binPath});
        if (objd.waitForFinished(8000)) {
            const QString raw = QString::fromUtf8(objd.readAllStandardOutput());
            bool inFunc = false;
            int idx = 0;
            for (const QString& ln : raw.split(QLatin1Char('\n'))) {
                if (ln.contains(QStringLiteral("<stencil_axpy_arm64>:"))) { inFunc = true; continue; }
                if (inFunc && ln.trimmed().isEmpty()) break;
                if (inFunc) {
                    const int colon = ln.indexOf(QLatin1Char(':'));
                    if (colon > 0) {
                        bool ok = false;
                        const uint64_t addr = ln.left(colon).trimmed().toULongLong(&ok, 16);
                        const QString insn = ln.mid(colon + 1).trimmed();
                        if (ok && !insn.isEmpty()) {
                            disasmOut += QStringLiteral("0x%1 <stencil_axpy_arm64+%2>:  %3\n")
                                             .arg(addr, 8, 16, QLatin1Char('0'))
                                             .arg(idx * 4)
                                             .arg(insn);
                            if (idx == 6 || activePc == 0) activePc = addr;
                            ++idx;
                        }
                    }
                }
            }
        }
        if (m_editorTabManager) {
            m_editorTabManager->clearAllTabs();
            if (auto* sv = m_editorTabManager->openFile(cPath)) {
                if (!sv->hasBreakpoint(11)) sv->toggleBreakpoint(11);
                sv->highlightExecutionLine(11);
                sv->setCursorPosition(11, 0);
            }
        }
        if (m_disassemblyView && !disasmOut.isEmpty()) {
            m_disassemblyView->setDecompilerPaneVisible(false, DisassemblyView::DecompilerModePolicy::ApplyDefaultMode);
            m_disassemblyView->setGraphMode(false);
            m_disassemblyView->updateDisassembly(disasmOut.trimmed());
            if (activePc != 0) {
                m_disassemblyView->setRankAddresses({{0, activePc}});
                m_disassemblyView->seekToAddress(activePc);
            }
        }
        if (m_registerView) {
            if (auto* regDock = findChild<QDockWidget*>(QStringLiteral("RegistersDock"))) {
                regDock->show();
                regDock->raise();
            }
            m_registerView->setPreferredArchitecture(gridlock::core::hpc::CpuArch::AArch64);
            m_registerView->updateRegisters(QHash<QString, QString>{
                {QStringLiteral("x0"), QStringLiteral("0x0000fffff3c04010")},
                {QStringLiteral("x1"), QStringLiteral("0x0000fffff3c04210")},
                {QStringLiteral("x2"), QStringLiteral("0x0000000000000040")},
                {QStringLiteral("x3"), QStringLiteral("0x0000000000000008")},
                {QStringLiteral("x19"), QStringLiteral("0x0000aaaae29107b4")},
                {QStringLiteral("x29"), QStringLiteral("0x0000fffff3c03fd0")},
                {QStringLiteral("x30"), QStringLiteral("0x0000aaaae291089c")},
                {QStringLiteral("sp"), QStringLiteral("0x0000fffff3c03fb0")},
                {QStringLiteral("pc"), QStringLiteral("0x%1").arg(activePc ? activePc : 0x4007b8ULL, 16, 16, QLatin1Char('0'))},
                {QStringLiteral("cpsr"), QStringLiteral("0x60001000")},
            });
        }
    }
    QToolTip::hideText();
    hideHoverTooltipPopup();
    for (QWidget* topLevel : QApplication::topLevelWidgets()) {
        if (topLevel != this && (topLevel->windowFlags() & Qt::ToolTip)) {
            topLevel->hide();
        }
    }
    for (QLabel* lbl : findChildren<QLabel*>()) {
        if (lbl->text().startsWith("Size:")) {
            lbl->hide();
        }
    }
    ensurePolished();
    if (layout()) {
        layout()->activate();
    }
    QCoreApplication::processEvents();
    const QPixmap pixmap = grab();
    if (pixmap.isNull()) {
        return false;
    }
    return pixmap.save(outputPath, "PNG");
}

/** @brief Prompts user for a source file via file dialog and opens it. */
void MainWindow::openFile() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString startDir = cfg.lastOpenDir();

    const QString fileName = QFileDialog::getOpenFileName(
        this, tr("Open Source File"), startDir, tr("C/C++ Files (*.cpp *.hpp *.h *.c)"),
        nullptr, QFileDialog::DontUseNativeDialog);

    if (!fileName.isEmpty()) {
        cfg.setLastOpenDir(QFileInfo(fileName).absolutePath());
        loadSourceFile(fileName);
    }
}

/**
 * @brief Loads a source file into EditorTabManager and activates Clangd LSP.
 * @param filePath Path to file on disk.
 */
void MainWindow::loadSourceFile(const QString& filePath) {
    // Ensure ProjectExplorerWidget CRUD signals (fileCreated, fileRenamed, fileDeleted) are connected once.
    if (m_projectExplorerWidget && !m_projectExplorerWidget->property("crudWired").toBool()) {
        m_projectExplorerWidget->setProperty("crudWired", true);
        connect(m_projectExplorerWidget, &ProjectExplorerWidget::fileCreated, this,
                [this](const QString& path) { loadSourceFile(path); });
        connect(m_projectExplorerWidget, &ProjectExplorerWidget::fileRenamed, this,
                [this](const QString& oldPath, const QString& newPath) {
                    if (m_editorTabManager) {
                        const auto views = m_editorTabManager->viewsForFile(oldPath);
                        bool hadPrimary = false;
                        bool hadSecondary = false;
                        for (SourceCodeView* v : views) {
                            if (m_editorTabManager->primaryTabWidget() && m_editorTabManager->primaryTabWidget()->indexOf(v) >= 0) hadPrimary = true;
                            if (m_editorTabManager->secondaryTabWidget() && m_editorTabManager->secondaryTabWidget()->indexOf(v) >= 0) hadSecondary = true;
                        }
                        if (m_editorTabManager->closeTabsForFile(oldPath)) {
                            if (hadPrimary || !hadSecondary) loadSourceFile(newPath);
                            if (hadSecondary) m_editorTabManager->openFileInSplit(newPath, m_editorTabManager->splitOrientation());
                        }
                    }
                });
        connect(m_projectExplorerWidget, &ProjectExplorerWidget::fileDeleted, this,
                [this](const QString& path) {
                    if (m_editorTabManager) {
                        (void)m_editorTabManager->closeTabsForFile(path);
                    }
                });
    }
    // Open the requested source file in EditorTabManager and synchronize live Clangd LSP state.
    if (m_editorTabManager) {
        QScopedValueRollback<bool> restoreGuard(m_restoringEventPoints, true);
        if (auto* view = m_editorTabManager->openFile(filePath)) {
            m_currentFile = !view->currentFile().isEmpty() ? view->currentFile() : filePath;
            syncTabBreakpointMetadata(view);
            view->setActiveFocusRank(m_focusedRank);
            const QString absolutePath = QFileInfo(m_currentFile).absoluteFilePath();
            const auto cachedDiags = gridlock::core::ClangdLspClient::instance().cachedDiagnosticsForFile(absolutePath);
            if (!cachedDiags.isEmpty() && view->diagnostics().isEmpty()) {
                view->setDiagnostics(cachedDiags);
            }
            syncDisassemblyDecompilerVisibility(false);
        } else if (m_editorTabManager->primaryTabWidget() && m_editorTabManager->primaryTabWidget()->currentWidget() &&
                   !m_editorTabManager->primaryTabWidget()->currentWidget()->property("absolutePath").toString().isEmpty()) {
            m_currentFile = m_editorTabManager->primaryTabWidget()->currentWidget()->property("absolutePath").toString();
        } else if (networkLog()) {
            networkLog()->appendError("CRITICAL: Failed to load " + filePath + "\n");
        }
    }
}

/** @brief Spawns modal Preferences dialog (optionally selecting @p initialPage) and hooks live reloading. */
void MainWindow::openPreferencesPage(int initialPage) {
    PreferencesDialog dlg(this, true, initialPage >= 0 ? initialPage : 0);
    if (initialPage >= 0) dlg.selectCategoryPage(initialPage);

    connect(&dlg, &PreferencesDialog::preferencesChanged, this, [this]() {
        if (m_projectExplorerWidget) m_projectExplorerWidget->reloadStyle();
        if (m_symbolsDockWidget) m_symbolsDockWidget->reloadStyle();
        gridlock::core::managers::ThemeManager::instance().applyThemeAndFonts();
        propagateThemeToAllWidgets();
        if (m_terminalDock) {
            const auto ts = gridlock::core::ConfigManager::instance().terminalSettings();
            m_terminalDock->setCustomFont(ts.fontFamily, ts.fontSize);
            m_terminalDock->setShellProgram(ts.shellPath);
            m_terminalDock->setColorSchemeOverride(ts.colorSchemeOverride);
            m_terminalDock->reloadStyle();
        }
        if (m_editorTabManager) {
            for (SourceCodeView* view : m_editorTabManager->openViews()) {
                if (view) view->reloadStyle();
            }
        }
        if (m_registerView) m_registerView->update();
        if (m_disassemblyView) m_disassemblyView->reloadStyle();
        syncMcpServerFromSettings();
        syncVcsStatusConfig();
    });

    dlg.exec();
}

/** @brief Spawns modal Preferences dialog and hooks live theme/font reloading. */
void MainWindow::openPreferences() {
    openPreferencesPage(-1);
}

/** @brief Spawns modal Preferences dialog directly on the Docks & Panels tab. */
void MainWindow::openDocksAndPanelsPreferences() {
    openPreferencesPage(11);
}

/** @brief Lazily constructs the unified Command Palette / Search Everywhere dialog and wires its handoff signals. */
void MainWindow::ensureCommandPaletteDialog() {
    if (m_commandPaletteDialog) return;
    m_commandPaletteDialog = new CommandPaletteDialog(this);
    connect(m_commandPaletteDialog, &CommandPaletteDialog::openInFindInFilesRequested, this,
            qOverload<const QString&, const gridlock::core::utils::SearchMatchOptions&,
                      gridlock::core::utils::FindFocusTarget>(&MainWindow::openFindInFilesWithQuery));
}

/** @brief Opens the unified Command Palette / Search Everywhere dialog with an optional prefix. */
void MainWindow::openCommandPalette(const QString& initialPrefix) {
    ensureCommandPaletteDialog();
    m_commandPaletteDialog->populateFromMainWindow(this);
    m_commandPaletteDialog->openWithPrefix(initialPrefix);
}

/** @brief Opens Search Everywhere directly in the requested scope tab (`All`, `Files`, `Symbols`, `Text`, `Actions`, `Ranks`). */
void MainWindow::openSearchEverywhere(int scope, const QString& initialQuery) {
    ensureCommandPaletteDialog();
    m_commandPaletteDialog->populateFromMainWindow(this);
    m_commandPaletteDialog->openWithScope(static_cast<CommandPaletteDialog::Scope>(std::clamp(scope, 0, 5)), initialQuery);
}

/** @brief Opens and focuses the workspace Find in Files tab inside BottomConsoleTabs (`Ctrl+Shift+F` / `Ctrl+Shift+H`). */
void MainWindow::openFindInFilesDock(bool focusReplace) {
    FindInFilesDockWidget* findDock = ensureFindInFilesDock();
    if (!findDock) return;
    const QString root = gridlock::core::utils::SearchEverywhereEngine::resolveWorkspaceRoot(
        m_activeWorkspaceDir, m_projectExplorerWidget ? m_projectExplorerWidget->rootPath() : QString());
    findDock->setWorkspaceRoot(root);
    activateBottomTab(findDock);
    QString seed;
    if (auto* sv = sourceCodeView()) {
        const QString sel = sv->selectedText();
        if (!sel.isEmpty() && !sel.contains(QChar(0x2029)) && !sel.contains(QLatin1Char('\n'))) seed = sel;
    }
    findDock->focusInputs(focusReplace, seed);
}

/** @brief Activates Find in Files in BottomConsoleTabs, transfers query and match flags, and triggers search. */
void MainWindow::openFindInFilesWithQuery(const QString& query,
                                          const gridlock::core::utils::SearchMatchOptions& options) {
    openFindInFilesWithQuery(query, options, gridlock::core::utils::FindFocusTarget::SearchInput);
}

void MainWindow::openFindInFilesWithQuery(const QString& query,
                                          const gridlock::core::utils::SearchMatchOptions& options,
                                          gridlock::core::utils::FindFocusTarget focusTarget) {
    FindInFilesDockWidget* findDock = ensureFindInFilesDock();
    if (!findDock) return;
    const QString root = gridlock::core::utils::SearchEverywhereEngine::resolveWorkspaceRoot(
        m_activeWorkspaceDir, m_projectExplorerWidget ? m_projectExplorerWidget->rootPath() : QString());
    findDock->setWorkspaceRoot(root);
    activateBottomTab(findDock);
    findDock->searchWithOptions(query, options, focusTarget);
}

/** @brief Opens and focuses the modeless Programmer's Calculator dialog. */
void MainWindow::openProgrammerCalculator() {
    if (!m_programmerCalculatorDialog) m_programmerCalculatorDialog = new ProgrammerCalculatorDialog(this);
    m_programmerCalculatorDialog->reloadStyle();
    m_programmerCalculatorDialog->show();
    m_programmerCalculatorDialog->raise();
    m_programmerCalculatorDialog->activateWindow();
}

/** @brief Opens the Programmer's Calculator and seeds it with @p text. */
void MainWindow::openProgrammerCalculatorWithText(const QString& text) {
    openProgrammerCalculator();
    if (m_programmerCalculatorDialog) m_programmerCalculatorDialog->setInitialTextOrValue(text);
}

/** @brief Opens and focuses the modeless DWARF Struct Layout & Cache-Line Inspector dialog. */
void MainWindow::openStructLayoutInspector(const QString& initialStruct) {
    if (!m_structLayoutDialog) {
        m_structLayoutDialog = new StructLayoutDialog(this);
        m_structLayoutDialog->setBinaryPathProvider([this]() {
            return !m_loadedBinaryPath.isEmpty() ? m_loadedBinaryPath : activeTargetBinaryPath();
        });
    }
    m_structLayoutDialog->reloadStyle();
    {
        struct ScopedWaitCursor {
            ScopedWaitCursor() { QApplication::setOverrideCursor(Qt::WaitCursor); }
            ~ScopedWaitCursor() { QApplication::restoreOverrideCursor(); }
        } const waitCursor;
        QStringList availableTypes;
        if (!m_activeWorkspaceDir.isEmpty()) {
            gridlock::core::utils::SearchEverywhereEngine symEngine;
            auto* sv = m_editorTabManager ? m_editorTabManager->currentSourceCodeView() : nullptr;
            const QString activeFile = sv ? sv->currentFile() : QString();
            const QString activeText = sv ? sv->toPlainText() : QString();
            const auto syms = symEngine.collectSymbols(m_activeWorkspaceDir, activeFile, activeText);
            for (const auto& sym : syms) {
                if (sym.kind == QLatin1String("struct") || sym.kind == QLatin1String("class") ||
                    sym.kind == QLatin1String("union")) {
                    availableTypes.append(sym.name);
                }
            }
        }
        if (!initialStruct.trimmed().isEmpty()) availableTypes.append(initialStruct.trimmed());
        m_structLayoutDialog->setAvailableTypes(availableTypes);
        if (!initialStruct.trimmed().isEmpty()) {
            (void)m_structLayoutDialog->inspectStruct(initialStruct.trimmed());
        }
    }
    m_structLayoutDialog->show();
    m_structLayoutDialog->raise();
    m_structLayoutDialog->activateWindow();
}

/** @brief Opens and focuses the hidden UI Control Showcase dialog. */
void MainWindow::openUiControlShowcase() {
    if (!m_uiShowcaseDialog) {
        m_uiShowcaseDialog = new UiShowcaseDialog(this);
    }
    m_uiShowcaseDialog->reloadStyle();
    m_uiShowcaseDialog->show();
    m_uiShowcaseDialog->raise();
    m_uiShowcaseDialog->activateWindow();
}

/**
 * @brief Compiles tutorial demo target asynchronously and initiates a multi-rank debug session on completion.
 * @param absoluteFilePath Path to the tutorial C/C++ source file.
 */
void MainWindow::onTutorialLaunchRequested(const QString& absoluteFilePath) {
    loadSourceFile(absoluteFilePath);

    const QFileInfo fi(absoluteFilePath);
    if (m_projectExplorerWidget) m_projectExplorerWidget->setRootPath(fi.absolutePath());

    const QString extLower = fi.suffix().toLower();
    const bool isAsm = gridlock::core::BuildProfileManager::isAssemblySourceExt(extLower);
    const bool asmUsesMpi = isAsm && gridlock::core::BuildProfileManager::assemblySourceUsesMpi(absoluteFilePath);
    const bool asmStartOnly = isAsm && gridlock::core::BuildProfileManager::assemblySourceDefinesStartWithoutMain(absoluteFilePath);
    const bool isC = (extLower == QLatin1String("c"));
    const bool isFort = gridlock::core::BuildProfileManager::isFortranSourceExt(extLower);
    using SrcLang = gridlock::core::BuildProfileManager::SourceLanguage;
    const QString resolvedCc = gridlock::core::BuildProfileManager::resolveCompilerExecutable(
        isAsm ? (asmUsesMpi ? SrcLang::C : SrcLang::Assembly)
              : (isFort ? SrcLang::Fortran : (isC ? SrcLang::C : SrcLang::Cxx)));
    const QString compiler = resolvedCc.isEmpty()
                                 ? (isAsm ? (asmUsesMpi ? QStringLiteral("mpicc") : QStringLiteral("gcc"))
                                          : (isFort ? QStringLiteral("mpifort")
                                                    : (isC ? QStringLiteral("mpicc") : QStringLiteral("mpic++"))))
                                 : resolvedCc;
    const QString outBin = ensureWritableTutorialBinaryPath(absoluteFilePath);
    if (outBin.isEmpty()) { updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("TUTORIAL BUILD FAILED")); return; }
    const QString baseName = fi.baseName();

    if (m_tutorialCompileProcess) {
        m_tutorialCompileProcess->disconnect(this);
        if (m_tutorialCompileProcess->state() != QProcess::NotRunning) {
            m_tutorialCompileProcess->kill();
            m_tutorialCompileProcess->waitForFinished(500);
        }
        m_tutorialCompileProcess->deleteLater();
        m_tutorialCompileProcess.clear();
    }
    auto* proc = new QProcess(this);
    m_tutorialCompileProcess = proc;
    proc->setProcessChannelMode(QProcess::MergedChannels);
    auto outputBuf = std::make_shared<QString>();
    auto settled = std::make_shared<bool>(false);
    const QPointer<MainWindow> self(this);

    connect(proc, &QProcess::readyReadStandardOutput, this, [proc, outputBuf]() {
        outputBuf->append(QString::fromUtf8(proc->readAllStandardOutput()));
    });

    auto finishTutorialBuild = [self, proc, outputBuf, settled, absoluteFilePath, outBin, baseName, isAsm, asmUsesMpi](
                                   int exitCode, QProcess::ExitStatus exitStatus, bool failedToStart) {
        if (*settled) return;
        *settled = true;
        if (proc->bytesAvailable() > 0) outputBuf->append(QString::fromUtf8(proc->readAllStandardOutput()));
        const QString errStr = proc->errorString();
        proc->deleteLater();
        if (!self || self->m_isShuttingDown || self->m_isClosing) return;

        if (!failedToStart && exitStatus == QProcess::NormalExit && exitCode == 0) {
            self->loadBreakpointMetadataFromConfig();
            const int ranks = (isAsm && !asmUsesMpi) ? 1 : ((baseName == QLatin1String("deadlock_demo")) ? 2 : 3);
            self->startDebuggingSession(outBin, ranks);
        } else {
            self->updateStatusTelemetry(self->m_currentSeekOrPc, QStringLiteral("TUTORIAL BUILD FAILED"));
            const QString detail = outputBuf->trimmed().isEmpty() ? errStr : outputBuf->trimmed();
            const QString errMsg = QStringLiteral("Tutorial compilation failed:\n") + detail;
            self->appendProgramOutput(-1, errMsg, true);
            self->flushProgramOutputBatch();
            if (self->networkLog()) self->networkLog()->appendError(errMsg);
            if (auto* po = self->findChild<QWidget*>(QStringLiteral("ProgramOutputDock"))) self->activateBottomTab(po);
        }
    };

    connect(proc, &QProcess::errorOccurred, this, [finishTutorialBuild](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart) finishTutorialBuild(-1, QProcess::CrashExit, true);
    });
    connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [finishTutorialBuild](int code, QProcess::ExitStatus status) { finishTutorialBuild(code, status, false); });

    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("COMPILING TUTORIAL..."));
    QStringList args;
    if (isAsm) {
        args << QStringLiteral("-g");
        if (!asmUsesMpi) args << QStringLiteral("-no-pie");
        if (asmStartOnly) args << QStringLiteral("-nostartfiles");
        if (extLower == QLatin1String("asm")) args << QStringLiteral("-x") << QStringLiteral("assembler-with-cpp");
    } else {
        args << QStringLiteral("-g") << QStringLiteral("-O0");
        if (gridlock::core::BuildProfileManager::sourceFileUsesOpenMp(absoluteFilePath)) args << QStringLiteral("-fopenmp");
    }
    args << absoluteFilePath << QStringLiteral("-o") << outBin;
    proc->start(compiler, args);
}

/** @brief Executes interactive modal tutorial dialog. */
bool MainWindow::execTutorialDialog() {
    gridlock::ui::TutorialDialog dialog(this);
    QObject::connect(&dialog, &gridlock::ui::TutorialDialog::launchTutorialRequested, this,
                     &gridlock::ui::MainWindow::onTutorialLaunchRequested);
    if (dialog.exec() == QDialog::Accepted) {
        show();
        return true;
    }
    return false;
}

}  // namespace gridlock::ui
