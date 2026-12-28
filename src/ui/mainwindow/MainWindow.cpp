/**
 * @file MainWindow.cpp
 * @brief Core construction, subview accessors, hover tooltip, and menu bar setup for MainWindow.
 */

#include "MainWindow.hpp"
#include "MainWindowState.hpp"
#include "DockOwnershipGuard.hpp"
#include "../../core/utils/BufferRecoveryJournal.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPixmap>
#include <QProcess>
#include <QRegularExpression>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QWindow>

#include "../../core/Version.hpp"
#include "../../core/binary/ElfBinaryInspector.hpp"
#include "../../core/commands/DebugCommands.hpp"
#include "../../core/hpc/dap/DapCoordinator.hpp"
#include "../../core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../core/hpc/system/HpcIpcCleaner.hpp"
#include "../../core/hpc/system/LocalSlurmBackend.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ShortcutManager.hpp"
#include "../widgets/explorer/SpackManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../widgets/PerfHudOverlay.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/project/AboutDialog.hpp"
#include "../dialogs/project/ProjectSettingsDialog.hpp"
#include "../docks/HierarchyExplorerWidget.hpp"
#include "../docks/ReferencesResultsWidget.hpp"
#include "../input/KeyChordDispatcher.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../views/editor/EditorRefactorController.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include <algorithm>
#include <utility>
#include <QDesktopServices>
#include <QUrl>

namespace gridlock {
class PlainJaneTooltip : public QLabel {
public:
    explicit PlainJaneTooltip(QWidget* parent = nullptr)
        : QLabel(parent, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                             Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus) {
        setObjectName(QStringLiteral("plainJaneTooltip"));
        setTextFormat(Qt::RichText); setWordWrap(true); setMaximumWidth(480);
        setAttribute(Qt::WA_ShowWithoutActivating);
    }

    void showTooltip(const QPoint& globalPos, const QString& text) {
        const auto pal = core::ThemeManager::activePalette();
        const qreal tipPt = (std::max)(8.5, core::ThemeManager::uiFont().pointSizeF() - 0.5);
        setStyleSheet(QStringLiteral(
            "QLabel#plainJaneTooltip { background-color: %1; color: %2; border: 1px solid %3; "
            "border-radius: 4px; padding: 5px 8px; font-family: %4; font-size: %5pt; }")
                          .arg(pal.surfaceHex, pal.textHex, pal.borderHex,
                               core::ThemeManager::uiFontCssStack(), QString::number(tipPt, 'g', 4)));
        setWordWrap(true); setMaximumWidth(480); setText(text); adjustSize();
        QPoint pos = globalPos + QPoint(10, 10);
        if (QScreen* screen = QGuiApplication::screenAt(globalPos)) {
            const QRect avail = screen->availableGeometry();
            if (pos.x() + width() > avail.right()) pos.setX(globalPos.x() - width() - 10);
            if (pos.y() + height() > avail.bottom()) pos.setY(globalPos.y() - height() - 10);
            pos.setX((std::max)(pos.x(), avail.left())); pos.setY((std::max)(pos.y(), avail.top()));
        }
        move(pos); show();
    }
    void hideTooltip() { hide(); }
};
}  // namespace gridlock

namespace gridlock::ui {

void showPlainJaneTooltip(gridlock::PlainJaneTooltip* tooltip, const QPoint& globalPos, const QString& htmlText) {
    if (tooltip) tooltip->showTooltip(globalPos, htmlText);
}

/** @brief Dismisses any visible tooltip popover displayed by PlainJaneTooltip. */
void MainWindow::hideHoverTooltipPopup() {
    if (m_state->dialogs.plainJaneTooltip) m_state->dialogs.plainJaneTooltip->hideTooltip();
}

MpiNetworkLogWidget* MainWindow::networkLog() { return m_state->chrome.mpiDiagnosticsWidget ? m_state->chrome.mpiDiagnosticsWidget->networkLogWidget() : nullptr; }
const MpiNetworkLogWidget* MainWindow::networkLog() const { return m_state->chrome.mpiDiagnosticsWidget ? m_state->chrome.mpiDiagnosticsWidget->networkLogWidget() : nullptr; }
SourceCodeView* MainWindow::sourceCodeView() { return m_state->chrome.editorTabManager ? m_state->chrome.editorTabManager->currentSourceCodeView() : nullptr; }
const SourceCodeView* MainWindow::sourceCodeView() const { return m_state->chrome.editorTabManager ? m_state->chrome.editorTabManager->currentSourceCodeView() : nullptr; }
SourceCodeView* MainWindow::getSourceCodeView() { return sourceCodeView(); }
const SourceCodeView* MainWindow::getSourceCodeView() const { return sourceCodeView(); }

/**
 * @brief Constructs the main application window and initializes docking architecture.
 * @param parent Optional parent widget context.
 */
MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent), m_state(std::make_unique<MainWindowState>()) {
    m_state->chrome.dockOwnershipGuard = new DockOwnershipGuard(this);
    m_state->lazyRegistry = std::make_unique<MainWindowLazyRegistry>(*this, *m_state);
    m_state->zenController = std::make_unique<MainWindowZenController>(*this, *m_state);
    m_state->buildLauncher = std::make_unique<MainWindowBuildLauncher>(*this, *m_state);
    gridlock::core::ThemeManager::instance().ensureIconSearchPath();
    if (!gridlock::core::ThemeManager::instance().currentStyleSheet().isEmpty()) {
        m_state->zen.constructedThemeSignature = currentThemeStyleSignature();
    }
    auto* slurmBackend = new gridlock::core::LocalSlurmBackend(this);
    m_state->debug.hpcBackend = slurmBackend;
    setupUi();
    setAcceptDrops(true);
    setupMenu();
    setupDocks();
    setupCallStackDock();
    setupBreakpointsDock();
    registerViewMenuToolbarAndDockActions();
    setupStatusBar();
    setupPluginRestartBanner();
    setupConfigAutoReloader();
    m_state->chrome.keyChordDispatcher = new KeyChordDispatcher(this, this);

    connect(slurmBackend, &gridlock::core::LocalSlurmBackend::statusMessage, this,
            [this](const QString& msg, bool isErr) {
                if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
                appendHpcConsoleMessage(msg, isErr);
                appendProgramOutput(-1, QStringLiteral("[Slurm] %1").arg(msg), isErr);
                flushProgramOutputBatch();
            });
    connect(slurmBackend, &gridlock::core::LocalSlurmBackend::jobStateChanged, this,
            [this](int jobId, const QString& state) {
                if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
                updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("SLURM JOB %1: %2").arg(jobId).arg(state));
                updateDebugToolbarState();
            });
    connect(slurmBackend, &gridlock::core::LocalSlurmBackend::jobFailed, this,
            [this](int jobId, const QString&) {
                if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
                updateStatusTelemetry(m_state->debug.currentSeekOrPc,
                                      jobId > 0 ? QStringLiteral("SLURM FAILED (%1)").arg(jobId)
                                                : QStringLiteral("SLURM ERROR"));
                updateDebugToolbarState();
            });
    connect(slurmBackend, &gridlock::core::LocalSlurmBackend::attachTargetsReady, this,
            [this, slurmBackend](int jobId, const QList<RemoteTargetSpec>& targets, const QStringList& computeEndpoints) {
                if (m_state->debug.isShuttingDown || m_state->debug.isClosing) return;
                m_state->debug.attachingSlurmJob = true;
                const bool attached = attachToRemoteTargets(targets);
                m_state->debug.attachingSlurmJob = false;
                if (!attached) {
                    const QString err = QStringLiteral("Failed to attach GDB to Slurm job %1 endpoints (%2); cancelling allocation.")
                                            .arg(jobId)
                                            .arg(computeEndpoints.join(QStringLiteral(", ")));
                    appendHpcConsoleMessage(err, true);
                    appendProgramOutput(-1, QStringLiteral("[Slurm] %1").arg(err), true);
                    flushProgramOutputBatch();
                    slurmBackend->cancelSlurmJob(jobId);
                    updateStatusTelemetry(m_state->debug.currentSeekOrPc, QStringLiteral("SLURM ATTACH FAILED"));
                    updateDebugToolbarState();
                    return;
                }
                const int rankCount = targets.size();
                for (int r = 0; r < rankCount && r < computeEndpoints.size(); ++r) {
                    if (m_state->chrome.mpiDiagnosticsWidget) {
                        m_state->chrome.mpiDiagnosticsWidget->updateLiveRankRow(
                            r, 0, QStringLiteral("PAUSED"), QStringLiteral("slurm"),
                            computeEndpoints[r], QStringLiteral("0x00000000"), rankCount);
                    }
                }
                updateStatusTelemetry(m_state->debug.currentSeekOrPc,
                                      QStringLiteral("SLURM JOB %1 (%2 RANK%3)")
                                          .arg(jobId)
                                          .arg(rankCount)
                                          .arg(rankCount == 1 ? QString() : QStringLiteral("S")));
                updateDebugToolbarState();
            });

    // Keep active file tracking synchronized whenever F12 Go-to-Definition switches editor tabs.
    if (m_state->chrome.editorTabManager) {
        connect(m_state->chrome.editorTabManager, &EditorTabManager::definitionJumpRequested, this,
                [this](const QString& filePath, int oneBasedLine, int) {
                    m_state->debug.currentFile = filePath;
                    if (networkLog()) {
                        networkLog()->appendText(QStringLiteral("Navigated to definition: %1:%2\n").arg(filePath).arg(oneBasedLine));
                    }
                });
        connect(m_state->chrome.editorTabManager, &EditorTabManager::findReferencesRequested, this,
                [this](const QString& f, const QString& s, int l, int c, const QString& sym) {
                    if (auto* rw = m_state->lazyRegistry->ensureReferencesResultsWidget()) {
                        (void)rw->findReferences(f, s, l, c, sym);
                    }
                });
        connect(m_state->chrome.editorTabManager, &EditorTabManager::callHierarchyRequested, this, [this](const QString& f, const QString& s, int l, int c) { if (auto* he = m_state->lazyRegistry->ensureHierarchyExplorerWidget()) he->showCallHierarchy(f, s, l, c); });
        connect(m_state->chrome.editorTabManager, &EditorTabManager::typeHierarchyRequested, this, [this](const QString& f, const QString& s, int l, int c) { if (auto* he = m_state->lazyRegistry->ensureHierarchyExplorerWidget()) he->showTypeHierarchy(f, s, l, c); });
    }

    bindShortcutManagerHooks();
    qApp->installEventFilter(this);

    m_state->dialogs.plainJaneTooltip = new gridlock::PlainJaneTooltip(this);
    populateDefaultShowcaseTargets();
    for (QComboBox* cb : findChildren<QComboBox*>()) {
        for (int i = 0; i < cb->count(); ++i) {
            if (cb->itemData(i, Qt::ToolTipRole).toString().isEmpty()) cb->setItemData(i, cb->itemText(i), Qt::ToolTipRole);
        }
    }
    loadBreakpointMetadataFromConfig();
    if (m_state->chrome.editorTabManager) connect(m_state->chrome.editorTabManager, &EditorTabManager::rankBreakpointChanged, this, &MainWindow::onRankBreakpointChanged);

    // Defer fallback tutorial source load past MainWindow::show() so the shell paints immediately;
    // skipped automatically if CLI flags or user actions open a file before the first tick.
    const QPointer<MainWindow> deferredSelf(this);
    QTimer::singleShot(0, this, [deferredSelf]() {
        if (!deferredSelf || deferredSelf->m_state->debug.isClosing ||
            deferredSelf->m_state->debug.isShuttingDown ||
            deferredSelf->m_state->debug.tutorialPickerActive) {
            return;
        }
        (void)deferredSelf->runStartupCrashRecovery();
        if (!deferredSelf || deferredSelf->m_state->debug.isClosing || deferredSelf->m_state->debug.isShuttingDown) return;
        if (!deferredSelf->m_state->debug.currentFile.isEmpty() ||
            (deferredSelf->m_state->chrome.editorTabManager && deferredSelf->m_state->chrome.editorTabManager->count() > 0)) {
            return;
        }
        const QString initialSource = resolveTutorialTarget(QStringLiteral("tutorial/inspection_demo.cpp"));
        if (QFileInfo::exists(initialSource)) {
            deferredSelf->loadSourceFile(initialSource);
            if (!deferredSelf || deferredSelf->m_state->debug.isClosing || deferredSelf->m_state->debug.isShuttingDown) return;
            bindSourceViewGraphSignals(deferredSelf.data(), deferredSelf->sourceCodeView());
            if (!deferredSelf->m_state->debug.persistentBreakpoints.isEmpty() || !deferredSelf->m_state->debug.breakpointRankMeta.isEmpty()) {
                deferredSelf->loadBreakpointMetadataFromConfig();
            }
        }
    });

    auto& cfg = gridlock::core::ConfigManager::instance();
    if (windowFlags() & Qt::FramelessWindowHint) {
        setWindowFlags((windowFlags() & ~Qt::FramelessWindowHint) | Qt::Window | Qt::WindowTitleHint |
                       Qt::WindowSystemMenuHint | Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint);
    }
    setMenuBarWindowControlsVisible(cfg.showMenuBarWindowControls());
    cfg.registerMenuBarWindowControlsListener(this, [this](bool vis) { setMenuBarWindowControlsVisible(vis); });
    if (m_state->chrome.submitSlurmJobAction) m_state->chrome.submitSlurmJobAction->setVisible(cfg.hpcSettings().enableSlurmMenu);
    cfg.registerSlurmMenuVisibilityListener(this, [this](bool vis) {
        if (m_state->chrome.submitSlurmJobAction) m_state->chrome.submitSlurmJobAction->setVisible(vis);
    });
    applyPreferredScreenRouting(cfg.preferredMonitor(), cfg.openUnfocused());
    loadRemoteTargetDialogState();
    syncCoordinatorWithConfig();
    // Defer plugin discovery, symbol inspection, and dlopen() past MainWindow::show().
    QTimer::singleShot(0, this, [deferredSelf]() {
        if (deferredSelf && !deferredSelf->m_state->debug.isClosing && !deferredSelf->m_state->debug.isShuttingDown) {
            deferredSelf->initializePluginSubsystem();
        }
    });
    bindVariablesDockMemoryReader();
    bindLiveMemViewHandlers();

    // Restore saved desktop geometry, dock configuration, and splitter layout after all docks (including PluginReportDock) exist.
    bool hasRestoredStateV9 = false;
    bool restoredGeoV9 = false;
    QString restoredPerspective = QStringLiteral("Source");
    QString restoredBottomGroup;
    QString restoredBottomTabObj;
    QByteArray restoredMasterSplitterState;
    QStringList restoredFloatingDocks;
    QHash<QString, QRect> restoredFloatingRects;
    QStringList restoredHiddenBottomTabs;
    {
        QSettings settings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
        restoredHiddenBottomTabs = settings.value(QStringLiteral("MainWindow/HiddenBottomTabs_v9")).toStringList();
        const bool hasSavedState = settings.contains(QStringLiteral("MainWindow/State_v9"));
        const bool hasSavedGeo = settings.contains(QStringLiteral("MainWindow/Geometry_v9"));
        if (QGuiApplication::platformName() != QStringLiteral("offscreen") || hasSavedState || hasSavedGeo) {
            if (hasSavedGeo && restoreGeometry(settings.value(QStringLiteral("MainWindow/Geometry_v9")).toByteArray())) {
                restoredGeoV9 = true;
                clampGeometryToAvailableScreens();
            }
            if (hasSavedState) {
                restoredPerspective = settings.value(QStringLiteral("MainWindow/Perspective_v9"), QStringLiteral("Source")).toString();
                const QByteArray rawState = settings.value(QStringLiteral("MainWindow/State_v9")).toByteArray();
                hasRestoredStateV9 = gridlock::core::utils::BufferRecoveryJournal::isPlausibleQtStateBlob(rawState) &&
                                     restoreState(rawState);
                m_state->zen.disassemblySplitPinned = settings.value(QStringLiteral("MainWindow/DisassemblySplitPinned_v9"), false).toBool();
                const int savedDisOri = settings.value(QStringLiteral("MainWindow/DisassemblySplitOrientation_v9"), 0).toInt();
                if (savedDisOri == 1) m_state->zen.disassemblySplitOrientationOverride = Qt::Horizontal;
                else if (savedDisOri == 2) m_state->zen.disassemblySplitOrientationOverride = Qt::Vertical;
                if (hasRestoredStateV9) {
                    restoredBottomGroup = settings.value(QStringLiteral("MainWindow/BottomRailGroup_v9")).toString();
                    restoredBottomTabObj = settings.value(QStringLiteral("MainWindow/BottomActiveTab_v9")).toString();
                    restoredFloatingDocks = settings.value(QStringLiteral("MainWindow/FloatingDocks_v9")).toStringList();
                    for (const QString& dockName : restoredFloatingDocks) {
                        if (dockName.isEmpty() || dockName == QLatin1String("ExecutionControlDock")) continue;
                        const QRect savedRect = settings.value(QStringLiteral("MainWindow/FloatingDockRect_v9_") + dockName).toRect();
                        if (savedRect.isValid()) restoredFloatingRects.insert(dockName, savedRect);
                        if (auto* dock = findChild<QDockWidget*>(dockName)) {
                            if (!isDockFloating(dock)) toggleDockFloating(dock);
                            if (savedRect.isValid() && savedRect.width() >= 180 && savedRect.height() >= 120) {
                                QRect clamped = savedRect;
                                if (QScreen* scr = QGuiApplication::primaryScreen(); scr && scr->availableGeometry().isValid()) {
                                    bool intersectsAny = false;
                                    for (QScreen* s : QGuiApplication::screens()) {
                                        if (s && s->availableGeometry().intersects(clamped)) { intersectsAny = true; break; }
                                    }
                                    if (!intersectsAny) {
                                        const QRect avail = scr->availableGeometry();
                                        const int w = (std::min)(clamped.width(), avail.width());
                                        const int h = (std::min)(clamped.height(), avail.height());
                                        clamped = QRect(std::clamp(clamped.x(), avail.left(), (std::max)(avail.left(), avail.right() - w + 1)),
                                                        std::clamp(clamped.y(), avail.top(), (std::max)(avail.top(), avail.bottom() - h + 1)),
                                                        w, h);
                                    }
                                }
                                dock->setGeometry(clamped);
                            }
                        }
                    }
                    ensureTwoZoneRightDocks(false);
                }
            }
            for (auto* splitter : findChildren<QSplitter*>()) {
                if (splitter->objectName().isEmpty()) continue;
                const QByteArray st = settings.value(QStringLiteral("MainWindow/Splitter_v9_") + splitter->objectName()).toByteArray();
                if (gridlock::core::utils::BufferRecoveryJournal::isPlausibleQtStateBlob(st)) {
                    if (splitter->objectName() == QLatin1String("MasterHorizontalSplitter")) {
                        restoredMasterSplitterState = st;
                        if (m_state->zen.disassemblyPlaceholder) m_state->zen.disassemblyPlaceholder->setVisible(true);
                    }
                    splitter->restoreState(st);
                }
            }
        }
    }
    if (!restoredGeoV9 && (width() < 800 || height() < 600)) resize(1440, 900);
    for (auto* dock : findChildren<QDockWidget*>()) {
        const auto area = dockWidgetArea(dock);
        if (area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea) {
            dock->setMinimumWidth(150); dock->setMaximumWidth(QWIDGETSIZE_MAX);
            if (dock->widget()) { dock->widget()->setMinimumWidth(150); dock->widget()->setMaximumWidth(QWIDGETSIZE_MAX); }
        }
    }
    for (auto* tabBar : findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (tabBar->count() == 0) tabBar->hide();
        tabBar->setUsesScrollButtons(true); tabBar->setElideMode(Qt::ElideNone); tabBar->setExpanding(false);
    }

    if (m_state->chrome.variablesDockWidget) connect(m_state->chrome.variablesDockWidget, &gridlock::VariablesDockWidget::sendToCalculatorRequested, this, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
    if (m_state->chrome.editorTabManager) {
        for (SourceCodeView* sv : m_state->chrome.editorTabManager->openViews()) connect(sv, &SourceCodeView::sendToCalculatorRequested, this, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
        connect(m_state->chrome.editorTabManager, &EditorTabManager::currentChanged, this, [this](int) {
            if (auto* sv = getSourceCodeView()) connect(sv, &SourceCodeView::sendToCalculatorRequested, this, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
        });
        connect(m_state->chrome.editorTabManager, &EditorTabManager::jumpHistoryChanged, this, &MainWindow::updateNavigationButtons);
    }
    m_state->debug.previewFixtureOnly = false;
    if (m_state->chrome.serverRackView) m_state->chrome.serverRackView->setSessionIdle(m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : 8);
    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
            this, [this](const QString&) { if (!m_state->debug.isShuttingDown && !m_state->debug.isClosing) propagateThemeToAllWidgets(); });
    if (gridlock::core::ThemeManager::instance().currentStyleSheet().isEmpty()) {
        gridlock::core::ThemeManager::instance().loadPersistedTheme();
    } else {
        propagateThemeToAllWidgets();
    }
    if (!hasRestoredStateV9) {
        setWorkspacePerspective(WorkspacePerspective::Source);
    } else {
        m_state->zen.workspacePerspective =
            workspacePerspectiveFromString(restoredPerspective).value_or(WorkspacePerspective::Source);
        const bool isBin = (m_state->zen.workspacePerspective == WorkspacePerspective::Binary);
        if (m_state->zen.disassemblySplitPinned) syncDisassemblySplitLayout();
        else if (m_state->zen.workspacePerspective == WorkspacePerspective::Source) setEditorViewMode(EditorViewMode::SourceOnly);
        else if (isBin) setEditorViewMode(EditorViewMode::BinaryHex);
        else if (auto* sp = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"))) {
            const QList<int> restoredSizes = sp->sizes();
            const bool showDis = (restoredSizes.value(1) > 0);
            m_state->zen.editorViewMode = showDis ? EditorViewMode::SplitSourceAsm : EditorViewMode::SourceOnly;
            if (showDis) {
                if (DisassemblyView* dv = m_state->lazyRegistry->ensureDisassemblyView()) {
                    dv->setVisible(true);
                    if (!isVisible()) {
                        sp->resize((std::max)(sp->width(), sp->minimumSizeHint().width()), sp->height());
                    }
                    if (!restoredMasterSplitterState.isEmpty()) sp->restoreState(restoredMasterSplitterState);
                    else sp->setSizes(restoredSizes);
                }
            } else {
                if (m_state->zen.disassemblyPlaceholder) m_state->zen.disassemblyPlaceholder->hide();
                if (m_state->chrome.disassemblyView) m_state->chrome.disassemblyView->setVisible(false);
            }
        }
        if (m_state->chrome.perspSourceBtn) m_state->chrome.perspSourceBtn->setChecked(m_state->zen.workspacePerspective == WorkspacePerspective::Source);
        if (m_state->chrome.perspDebugBtn) m_state->chrome.perspDebugBtn->setChecked(m_state->zen.workspacePerspective == WorkspacePerspective::Debug);
        if (m_state->chrome.perspBinaryBtn) m_state->chrome.perspBinaryBtn->setChecked(m_state->zen.workspacePerspective == WorkspacePerspective::Binary);
        if (!restoredHiddenBottomTabs.isEmpty()) {
            for (const QString& obj : std::as_const(restoredHiddenBottomTabs)) {
                if (!obj.isEmpty()) m_state->zen.hiddenBottomTabs.insert(obj);
            }
            if (m_state->chrome.bottomTabs) {
                bool anyEnabledTab = false;
                for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
                    const QString obj = effectiveTabObjectName(m_state->chrome.bottomTabs->widget(i));
                    if (m_state->zen.hiddenBottomTabs.contains(obj)) {
                        m_state->chrome.bottomTabs->setTabVisible(i, false);
                    } else if (!obj.isEmpty()) {
                        anyEnabledTab = true;
                    }
                }
                if (!anyEnabledTab) {
                    if (auto* bc = findChild<QWidget*>(QStringLiteral("bottomDockContainer"))) bc->setVisible(false);
                }
            }
        }
        if (!restoredBottomGroup.isEmpty()) selectBottomToolGroup(restoredBottomGroup);
        syncBottomRailVisibility();
        if (!restoredBottomTabObj.isEmpty() && !m_state->zen.hiddenBottomTabs.contains(restoredBottomTabObj) && m_state->chrome.bottomTabs) {
            for (int i = 0; i < m_state->chrome.bottomTabs->count(); ++i) {
                if (QWidget* w = m_state->chrome.bottomTabs->widget(i); w && effectiveTabObjectName(w) == restoredBottomTabObj) {
                    activateBottomTab(m_state->lazyRegistry->materializeBottomTabAt(i));
                    break;
                }
            }
        }
        syncRankCountChrome();
        syncDisassemblyDecompilerVisibility(isBin);
        syncDockHeaderVisibility();
        syncViewMenuCheckStates();
    }
    syncExecutionScopeUi();
    if (m_state->chrome.variablesDockWidget) connect(m_state->chrome.variablesDockWidget, &gridlock::VariablesDockWidget::rankSelectionChanged, this, &MainWindow::setFocusedRank, Qt::UniqueConnection);
    if (m_state->chrome.memView) connect(m_state->chrome.memView, &MemView::rankSelected, this, &MainWindow::setFocusedRank, Qt::UniqueConnection);
    if (m_state->chrome.expressionEvaluatorWidget) {
        disconnect(m_state->chrome.expressionEvaluatorWidget, &ExpressionEvaluatorWidget::evaluateRequested, this, nullptr);
        connect(m_state->chrome.expressionEvaluatorWidget, &ExpressionEvaluatorWidget::evaluateRequested, this, &MainWindow::evaluateExpressionFromWidget);
    }
    refreshStatusBarMemoryTelemetry();
    m_state->chrome.telemetryTimer = new QTimer(this);
    connect(m_state->chrome.telemetryTimer, &QTimer::timeout, this, &MainWindow::refreshStatusBarMemoryTelemetry);
    m_state->chrome.telemetryTimer->start(1500);
    setupSessionAutoSaveTimer();
    setProperty("gl_ctor_done", true);
    if (hasRestoredStateV9) {
        m_state->lazyRegistry->materializeVisibleLazyDocksAfterRestore();
    }
}

int MainWindow::configuredRankCount() const {
    return m_state->chrome.rankCountSpin ? m_state->chrome.rankCountSpin->value() : 4;
}

void MainWindow::setMenuBarWindowControlsVisible(bool visible) {
    m_state->chrome.menuBarWindowControlsVisible = visible;
    if (QMenuBar* mb = menuBar(); mb && m_state->chrome.windowControlsWidget) {
        if (visible) {
            refreshToolbarIcons();
            if (mb->cornerWidget(Qt::TopRightCorner) != m_state->chrome.windowControlsWidget) {
                mb->setCornerWidget(m_state->chrome.windowControlsWidget, Qt::TopRightCorner);
            }
            m_state->chrome.windowControlsWidget->setVisible(true);
            mb->updateGeometry();
        } else {
            if (mb->cornerWidget(Qt::TopRightCorner) == m_state->chrome.windowControlsWidget) {
                mb->setCornerWidget(nullptr, Qt::TopRightCorner);
            }
            m_state->chrome.windowControlsWidget->setParent(this);
            m_state->chrome.windowControlsWidget->setVisible(false);
            mb->updateGeometry();
        }
    }
}

/**
 * @brief Constructs application menu bar actions, shortcuts, and dialog triggers.
 *
 * Populates File, Edit, View, Tools, and Help menus with project wizards,
 * session serialization, SLURM batch submissions, and build triggers.
 */
void MainWindow::setupMenu() {
    QMenuBar* menuBar = new QMenuBar(this);
    menuBar->setNativeMenuBar(false);
    setMenuBar(menuBar);
    class MenuBarDragFilter final : public QObject {
    public:
        MenuBarDragFilter(MainWindow* mw, QMenuBar* mb) : QObject(mb), m_mw(mw), m_mb(mb) {}
        bool eventFilter(QObject*, QEvent* ev) override {
            if (!ev || (ev->type() != QEvent::MouseButtonPress && ev->type() != QEvent::MouseButtonDblClick)) return false;
            if (!m_mw || !m_mb || m_mw->isShuttingDown() || !m_mw->areMenuBarWindowControlsVisible()) return false;
            auto* me = static_cast<QMouseEvent*>(ev);
            if (me->button() == Qt::LeftButton && !m_mb->actionAt(me->position().toPoint())) {
                if (ev->type() == QEvent::MouseButtonDblClick) m_mw->isMaximized() ? m_mw->showNormal() : m_mw->showMaximized();
                else if (QWindow* win = m_mw->windowHandle()) win->startSystemMove();
                return true;
            }
            return false;
        }
    private:
        QPointer<MainWindow> m_mw; QPointer<QMenuBar> m_mb;
    };
    menuBar->installEventFilter(new MenuBarDragFilter(this, menuBar));
    m_state->chrome.windowControlsWidget = new QWidget(this); m_state->chrome.windowControlsWidget->setObjectName(QStringLiteral("windowControlsWidget"));
    auto* wcLay = new QHBoxLayout(m_state->chrome.windowControlsWidget); wcLay->setContentsMargins(4, 0, 2, 0); wcLay->setSpacing(2);
    auto mkWinBtn = [&](const QString& objName, const QString& tip) {
        auto* btn = new QToolButton(m_state->chrome.windowControlsWidget); btn->setObjectName(objName); btn->setToolTip(tip);
        btn->setAccessibleName(tip);
        btn->setAutoRaise(true); btn->setFixedSize(28, 22); btn->setCursor(Qt::PointingHandCursor);
        wcLay->addWidget(btn); return btn;
    };
    m_state->chrome.windowMinimizeBtn = mkWinBtn(QStringLiteral("windowMinimizeBtn"), tr("Minimize"));
    m_state->chrome.windowMaximizeBtn = mkWinBtn(QStringLiteral("windowMaximizeBtn"), tr("Maximize"));
    m_state->chrome.windowCloseBtn = mkWinBtn(QStringLiteral("windowCloseBtn"), tr("Close"));
    m_state->chrome.windowControlsWidget->setVisible(false);
    connect(m_state->chrome.windowMinimizeBtn, &QToolButton::clicked, this, &QWidget::showMinimized);
    connect(m_state->chrome.windowMaximizeBtn, &QToolButton::clicked, this, [this]() { isMaximized() ? showNormal() : showMaximized(); refreshToolbarIcons(); });
    connect(m_state->chrome.windowCloseBtn, &QToolButton::clicked, this, &QWidget::close);
    refreshToolbarIcons();

    // Construct File menu with workspace, project wizard, and session triggers.
    QMenu* fileMenu = menuBar->addMenu(tr("&File"));
    fileMenu->setObjectName(QStringLiteral("menuFile"));
    fileMenu->setToolTipsVisible(true);

    QAction* newAction = fileMenu->addAction(tr("&New Project..."));
    newAction->setObjectName(QStringLiteral("file.new_project"));
    newAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    newAction->setToolTip(tr("Create or import an HPC/MPI workspace project"));
    connect(newAction, &QAction::triggered, this, &MainWindow::openNewProjectWizard);

    QAction* openProjAction = fileMenu->addAction(tr("&Open Workspace..."));
    openProjAction->setObjectName(QStringLiteral("file.open_workspace"));
    connect(openProjAction, &QAction::triggered, this, [this]() {
        const QString dir = FileDialogHelper::getExistingDirectory(this, QStringLiteral("Open Workspace"), m_state->debug.activeWorkspaceDir);
        if (!dir.isEmpty()) (void)openWorkspaceWithWindowChoice(dir);
    });

    QAction* openBuildFileAction = fileMenu->addAction(tr("Open Project (&Build File)..."));
    openBuildFileAction->setObjectName(QStringLiteral("actionOpenProjectBuildFile"));
    openBuildFileAction->setProperty("accessibleName", tr("Open Project from Build File"));
    openBuildFileAction->setToolTip(tr("Open a project by selecting its main build file (CMakeLists.txt, meson.build, MODULE.bazel, Cargo.toml, Makefile, etc.)"));
    connect(openBuildFileAction, &QAction::triggered, this, &MainWindow::openProjectFromBuildFileDialog);

    QAction* openAction = fileMenu->addAction(tr("Open &Source File..."));
    openAction->setObjectName(QStringLiteral("actionOpenSourceFile"));
    openAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_O));
    connect(openAction, &QAction::triggered, this, &MainWindow::openFile);

    QAction* quickOpenAction = fileMenu->addAction(tr("&Quick Open File..."));
    quickOpenAction->setObjectName(QStringLiteral("actionQuickOpen"));
    quickOpenAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_P));
    connect(quickOpenAction, &QAction::triggered, this, [this]() { openCommandPalette(QString()); });

    QAction* saveAction = fileMenu->addAction(tr("&Save Source File"));
    saveAction->setObjectName(QStringLiteral("actionSaveSourceFile"));
    saveAction->setShortcut(QKeySequence::Save);
    connect(saveAction, &QAction::triggered, this, [this]() {
        if (auto* v = getSourceCodeView()) {
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
            if (v->property("isPlaygroundTab").toBool() && m_state->chrome.editorTabManager) {
                (void)m_state->chrome.editorTabManager->savePlaygroundBuffer(v, false);
                return;
            }
#endif
            if (v->isModified()) v->saveToFile();
        }
    });

    QAction* saveAllAction = fileMenu->addAction(tr("Save &All"));
    saveAllAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    connect(saveAllAction, &QAction::triggered, this, [this]() {
        if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->saveAllModifiedTabs();
    });
    fileMenu->addSeparator();

    QMenu* sessionActionsMenu = fileMenu->addMenu(tr("Session A&ctions"));
    sessionActionsMenu->setObjectName(QStringLiteral("menuFileSessionActions"));
    QAction* saveNowAct = sessionActionsMenu->addAction(tr("Save S&ession"));
    saveNowAct->setObjectName(QStringLiteral("actionSaveSession"));
    connect(saveNowAct, &QAction::triggered, this, [this]() { saveSession(true); });
    QAction* saveSessionAction = sessionActionsMenu->addAction(tr("Save Session &As..."));
    connect(saveSessionAction, &QAction::triggered, this, &MainWindow::saveSessionAs);
    QAction* loadSessionAction = sessionActionsMenu->addAction(tr("&Load Session..."));
    connect(loadSessionAction, &QAction::triggered, this, &MainWindow::loadSession);

    m_state->chrome.recentSessionsMenu = fileMenu->addMenu(tr("&Recent Sessions"));
    m_state->chrome.recentSessionsMenu->setObjectName(QStringLiteral("menuRecentSessions"));
    connect(m_state->chrome.recentSessionsMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentSessionsMenu);
    rebuildRecentSessionsMenu();
    m_state->chrome.sessionSnapshotsMenu = fileMenu->addMenu(tr("Session Sna&pshots"));
    m_state->chrome.sessionSnapshotsMenu->setObjectName(QStringLiteral("menuSessionSnapshots"));
    connect(m_state->chrome.sessionSnapshotsMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildSessionSnapshotsMenu);
    fileMenu->addSeparator();

    QMenu* projectConfigMenu = fileMenu->addMenu(tr("Project && Con&fig"));
    projectConfigMenu->setObjectName(QStringLiteral("menuFileProjectConfig"));
    projectConfigMenu->setToolTipsVisible(true);
    QAction* projSetAction = projectConfigMenu->addAction(tr("Project Se&ttings..."));
    connect(projSetAction, &QAction::triggered, this, [this]() {
        ProjectSettingsDialog dlg(this);
        if (dlg.exec() == QDialog::Accepted) {
            syncCoordinatorWithConfig();
            if (m_state->chrome.terminalDock) m_state->chrome.terminalDock->setWorkingDirectory(QString::fromStdString(gridlock::core::ConfigManager::instance().projectSettings().workingDirectory));
        }
    });
    QAction* openGlobalCfgAct = projectConfigMenu->addAction(tr("Open Global Config (config.toml)"));
    openGlobalCfgAct->setObjectName(QStringLiteral("actionOpenGlobalConfig"));
    openGlobalCfgAct->setProperty("accessibleName", tr("Open Global Config (config.toml)"));
    openGlobalCfgAct->setToolTip(tr("Edit GridLock's global config.toml in the built-in editor with live autoreload"));
    connect(openGlobalCfgAct, &QAction::triggered, this, [this]() { (void)openGlobalConfigInEditor(); });

    QAction* openWsCfgAct = projectConfigMenu->addAction(tr("Open Workspace Config"));
    openWsCfgAct->setObjectName(QStringLiteral("actionOpenWorkspaceConfig"));
    openWsCfgAct->setProperty("accessibleName", tr("Open Workspace Config"));
    openWsCfgAct->setToolTip(tr("Edit the active workspace .gridlock TOML configuration in the built-in editor"));
    connect(openWsCfgAct, &QAction::triggered, this, [this]() { (void)openWorkspaceConfigInEditor(); });
    projectConfigMenu->addSeparator();
    m_state->chrome.trustWorkspaceAction = projectConfigMenu->addAction(tr("&Trust Workspace..."));
    m_state->chrome.trustWorkspaceAction->setObjectName(QStringLiteral("actionFileTrustWorkspace"));
    m_state->chrome.trustWorkspaceAction->setProperty("accessibleName", tr("Trust Workspace"));
    connect(m_state->chrome.trustWorkspaceAction, &QAction::triggered, this,
            &MainWindow::openWorkspaceTrustDialog);
    connect(projectConfigMenu, &QMenu::aboutToShow, this, &MainWindow::refreshWorkspaceTrustAction);
    connect(fileMenu, &QMenu::aboutToShow, this, &MainWindow::refreshWorkspaceTrustAction);
    gridlock::core::ConfigManager::instance().registerWorkspaceTrustListener(
        this, [this](const QString& root, bool trusted) { onWorkspaceTrustStateChanged(root, trusted); });
    refreshWorkspaceTrustAction();
    fileMenu->addSeparator();
    QAction* exitAct = fileMenu->addAction(tr("E&xit"), this, &MainWindow::close);
    exitAct->setObjectName(QStringLiteral("actionExit"));
    exitAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Q));

    // Construct Edit menu with focus-aware editor operations and Preferences dialog trigger.
    QMenu* editMenu = menuBar->addMenu(tr("&Edit"));
    editMenu->setObjectName(QStringLiteral("menuEdit"));
    const QList<std::pair<QString, QKeySequence>> editActions = {
        {QStringLiteral("&Undo"), QKeySequence::Undo}, {QStringLiteral("&Redo"), QKeySequence::Redo}, {QStringLiteral("Cu&t"), QKeySequence::Cut},
        {QStringLiteral("&Copy"), QKeySequence::Copy}, {QStringLiteral("&Paste"), QKeySequence::Paste}, {QStringLiteral("Select &All"), QKeySequence::SelectAll},
        {QStringLiteral("&Find in View..."), QKeySequence(Qt::CTRL | Qt::Key_F)}, {QStringLiteral("&Go to Line..."), QKeySequence(Qt::CTRL | Qt::Key_L)},
        {QStringLiteral("&Toggle Comment"), QKeySequence(Qt::CTRL | Qt::Key_Slash)}};
    for (int i = 0; i < editActions.size(); ++i) {
        if (i == 2 || i == 6) editMenu->addSeparator();
        QAction* act = editMenu->addAction(editActions[i].first); act->setShortcut(editActions[i].second);
        QString actLabel = editActions[i].first;
        actLabel.remove(QLatin1Char('&'));
        if (actLabel.startsWith(QStringLiteral("Find"))) act->setObjectName(QStringLiteral("actionFindInView"));
        connect(act, &QAction::triggered, this, [this, actLabel]() { triggerEditMenuAction(actLabel); });
    }
    QMenu* codeFmtMenu = editMenu->addMenu(tr("Code && For&matting"));
    codeFmtMenu->setObjectName(QStringLiteral("menuEditCodeFormatting"));
    codeFmtMenu->setToolTipsVisible(true);
    QAction* gotoDefAction = codeFmtMenu->addAction(tr("Go to &Definition"));
    gotoDefAction->setObjectName(QStringLiteral("actionGoToDefinition"));
    gotoDefAction->setShortcut(QKeySequence(Qt::Key_F12));
    connect(gotoDefAction, &QAction::triggered, this, &MainWindow::goToDefinitionAtCursor);
    QAction* findRefsAction = codeFmtMenu->addAction(tr("Find &References"));
    findRefsAction->setObjectName(QStringLiteral("actionFindReferences"));
    findRefsAction->setProperty("accessibleName", tr("Find References"));
    findRefsAction->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F12));
    findRefsAction->setToolTip(tr("Find all references to the symbol at cursor via LSP"));
    connect(findRefsAction, &QAction::triggered, this, &MainWindow::findReferencesAtCursor);
    QAction* switchHdrAct = codeFmtMenu->addAction(tr("Switch &Header / Source"));
    switchHdrAct->setObjectName(QStringLiteral("file.switch_header_source"));
    switchHdrAct->setShortcuts({QKeySequence(Qt::ALT | Qt::Key_O), QKeySequence(Qt::Key_F4)});
    connect(switchHdrAct, &QAction::triggered, this, [this]() {
        if (m_state->chrome.editorTabManager) m_state->chrome.editorTabManager->switchHeaderSource();
    });
    codeFmtMenu->addSeparator();
    QAction* fmtDocAct = codeFmtMenu->addAction(tr("Format &Document"));
    fmtDocAct->setObjectName(QStringLiteral("actionFormatDocument"));
    fmtDocAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I));
    connect(fmtDocAct, &QAction::triggered, this, [this]() {
        if (auto* sv = sourceCodeView()) sv->formatDocument();
    });
    QAction* fmtSelAct = codeFmtMenu->addAction(tr("Format &Selection"));
    fmtSelAct->setObjectName(QStringLiteral("actionFormatSelection"));
    fmtSelAct->setShortcut(QKeySequence(QStringLiteral("Ctrl+K, Ctrl+F")));
    connect(fmtSelAct, &QAction::triggered, this, [this]() {
        if (auto* sv = sourceCodeView()) sv->formatSelection();
    });
    registerEditMenuBinaryPatchActions(codeFmtMenu);
    editMenu->addSeparator();
    QAction* prefAction = editMenu->addAction(tr("Pre&ferences..."));
    prefAction->setObjectName(QStringLiteral("actionPreferences"));
    prefAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    connect(prefAction, &QAction::triggered, this, &MainWindow::openPreferences);

    setupRefactorMenu(menuBar);

    m_state->chrome.viewMenu = menuBar->addMenu(tr("&View"));
    m_state->chrome.viewMenu->setObjectName(QStringLiteral("menuView"));
    QAction* cmdPaletteAction = m_state->chrome.viewMenu->addAction(tr("&Command Palette..."));
    cmdPaletteAction->setObjectName(QStringLiteral("actionCommandPalette"));
    cmdPaletteAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
    connect(cmdPaletteAction, &QAction::triggered, this, [this]() { openCommandPalette(QStringLiteral(">")); });

    setupDebugMenu(menuBar);
    setupVcsMenu(menuBar);

    // Construct Tools menu for smart build system compilation, visualizers, and HPC utilities.
    QMenu* toolsMenu = menuBar->addMenu(tr("&Tools"));
    toolsMenu->setObjectName(QStringLiteral("menuTools"));
    QAction* buildAction = toolsMenu->addAction(tr("&Build Target"));
    buildAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    connect(buildAction, &QAction::triggered, this, &MainWindow::buildTargetWorkflow);

    QAction* runTestsAction = toolsMenu->addAction(tr("Run &Tests"));
    connect(runTestsAction, &QAction::triggered, this, &MainWindow::runTargetRequested);

    QMenu* buildProjectMenu = toolsMenu->addMenu(tr("Build && &Project Tools"));
    buildProjectMenu->setObjectName(QStringLiteral("menuToolsBuildProject"));
    QAction* cleanAction = buildProjectMenu->addAction(tr("&Clean Target"));
    connect(cleanAction, &QAction::triggered, this, &MainWindow::cleanTargetWorkflow);
    QAction* rebuildAction = buildProjectMenu->addAction(tr("Re&build Target"));
    connect(rebuildAction, &QAction::triggered, this, &MainWindow::rebuildTargetWorkflow);
    QAction* reconfAction = buildProjectMenu->addAction(tr("&Reconfigure Build Directory"));
    reconfAction->setObjectName(QStringLiteral("actionReconfigureBuildDir"));
    connect(reconfAction, &QAction::triggered, this, &MainWindow::reconfigureTargetWorkflow);
    buildProjectMenu->addSeparator();
    QAction* makeAutoAction = buildProjectMenu->addAction(tr("&Make && Autotools Project..."));
    makeAutoAction->setObjectName(QStringLiteral("actionMakeAutotoolsManager"));
    connect(makeAutoAction, &QAction::triggered, this, [this]() { openMakeAutotoolsDialog(); });
    QAction* rustOdinZigAction = buildProjectMenu->addAction(tr("Rust, Odin && &Zig Project..."));
    rustOdinZigAction->setObjectName(QStringLiteral("actionRustOdinZigProject"));
    connect(rustOdinZigAction, &QAction::triggered, this, [this]() { openRustOdinZigDialog(); });

    toolsMenu->addSeparator();
    QMenu* vizMenu = toolsMenu->addMenu(tr("&HPC && Memory Visualizers"));
    vizMenu->setObjectName(QStringLiteral("menuToolsHpcVisualizers"));
    QAction* ptrGraphAction = vizMenu->addAction(tr("&Pointer && Struct Graph Visualizer..."));
    ptrGraphAction->setObjectName(QStringLiteral("actionPointerGraphVisualizer"));
    connect(ptrGraphAction, &QAction::triggered, this, [this]() { openPointerGraphVisualizer(); });
    QAction* arrayPlotAct = vizMenu->addAction(tr("&Array && Field Plotter..."), this, [this]() { openArrayPlotter(); });
    arrayPlotAct->setObjectName(QStringLiteral("actionArrayPlotter"));
    arrayPlotAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_G));
    QAction* compareRanksMemAct = vizMenu->addAction(tr("Compare Ranks in &Memory..."), this, [this]() {
        if (MemView* mv = m_state->lazyRegistry->ensureMemView()) {
            activateBottomTab(mv);
            mv->openRankDiffMode();
        }
    });
    compareRanksMemAct->setObjectName(QStringLiteral("actionCompareRanksInMemory"));
    QAction* structLayoutAct = vizMenu->addAction(tr("&Struct Layout && Cache-Line Inspector..."));
    structLayoutAct->setObjectName(QStringLiteral("actionStructLayoutInspector"));
    connect(structLayoutAct, &QAction::triggered, this, [this]() { openStructLayoutInspector(); });

    QAction* progCalcAction = toolsMenu->addAction(tr("Pro&grammer's Calculator..."));
    progCalcAction->setObjectName(QStringLiteral("actionProgrammerCalculator"));
    progCalcAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C));
    connect(progCalcAction, &QAction::triggered, this, &MainWindow::openProgrammerCalculator);

    QAction* caliperReportAction = toolsMenu->addAction(tr("Open &Caliper Report (.cali)..."));
    caliperReportAction->setObjectName(QStringLiteral("actionOpenCaliperReport"));
    connect(caliperReportAction, &QAction::triggered, this, [this]() { openCaliperReport(); });

    toolsMenu->addSeparator();
    QMenu* diagAutoMenu = toolsMenu->addMenu(tr("&Diagnostics && Automation"));
    diagAutoMenu->setObjectName(QStringLiteral("menuToolsDiagnosticsAutomation"));
    QAction* exportMiTraceAction = diagAutoMenu->addAction(tr("&Export Sanitized GDB/MI Trace..."));
    exportMiTraceAction->setObjectName(QStringLiteral("actionExportSanitizedMiTrace"));
    connect(exportMiTraceAction, &QAction::triggered, this, [this]() { (void)exportSanitizedMiTrace(); });
    QAction* cleanShmAction = diagAutoMenu->addAction(tr("Clean Stale &HPC Shared Memory (/dev/shm/psm3_shm.*)..."));
    cleanShmAction->setObjectName(QStringLiteral("actionCleanHpcShmRemnants"));
    connect(cleanShmAction, &QAction::triggered, this, [this]() { (void)cleanHpcFabricRemnants(); });
    m_state->chrome.toggleMcpServerAction = diagAutoMenu->addAction(tr("Enable Localhost &MCP Server (127.0.0.1 SSE)"));
    m_state->chrome.toggleMcpServerAction->setObjectName(QStringLiteral("actionToggleMcpSseServer"));
    m_state->chrome.toggleMcpServerAction->setCheckable(true);
    connect(m_state->chrome.toggleMcpServerAction, &QAction::toggled, this, &MainWindow::toggleMcpSseServer);
    QAction* uiShowcaseAct = diagAutoMenu->addAction(tr("UI Control Showcase"));
    uiShowcaseAct->setObjectName(QStringLiteral("ui.control_showcase"));
    uiShowcaseAct->setVisible(false);
    connect(uiShowcaseAct, &QAction::triggered, this, &MainWindow::openUiControlShowcase);

    toolsMenu->addSeparator();
    m_state->chrome.toolsPluginsMenu = toolsMenu->addMenu(tr("Plugins"));
    m_state->chrome.toolsPluginsMenu->setObjectName(QStringLiteral("menuToolsPlugins"));
    connect(m_state->chrome.toolsPluginsMenu, &QMenu::aboutToShow, this, [this]() {
        initializePluginSubsystem();
        rebuildToolsPluginsMenu();
    });

    QMenu* luaMenu = toolsMenu->addMenu(tr("&Lua Scripting"));
    luaMenu->setObjectName(QStringLiteral("menuToolsLuaScripting"));
    QAction* reloadInitLuaAct = luaMenu->addAction(tr("Reload &init.lua"));
    reloadInitLuaAct->setObjectName(QStringLiteral("actionReloadInitLua"));
    connect(reloadInitLuaAct, &QAction::triggered, this, &MainWindow::reloadInitLua);
    QAction* openInitLuaAct = luaMenu->addAction(tr("&Open / Create init.lua..."));
    openInitLuaAct->setObjectName(QStringLiteral("actionOpenOrCreateInitLua"));
    connect(openInitLuaAct, &QAction::triggered, this, &MainWindow::openOrCreateInitLua);
#if !(defined(GRIDLOCK_HAS_LUA) && GRIDLOCK_HAS_LUA)
    const QString luaDisabledTip = tr("Lua scripting is disabled in this build.");
    luaMenu->menuAction()->setEnabled(false);
    luaMenu->menuAction()->setVisible(false);
    reloadInitLuaAct->setEnabled(false);
    reloadInitLuaAct->setVisible(false);
    reloadInitLuaAct->setToolTip(luaDisabledTip);
    reloadInitLuaAct->setProperty("gl_feature_unavailable", true);
    openInitLuaAct->setEnabled(false);
    openInitLuaAct->setVisible(false);
    openInitLuaAct->setToolTip(luaDisabledTip);
    openInitLuaAct->setProperty("gl_feature_unavailable", true);
#endif

    setupWindowMenu(menuBar);

    // Construct Help menu with Documentation, Interactive Tutorials, and About dialog.
    QMenu* helpMenu = menuBar->addMenu(tr("&Help"));
    helpMenu->setObjectName(QStringLiteral("menuHelp"));
    helpMenu->setToolTipsVisible(true);
    QAction* onlineDocsAction = helpMenu->addAction(tr("&Documentation (hpcdebug.com)"));
    onlineDocsAction->setObjectName(QStringLiteral("actionHelpOnlineDocs"));
    const QString docsTip =
        tr("Open the GridLock documentation at https://hpcdebug.com in your default web browser");
    onlineDocsAction->setToolTip(docsTip);
    onlineDocsAction->setStatusTip(docsTip);
    onlineDocsAction->setProperty("helpDocsUrl", QStringLiteral("https://hpcdebug.com"));
    connect(onlineDocsAction, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://hpcdebug.com")));
    });
    QAction* tutorialsAction = helpMenu->addAction(tr("&Interactive Tutorials..."), this, [this]() { (void)execTutorialDialog(); });
    tutorialsAction->setObjectName(QStringLiteral("actionInteractiveTutorials"));
    helpMenu->addSeparator();
    QAction* aboutAction = helpMenu->addAction(tr("&About GridLock"));
    aboutAction->setObjectName(QStringLiteral("actionAboutGridLock"));
    connect(aboutAction, &QAction::triggered, this, [this]() {
        AboutDialog::execAboutDialog(this);
    });
}

void MainWindow::configurePerfHud(bool cliPerfHudFlag, const QString& perfLogPath,
                                  bool screenshotModeActive,
                                  bool capturePerfHudOverride) {
    if (!PerfHudOverlay::shouldEnableOverlay(cliPerfHudFlag, screenshotModeActive,
                                             capturePerfHudOverride)) {
        if (m_state->chrome.perfHud) {
            m_state->chrome.perfHud->hide();
            m_state->chrome.perfHud->deleteLater();
            m_state->chrome.perfHud = nullptr;
        }
        return;
    }
    if (!m_state->chrome.perfHud) {
        m_state->chrome.perfHud = new PerfHudOverlay(this);
    }
    if (!perfLogPath.isEmpty()) {
        m_state->chrome.perfHud->setPerfLogPath(perfLogPath);
    }
    m_state->chrome.perfHud->repositionInParent();
    m_state->chrome.perfHud->show();
    m_state->chrome.perfHud->raise();
}

}  // namespace gridlock::ui