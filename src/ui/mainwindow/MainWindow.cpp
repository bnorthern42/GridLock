/**
 * @file MainWindow.cpp
 * @brief Core construction, subview accessors, hover tooltip, and menu bar setup for MainWindow.
 */

#include "MainWindow.hpp"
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
#include "../EditorTabManager.hpp"
#include "../dialogs/project/AboutDialog.hpp"
#include "../dialogs/project/ProjectSettingsDialog.hpp"
#include "../docks/HierarchyExplorerWidget.hpp"
#include "../docks/TerminalDockWidget.hpp"
#include "../docks/VariablesDockWidget.hpp"
#include "../utils/FileDialogHelper.hpp"
#include "../views/disassembly/DisassemblyView.hpp"
#include "../views/memory/MemView.hpp"
#include "../views/memory/RegisterView.hpp"
#include "../views/mpi/ServerRackView.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/ExpressionEvaluatorWidget.hpp"
#include "../widgets/LazyWidgetHost.hpp"
#include "../widgets/console/HpcConsoleWidget.hpp"
#include "../widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../widgets/mpi/MpiNetworkLogWidget.hpp"
#include "../widgets/explorer/ProjectExplorerWidget.hpp"
#include <algorithm>
#include <utility>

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
    if (m_plainJaneTooltip) m_plainJaneTooltip->hideTooltip();
}

MpiNetworkLogWidget* MainWindow::networkLog() { return m_mpiDiagnosticsWidget ? m_mpiDiagnosticsWidget->networkLogWidget() : nullptr; }
const MpiNetworkLogWidget* MainWindow::networkLog() const { return m_mpiDiagnosticsWidget ? m_mpiDiagnosticsWidget->networkLogWidget() : nullptr; }
SourceCodeView* MainWindow::sourceCodeView() { return m_editorTabManager ? m_editorTabManager->currentSourceCodeView() : nullptr; }
const SourceCodeView* MainWindow::sourceCodeView() const { return m_editorTabManager ? m_editorTabManager->currentSourceCodeView() : nullptr; }
SourceCodeView* MainWindow::getSourceCodeView() { return sourceCodeView(); }
const SourceCodeView* MainWindow::getSourceCodeView() const { return sourceCodeView(); }

/**
 * @brief Constructs the main application window and initializes docking architecture.
 * @param parent Optional parent widget context.
 */
MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    if (!gridlock::core::ThemeManager::instance().currentStyleSheet().isEmpty()) {
        m_constructedThemeSignature = currentThemeStyleSignature();
    }
    auto* slurmBackend = new gridlock::core::LocalSlurmBackend(this);
    m_hpcBackend = slurmBackend;
    setupUi();
    setupMenu();
    setupDocks();
    setupCallStackDock();
    setupBreakpointsDock();
    registerViewMenuToolbarAndDockActions();
    setupStatusBar();
    setupPluginRestartBanner();

    connect(slurmBackend, &gridlock::core::LocalSlurmBackend::statusMessage, this,
            [this](const QString& msg, bool isErr) {
                if (m_isShuttingDown || m_isClosing) return;
                if (m_spackManager) m_spackManager->appendMessage(msg, isErr);
                appendProgramOutput(-1, QStringLiteral("[Slurm] %1").arg(msg), isErr);
                flushProgramOutputBatch();
            });
    connect(slurmBackend, &gridlock::core::LocalSlurmBackend::jobStateChanged, this,
            [this](int jobId, const QString& state) {
                if (m_isShuttingDown || m_isClosing) return;
                updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("SLURM JOB %1: %2").arg(jobId).arg(state));
                updateDebugToolbarState();
            });
    connect(slurmBackend, &gridlock::core::LocalSlurmBackend::jobFailed, this,
            [this](int jobId, const QString&) {
                if (m_isShuttingDown || m_isClosing) return;
                updateStatusTelemetry(m_currentSeekOrPc,
                                      jobId > 0 ? QStringLiteral("SLURM FAILED (%1)").arg(jobId)
                                                : QStringLiteral("SLURM ERROR"));
                updateDebugToolbarState();
            });
    connect(slurmBackend, &gridlock::core::LocalSlurmBackend::attachTargetsReady, this,
            [this, slurmBackend](int jobId, const QList<RemoteTargetSpec>& targets, const QStringList& computeEndpoints) {
                if (m_isShuttingDown || m_isClosing) return;
                m_attachingSlurmJob = true;
                const bool attached = attachToRemoteTargets(targets);
                m_attachingSlurmJob = false;
                if (!attached) {
                    const QString err = QStringLiteral("Failed to attach GDB to Slurm job %1 endpoints (%2); cancelling allocation.")
                                            .arg(jobId)
                                            .arg(computeEndpoints.join(QStringLiteral(", ")));
                    if (m_spackManager) m_spackManager->appendMessage(err, true);
                    appendProgramOutput(-1, QStringLiteral("[Slurm] %1").arg(err), true);
                    flushProgramOutputBatch();
                    slurmBackend->cancelSlurmJob(jobId);
                    updateStatusTelemetry(m_currentSeekOrPc, QStringLiteral("SLURM ATTACH FAILED"));
                    updateDebugToolbarState();
                    return;
                }
                const int rankCount = targets.size();
                for (int r = 0; r < rankCount && r < computeEndpoints.size(); ++r) {
                    if (m_mpiDiagnosticsWidget) {
                        m_mpiDiagnosticsWidget->updateLiveRankRow(
                            r, 0, QStringLiteral("PAUSED"), QStringLiteral("slurm"),
                            computeEndpoints[r], QStringLiteral("0x00000000"), rankCount);
                    }
                }
                updateStatusTelemetry(m_currentSeekOrPc,
                                      QStringLiteral("SLURM JOB %1 (%2 RANK%3)")
                                          .arg(jobId)
                                          .arg(rankCount)
                                          .arg(rankCount == 1 ? QString() : QStringLiteral("S")));
                updateDebugToolbarState();
            });

    // Keep active file tracking synchronized whenever F12 Go-to-Definition switches editor tabs.
    if (m_editorTabManager) {
        connect(m_editorTabManager, &EditorTabManager::definitionJumpRequested, this,
                [this](const QString& filePath, int oneBasedLine, int) {
                    m_currentFile = filePath;
                    if (networkLog()) {
                        networkLog()->appendText(QStringLiteral("Navigated to definition: %1:%2\n").arg(filePath).arg(oneBasedLine));
                    }
                });
        connect(m_editorTabManager, &EditorTabManager::callHierarchyRequested, this, [this](const QString& f, const QString& s, int l, int c) { if (auto* he = ensureHierarchyExplorerWidget()) he->showCallHierarchy(f, s, l, c); });
        connect(m_editorTabManager, &EditorTabManager::typeHierarchyRequested, this, [this](const QString& f, const QString& s, int l, int c) { if (auto* he = ensureHierarchyExplorerWidget()) he->showTypeHierarchy(f, s, l, c); });
    }

    bindShortcutManagerHooks();
    qApp->installEventFilter(this);

    m_plainJaneTooltip = new gridlock::PlainJaneTooltip(this);
    populateDefaultShowcaseTargets();
    for (QComboBox* cb : findChildren<QComboBox*>()) {
        for (int i = 0; i < cb->count(); ++i) {
            if (cb->itemData(i, Qt::ToolTipRole).toString().isEmpty()) cb->setItemData(i, cb->itemText(i), Qt::ToolTipRole);
        }
    }
    loadBreakpointMetadataFromConfig();
    if (m_editorTabManager) connect(m_editorTabManager, &EditorTabManager::rankBreakpointChanged, this, &MainWindow::onRankBreakpointChanged);

    // Defer fallback tutorial source load past MainWindow::show() so the shell paints immediately;
    // skipped automatically if CLI flags or user actions open a file before the first tick.
    const QPointer<MainWindow> deferredSelf(this);
    QTimer::singleShot(0, this, [deferredSelf]() {
        if (!deferredSelf || deferredSelf->m_isClosing || deferredSelf->m_isShuttingDown) return;
        if (!deferredSelf->m_currentFile.isEmpty() ||
            (deferredSelf->m_editorTabManager && deferredSelf->m_editorTabManager->count() > 0)) {
            return;
        }
        const QString initialSource = resolveTutorialTarget(QStringLiteral("tutorial/inspection_demo.cpp"));
        if (QFileInfo::exists(initialSource)) {
            deferredSelf->loadSourceFile(initialSource);
            if (!deferredSelf || deferredSelf->m_isClosing || deferredSelf->m_isShuttingDown) return;
            bindSourceViewGraphSignals(deferredSelf.data(), deferredSelf->sourceCodeView());
            if (!deferredSelf->m_persistentBreakpoints.isEmpty() || !deferredSelf->m_breakpointRankMeta.isEmpty()) {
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
    if (m_submitSlurmJobAction) m_submitSlurmJobAction->setVisible(cfg.hpcSettings().enableSlurmMenu);
    cfg.registerSlurmMenuVisibilityListener(this, [this](bool vis) {
        if (m_submitSlurmJobAction) m_submitSlurmJobAction->setVisible(vis);
    });
    applyPreferredScreenRouting(cfg.preferredMonitor(), cfg.openUnfocused());
    loadRemoteTargetDialogState();
    syncCoordinatorWithConfig();
    // Defer plugin discovery, symbol inspection, and dlopen() past MainWindow::show().
    QTimer::singleShot(0, this, [deferredSelf]() {
        if (deferredSelf && !deferredSelf->m_isClosing && !deferredSelf->m_isShuttingDown) {
            deferredSelf->initializePluginSubsystem();
        }
    });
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
                m_disassemblySplitPinned = settings.value(QStringLiteral("MainWindow/DisassemblySplitPinned_v9"), false).toBool();
                const int savedDisOri = settings.value(QStringLiteral("MainWindow/DisassemblySplitOrientation_v9"), 0).toInt();
                if (savedDisOri == 1) m_disassemblySplitOrientationOverride = Qt::Horizontal;
                else if (savedDisOri == 2) m_disassemblySplitOrientationOverride = Qt::Vertical;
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
                        if (m_disassemblyPlaceholder) m_disassemblyPlaceholder->setVisible(true);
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

    if (m_variablesDockWidget) connect(m_variablesDockWidget, &gridlock::VariablesDockWidget::sendToCalculatorRequested, this, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
    if (m_registerView) connect(m_registerView, &RegisterView::sendToCalculatorRequested, this, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
    if (m_memView) connect(m_memView, &MemView::sendToCalculatorRequested, this, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
    if (m_disassemblyView) connect(m_disassemblyView, &DisassemblyView::sendToCalculatorRequested, this, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
    if (m_editorTabManager) {
        for (SourceCodeView* sv : m_editorTabManager->openViews()) connect(sv, &SourceCodeView::sendToCalculatorRequested, this, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
        connect(m_editorTabManager, &EditorTabManager::currentChanged, this, [this](int) {
            if (auto* sv = getSourceCodeView()) connect(sv, &SourceCodeView::sendToCalculatorRequested, this, &MainWindow::openProgrammerCalculatorWithText, Qt::UniqueConnection);
        });
    }
    m_previewFixtureOnly = false;
    if (m_serverRackView) m_serverRackView->setSessionIdle(m_rankCountSpin ? m_rankCountSpin->value() : 8);
    connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
            this, [this](const QString&) { if (!m_isShuttingDown && !m_isClosing) propagateThemeToAllWidgets(); });
    if (gridlock::core::ThemeManager::instance().currentStyleSheet().isEmpty()) {
        gridlock::core::ThemeManager::instance().loadPersistedTheme();
    } else {
        propagateThemeToAllWidgets();
    }
    if (!hasRestoredStateV9) {
        setWorkspacePerspective(WorkspacePerspective::Source);
    } else {
        m_workspacePerspective =
            workspacePerspectiveFromString(restoredPerspective).value_or(WorkspacePerspective::Source);
        const bool isBin = (m_workspacePerspective == WorkspacePerspective::Binary);
        if (m_disassemblySplitPinned) syncDisassemblySplitLayout();
        else if (m_workspacePerspective == WorkspacePerspective::Source) setEditorViewMode(EditorViewMode::SourceOnly);
        else if (isBin) setEditorViewMode(EditorViewMode::BinaryHex);
        else if (auto* sp = findChild<QSplitter*>(QStringLiteral("MasterHorizontalSplitter"))) {
            const QList<int> restoredSizes = sp->sizes();
            const bool showDis = (restoredSizes.value(1) > 0);
            m_editorViewMode = showDis ? EditorViewMode::SplitSourceAsm : EditorViewMode::SourceOnly;
            if (showDis) {
                if (DisassemblyView* dv = ensureDisassemblyView()) {
                    dv->setVisible(true);
                    if (!isVisible()) {
                        sp->resize((std::max)(sp->width(), sp->minimumSizeHint().width()), sp->height());
                    }
                    if (!restoredMasterSplitterState.isEmpty()) sp->restoreState(restoredMasterSplitterState);
                    else sp->setSizes(restoredSizes);
                }
            } else {
                if (m_disassemblyPlaceholder) m_disassemblyPlaceholder->hide();
                if (m_disassemblyView) m_disassemblyView->setVisible(false);
            }
        }
        if (m_perspSourceBtn) m_perspSourceBtn->setChecked(m_workspacePerspective == WorkspacePerspective::Source);
        if (m_perspDebugBtn) m_perspDebugBtn->setChecked(m_workspacePerspective == WorkspacePerspective::Debug);
        if (m_perspBinaryBtn) m_perspBinaryBtn->setChecked(m_workspacePerspective == WorkspacePerspective::Binary);
        if (!restoredHiddenBottomTabs.isEmpty()) {
            for (const QString& obj : std::as_const(restoredHiddenBottomTabs)) {
                if (!obj.isEmpty()) m_hiddenBottomTabs.insert(obj);
            }
            if (m_bottomTabs) {
                bool anyEnabledTab = false;
                for (int i = 0; i < m_bottomTabs->count(); ++i) {
                    const QString obj = effectiveTabObjectName(m_bottomTabs->widget(i));
                    if (m_hiddenBottomTabs.contains(obj)) {
                        m_bottomTabs->setTabVisible(i, false);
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
        if (!restoredBottomTabObj.isEmpty() && !m_hiddenBottomTabs.contains(restoredBottomTabObj) && m_bottomTabs) {
            for (int i = 0; i < m_bottomTabs->count(); ++i) {
                if (QWidget* w = m_bottomTabs->widget(i); w && effectiveTabObjectName(w) == restoredBottomTabObj) {
                    activateBottomTab(materializeBottomTabAt(i));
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
    if (m_variablesDockWidget) connect(m_variablesDockWidget, &gridlock::VariablesDockWidget::rankSelectionChanged, this, &MainWindow::setFocusedRank, Qt::UniqueConnection);
    if (m_memView) connect(m_memView, &MemView::rankSelected, this, &MainWindow::setFocusedRank, Qt::UniqueConnection);
    if (m_expressionEvaluatorWidget) {
        disconnect(m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::evaluateRequested, this, nullptr);
        connect(m_expressionEvaluatorWidget, &ExpressionEvaluatorWidget::evaluateRequested, this, &MainWindow::evaluateExpressionFromWidget);
    }
    refreshStatusBarMemoryTelemetry();
    m_telemetryTimer = new QTimer(this);
    connect(m_telemetryTimer, &QTimer::timeout, this, &MainWindow::refreshStatusBarMemoryTelemetry);
    m_telemetryTimer->start(1500);
    setupSessionAutoSaveTimer();
    setProperty("gl_ctor_done", true);
    if (hasRestoredStateV9) {
        materializeVisibleLazyDocksAfterRestore();
    }
}

int MainWindow::configuredRankCount() const {
    return m_rankCountSpin ? m_rankCountSpin->value() : 4;
}

void MainWindow::setMenuBarWindowControlsVisible(bool visible) {
    m_menuBarWindowControlsVisible = visible;
    if (QMenuBar* mb = menuBar(); mb && m_windowControlsWidget) {
        if (visible) {
            refreshToolbarIcons();
            if (mb->cornerWidget(Qt::TopRightCorner) != m_windowControlsWidget) {
                mb->setCornerWidget(m_windowControlsWidget, Qt::TopRightCorner);
            }
            m_windowControlsWidget->setVisible(true);
            mb->updateGeometry();
        } else {
            if (mb->cornerWidget(Qt::TopRightCorner) == m_windowControlsWidget) {
                mb->setCornerWidget(nullptr, Qt::TopRightCorner);
            }
            m_windowControlsWidget->setParent(this);
            m_windowControlsWidget->setVisible(false);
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
    setMenuBar(menuBar);
    class MenuBarDragFilter final : public QObject {
    public:
        MenuBarDragFilter(MainWindow* mw, QMenuBar* mb) : QObject(mb), m_mw(mw), m_mb(mb) {}
        bool eventFilter(QObject*, QEvent* ev) override {
            if (!m_mw || !m_mb || !m_mw->areMenuBarWindowControlsVisible()) return false;
            if (ev->type() == QEvent::MouseButtonPress || ev->type() == QEvent::MouseButtonDblClick) {
                auto* me = static_cast<QMouseEvent*>(ev);
                if (me->button() == Qt::LeftButton && !m_mb->actionAt(me->position().toPoint())) {
                    if (ev->type() == QEvent::MouseButtonDblClick) m_mw->isMaximized() ? m_mw->showNormal() : m_mw->showMaximized();
                    else if (QWindow* win = m_mw->windowHandle()) win->startSystemMove();
                    return true;
                }
            }
            return false;
        }
    private:
        MainWindow* m_mw = nullptr; QMenuBar* m_mb = nullptr;
    };
    menuBar->installEventFilter(new MenuBarDragFilter(this, menuBar));
    m_windowControlsWidget = new QWidget(this); m_windowControlsWidget->setObjectName(QStringLiteral("windowControlsWidget"));
    auto* wcLay = new QHBoxLayout(m_windowControlsWidget); wcLay->setContentsMargins(4, 0, 2, 0); wcLay->setSpacing(2);
    auto mkWinBtn = [&](const QString& objName, const QString& tip) {
        auto* btn = new QToolButton(m_windowControlsWidget); btn->setObjectName(objName); btn->setToolTip(tip);
        btn->setAutoRaise(true); btn->setFixedSize(28, 22); btn->setCursor(Qt::PointingHandCursor);
        wcLay->addWidget(btn); return btn;
    };
    m_windowMinimizeBtn = mkWinBtn(QStringLiteral("windowMinimizeBtn"), tr("Minimize"));
    m_windowMaximizeBtn = mkWinBtn(QStringLiteral("windowMaximizeBtn"), tr("Maximize"));
    m_windowCloseBtn = mkWinBtn(QStringLiteral("windowCloseBtn"), tr("Close"));
    m_windowControlsWidget->setVisible(false);
    connect(m_windowMinimizeBtn, &QToolButton::clicked, this, &QWidget::showMinimized);
    connect(m_windowMaximizeBtn, &QToolButton::clicked, this, [this]() { isMaximized() ? showNormal() : showMaximized(); refreshToolbarIcons(); });
    connect(m_windowCloseBtn, &QToolButton::clicked, this, &QWidget::close);
    refreshToolbarIcons();

    // Construct File menu with workspace, project wizard, and session triggers.
    QMenu* fileMenu = menuBar->addMenu(tr("&File"));
    fileMenu->setObjectName(QStringLiteral("menuFile"));

    QAction* newAction = fileMenu->addAction(tr("&New Project..."));
    newAction->setObjectName(QStringLiteral("file.new_project"));
    newAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    newAction->setToolTip(tr("Create or import an HPC/MPI workspace project"));
    connect(newAction, &QAction::triggered, this, &MainWindow::openNewProjectWizard);

    QAction* openProjAction = fileMenu->addAction(tr("&Open Workspace..."));
    openProjAction->setObjectName(QStringLiteral("file.open_workspace"));
    connect(openProjAction, &QAction::triggered, this, [this]() {
        const QString dir = FileDialogHelper::getExistingDirectory(this, QStringLiteral("Open Workspace"), m_activeWorkspaceDir);
        if (!dir.isEmpty()) switchWorkspaceDirectory(dir);
    });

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
            if (v->property("isPlaygroundTab").toBool() && m_editorTabManager) {
                (void)m_editorTabManager->savePlaygroundBuffer(v, false);
                return;
            }
#endif
            if (v->isModified()) v->saveToFile();
        }
    });

    QAction* saveAllAction = fileMenu->addAction(tr("Save &All"));
    saveAllAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    connect(saveAllAction, &QAction::triggered, this, [this]() {
        if (m_editorTabManager) m_editorTabManager->saveAllModifiedTabs();
    });

    QAction* switchHdrAct = fileMenu->addAction(tr("Switch &Header/Source"));
    switchHdrAct->setObjectName(QStringLiteral("file.switch_header_source"));
    switchHdrAct->setShortcut(QKeySequence(Qt::Key_F4));
    connect(switchHdrAct, &QAction::triggered, this, [this]() {
        if (m_editorTabManager) m_editorTabManager->switchHeaderSource();
    });
    fileMenu->addSeparator();

    QAction* saveNowAct = fileMenu->addAction(tr("Save S&ession")); saveNowAct->setObjectName(QStringLiteral("actionSaveSession"));
    connect(saveNowAct, &QAction::triggered, this, [this]() { saveSession(true); });
    QAction* saveSessionAction = fileMenu->addAction(tr("Save Session &As...")); connect(saveSessionAction, &QAction::triggered, this, &MainWindow::saveSessionAs);
    QAction* loadSessionAction = fileMenu->addAction(tr("&Load Session...")); connect(loadSessionAction, &QAction::triggered, this, &MainWindow::loadSession);

    m_recentSessionsMenu = fileMenu->addMenu(tr("&Recent Sessions")); m_recentSessionsMenu->setObjectName(QStringLiteral("menuRecentSessions"));
    connect(m_recentSessionsMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentSessionsMenu);
    rebuildRecentSessionsMenu();
    m_sessionSnapshotsMenu = fileMenu->addMenu(tr("Session Sna&pshots")); m_sessionSnapshotsMenu->setObjectName(QStringLiteral("menuSessionSnapshots"));
    connect(m_sessionSnapshotsMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildSessionSnapshotsMenu);
    fileMenu->addSeparator();

    QAction* projSetAction = fileMenu->addAction(tr("Project Se&ttings..."));
    connect(projSetAction, &QAction::triggered, this, [this]() {
        ProjectSettingsDialog dlg(this);
        if (dlg.exec() == QDialog::Accepted) {
            syncCoordinatorWithConfig();
            if (m_terminalDock) m_terminalDock->setWorkingDirectory(QString::fromStdString(gridlock::core::ConfigManager::instance().projectSettings().workingDirectory));
        }
    });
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
    QAction* gotoDefAction = editMenu->addAction(tr("Go to &Definition"));
    gotoDefAction->setObjectName(QStringLiteral("actionGoToDefinition"));
    gotoDefAction->setShortcut(QKeySequence(Qt::Key_F12));
    connect(gotoDefAction, &QAction::triggered, this, &MainWindow::goToDefinitionAtCursor);
    registerEditMenuBinaryPatchActions(editMenu);
    editMenu->addSeparator();
    QAction* prefAction = editMenu->addAction(tr("Pre&ferences..."));
    prefAction->setObjectName(QStringLiteral("actionPreferences"));
    prefAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    connect(prefAction, &QAction::triggered, this, &MainWindow::openPreferences);

    m_viewMenu = menuBar->addMenu(tr("&View"));
    m_viewMenu->setObjectName(QStringLiteral("menuView"));
    QAction* cmdPaletteAction = m_viewMenu->addAction(tr("&Command Palette..."));
    cmdPaletteAction->setObjectName(QStringLiteral("actionCommandPalette"));
    cmdPaletteAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
    connect(cmdPaletteAction, &QAction::triggered, this, [this]() { openCommandPalette(QStringLiteral(">")); });

    setupDebugMenu(menuBar);

    // Construct Tools menu for smart build system compilation, visualizers, and HPC utilities.
    QMenu* toolsMenu = menuBar->addMenu(tr("&Tools"));
    toolsMenu->setObjectName(QStringLiteral("menuTools"));
    QAction* buildAction = toolsMenu->addAction(tr("&Build Target"));
    buildAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    connect(buildAction, &QAction::triggered, this, &MainWindow::buildTargetWorkflow);

    QAction* cleanAction = toolsMenu->addAction(tr("&Clean Target"));
    connect(cleanAction, &QAction::triggered, this, &MainWindow::cleanTargetWorkflow);

    QAction* rebuildAction = toolsMenu->addAction(tr("Re&build Target"));
    connect(rebuildAction, &QAction::triggered, this, &MainWindow::rebuildTargetWorkflow);

    QAction* reconfAction = toolsMenu->addAction(tr("&Reconfigure Build Directory"));
    reconfAction->setObjectName(QStringLiteral("actionReconfigureBuildDir"));
    connect(reconfAction, &QAction::triggered, this, &MainWindow::reconfigureTargetWorkflow);

    QAction* runTestsAction = toolsMenu->addAction(tr("Run &Tests"));
    connect(runTestsAction, &QAction::triggered, this, &MainWindow::runTargetRequested);

    toolsMenu->addSeparator();
    QAction* ptrGraphAction = toolsMenu->addAction(tr("&Pointer && Struct Graph Visualizer..."));
    ptrGraphAction->setObjectName(QStringLiteral("actionPointerGraphVisualizer"));
    connect(ptrGraphAction, &QAction::triggered, this, [this]() { openPointerGraphVisualizer(); });
    QAction* arrayPlotAct = toolsMenu->addAction(tr("&Array && Field Plotter..."), this, [this]() { openArrayPlotter(); });
    arrayPlotAct->setObjectName(QStringLiteral("actionArrayPlotter"));
    arrayPlotAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_G));
    QAction* structLayoutAct = toolsMenu->addAction(tr("&Struct Layout && Cache-Line Inspector..."));
    structLayoutAct->setObjectName(QStringLiteral("actionStructLayoutInspector"));
    connect(structLayoutAct, &QAction::triggered, this, [this]() { openStructLayoutInspector(); });
    QAction* progCalcAction = toolsMenu->addAction(tr("Pro&grammer's Calculator..."));
    progCalcAction->setObjectName(QStringLiteral("actionProgrammerCalculator"));
    progCalcAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C));
    connect(progCalcAction, &QAction::triggered, this, &MainWindow::openProgrammerCalculator);

    toolsMenu->addSeparator();
    QAction* exportMiTraceAction = toolsMenu->addAction(tr("&Export Sanitized GDB/MI Trace..."));
    exportMiTraceAction->setObjectName(QStringLiteral("actionExportSanitizedMiTrace"));
    connect(exportMiTraceAction, &QAction::triggered, this, [this]() { (void)exportSanitizedMiTrace(); });

    QAction* cleanShmAction = toolsMenu->addAction(tr("Clean Stale &HPC Shared Memory (/dev/shm/psm3_shm.*)..."));
    cleanShmAction->setObjectName(QStringLiteral("actionCleanHpcShmRemnants"));
    connect(cleanShmAction, &QAction::triggered, this, [this]() { (void)cleanHpcFabricRemnants(); });

    m_toggleMcpServerAction = toolsMenu->addAction(tr("Enable Localhost &MCP Server (127.0.0.1 SSE)"));
    m_toggleMcpServerAction->setObjectName(QStringLiteral("actionToggleMcpSseServer"));
    m_toggleMcpServerAction->setCheckable(true);
    connect(m_toggleMcpServerAction, &QAction::toggled, this, &MainWindow::toggleMcpSseServer);

    QAction* uiShowcaseAct = toolsMenu->addAction(tr("UI Control Showcase"));
    uiShowcaseAct->setObjectName(QStringLiteral("ui.control_showcase"));
    uiShowcaseAct->setVisible(false);
    connect(uiShowcaseAct, &QAction::triggered, this, &MainWindow::openUiControlShowcase);

    toolsMenu->addSeparator();
    m_toolsPluginsMenu = toolsMenu->addMenu(tr("Plugins"));
    m_toolsPluginsMenu->setObjectName(QStringLiteral("menuToolsPlugins"));
    connect(m_toolsPluginsMenu, &QMenu::aboutToShow, this, [this]() {
        initializePluginSubsystem();
        rebuildToolsPluginsMenu();
    });

    // Construct Help menu with Interactive Tutorials and About dialog.
    QMenu* helpMenu = menuBar->addMenu(tr("&Help"));
    helpMenu->setObjectName(QStringLiteral("menuHelp"));
    QAction* tutorialsAction = helpMenu->addAction(tr("&Interactive Tutorials..."), this, [this]() { (void)execTutorialDialog(); });
    tutorialsAction->setObjectName(QStringLiteral("actionInteractiveTutorials"));
    helpMenu->addSeparator();
    QAction* aboutAction = helpMenu->addAction(tr("&About GridLock"));
    aboutAction->setObjectName(QStringLiteral("actionAboutGridLock"));
    connect(aboutAction, &QAction::triggered, this, [this]() {
        AboutDialog::execAboutDialog(this);
    });
}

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
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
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