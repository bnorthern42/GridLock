/**
 * @file MainWindowSessionRestore.cpp
 * @brief Screen-bounds clamping, global event filtering, test-reuse reset, and initial show enforcement for MainWindow.
 */

#include "MainWindow.hpp"
#include "../docks/BuildDiagnosticsDockWidget.hpp"
#include "../docks/ExecutionControlDock.hpp"
#include "../docks/BreakpointsDockWidget.hpp"
#include "../docks/CallStackDockWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include "../docks/SymbolsDockWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/graph/PointerGraphDialog.hpp"
#include "../dialogs/plotter/ArrayPlotDialog.hpp"
#include "../dialogs/preferences/KeybindingsSettingsPage.hpp"
#include "../dialogs/preferences/PreferencesDialog.hpp"
#include "../dialogs/project/ProjectSettingsDialog.hpp"
#include "../dialogs/search/CommandPaletteDialog.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../widgets/mpi/DifferentialGrid.hpp"
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../../core/plugins/loader/PluginManager.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QDynamicPropertyChangeEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QScreen>
#include <QShowEvent>
#include <QSpinBox>
#include <QTimer>

#include <algorithm>

namespace gridlock::ui {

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

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (m_isShuttingDown || m_isClosing) return QMainWindow::eventFilter(watched, event);
    if (watched == qApp && event->type() == QEvent::DynamicPropertyChange) {
        const auto* dp = static_cast<QDynamicPropertyChangeEvent*>(event);
        if (dp->propertyName() == QByteArrayLiteral("gridlock_debugger_engine")) syncCoordinatorWithConfig();
        else if (dp->propertyName() == QByteArrayLiteral("gridlock_disasm_prefs_rev")) syncDisassemblyDecompilerVisibility(true);
        else if (dp->propertyName() == QByteArrayLiteral("gridlock_editor_highlight_rev") && m_editorTabManager) m_editorTabManager->rehighlightAllTabs();
        else if (dp->propertyName() == QByteArrayLiteral("gridlock_vim_mode_rev") ||
                 dp->propertyName() == QByteArrayLiteral("gridlock_emacs_mode_rev")) syncVimModeAcrossWorkspace();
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
                connect(prefs, &PreferencesDialog::preferencesChanged, this, &MainWindow::syncMcpServerFromSettings, Qt::UniqueConnection);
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
    gridlock::core::ThemeManager::instance().ensureIconSearchPath();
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
    m_activeSessionFilePath.clear();
    m_sessionDirty = false;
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
        const QSignalBlocker explorerBlocker(m_projectExplorerWidget);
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
