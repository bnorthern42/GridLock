/**
 * @file test_ui_cohesion.cpp
 * @brief Integration tests for end-to-end step debugging, Slurm batch parsing/attach,
 *        GDB/MI nested-brace parsing, and State_v9 perspective/splitter persistence.
 */

#include "test_ui.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/widgets/DocksAndPanelsGridWidget.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include "../../src/core/Version.hpp"
#include "../../src/core/execution_control/EventPointRegistry.hpp"
#include "../../src/core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../src/core/hpc/system/LocalSlurmBackend.hpp"
#include "../../src/core/managers/BreakpointManager.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/dialogs/preferences/HpcSettingsPages.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/widgets/OpenMpInspectorWidget.hpp"
#include "../../src/ui/widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiMessageQueueWidget.hpp"
#include "../../src/ui/widgets/openmp/OpenMpTaskWidget.hpp"


void TestMainWindowUI::testViewDocksPanelsIconsAndOpenMpSubTabs() {
    using namespace gridlock::core::hpc;
    using namespace gridlock::ui;

    MainWindow& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
    mw.show();
    mw.resetDefaultWindowLayout();
    mw.setEditorViewMode(MainWindow::EditorViewMode::SourceOnly);
    QApplication::processEvents();

    QVERIFY2(mw.findChild<QMenu*>(QStringLiteral("menuViewDocks")) == nullptr,
             "3-column Docks & Panels popup submenu must be moved out of View menu into Preferences");
    QVERIFY2(mw.findChild<QMenu*>(QStringLiteral("menuViewBottomPanels")) == nullptr,
             "Redundant View -> Bottom Panels submenu must be removed");
    auto* docksPanelsAct = mw.findChild<QAction*>(QStringLiteral("actionViewDocksAndPanels"));
    QVERIFY(docksPanelsAct != nullptr);
    QVERIFY(docksPanelsAct->text().contains(QStringLiteral("Docks")));
    QVERIFY(docksPanelsAct->text().contains(QStringLiteral("Panels")));

    // Triggering View -> Docks & Panels... must open PreferencesDialog directly to the Docks & Panels tab.
    {
        bool openedToDocksTab = false;
        QTimer::singleShot(0, [&]() {
            if (auto* dlg = qobject_cast<PreferencesDialog*>(QApplication::activeModalWidget())) {
                auto* stack = dlg->findChild<QStackedWidget*>();
                auto* catTree = dlg->categoryTree();
                if (stack && catTree && catTree->currentItem() &&
                    catTree->currentItem()->text(0) == QStringLiteral("Docks & Panels") &&
                    dlg->docksPanelsPage() != nullptr &&
                    stack->currentWidget() &&
                    stack->currentWidget()->findChild<DocksPanelsSettingsPage*>(QStringLiteral("preferencesDocksPanelsPage")) == dlg->docksPanelsPage()) {
                    openedToDocksTab = true;
                }
                dlg->reject();
            }
        });
        docksPanelsAct->trigger();
        QApplication::processEvents();
        QVERIFY2(openedToDocksTab, "View -> Docks & Panels... must open PreferencesDialog directly to the Docks & Panels tab");
    }

    PreferencesDialog prefs(&mw);
    prefs.selectCategoryPage(11);
    prefs.show();
    QApplication::processEvents();
    QVERIFY(prefs.docksPanelsPage() != nullptr);
    auto* gridWidget = prefs.docksPanelsPage()->gridWidget();
    QVERIFY2(gridWidget != nullptr, "Preferences -> Docks & Panels must host multi-column DocksAndPanelsGridWidget");

    QSet<QString> seenLabels;
    for (QToolButton* btn : gridWidget->panelButtons()) {
        QVERIFY(btn != nullptr);
        QCOMPARE(btn->objectName(), QStringLiteral("DocksPanelToggleBtn"));
        QVERIFY(btn->isCheckable());
        QVERIFY2(!btn->text().trimmed().isEmpty(), "Panel toggle button must have non-empty text");
        QVERIFY2(!btn->icon().isNull(), qPrintable(QStringLiteral("Missing icon for panel button: %1").arg(btn->text())));
        QVERIFY2(!seenLabels.contains(btn->text()),
                 qPrintable(QStringLiteral("Duplicate panel label in Docks & Panels: %1").arg(btn->text())));
        seenLabels.insert(btn->text());
    }

    for (const QString& expected : {
             QStringLiteral("Project / Files"), QStringLiteral("Variables"), QStringLiteral("Watch"),
             QStringLiteral("Call Stack"), QStringLiteral("Breakpoints"), QStringLiteral("Symbols"),
             QStringLiteral("Server Rack"), QStringLiteral("Disassembly / CFG"), QStringLiteral("Registers & SIMD"),
             QStringLiteral("Memory View"), QStringLiteral("GDB / LLDB Console"), QStringLiteral("Evaluator"),
             QStringLiteral("Differential Grid"), QStringLiteral("MPI Diagnostics"),
             QStringLiteral("MPI Message Queue"), QStringLiteral("Collective Alignment"),
             QStringLiteral("OpenMP Inspector"), QStringLiteral("Package Manager"), QStringLiteral("Build Output"),
             QStringLiteral("Program Output"), QStringLiteral("Find in Files"), QStringLiteral("Terminal"),
             QStringLiteral("Reference Manual")}) {
        QVERIFY2(seenLabels.contains(expected),
                 qPrintable(QStringLiteral("Missing expected Docks & Panels entry: %1").arg(expected)));
    }
    auto* showActiveFooterBtn =
        gridWidget->footerButtonForActionName(QStringLiteral("actionShowActiveSessionPanels"));
    auto* resetLayoutFooterBtn =
        gridWidget->footerButtonForActionName(QStringLiteral("actionDocksResetDefaultLayout"));
    QVERIFY(showActiveFooterBtn != nullptr);
    QVERIFY(resetLayoutFooterBtn != nullptr);
    QCOMPARE(gridWidget->footerButtons().size(), 2);
    QCOMPARE(showActiveFooterBtn->objectName(), QStringLiteral("DocksPanelFooterBtn"));
    QCOMPARE(resetLayoutFooterBtn->objectName(), QStringLiteral("DocksPanelFooterBtn"));

    // Verify offscreen geometry, visibility, and theme-switch QSS refresh under both dark and light themes.
    {
        using gridlock::core::managers::ThemeManager;
        using gridlock::core::managers::ThemePolarity;
        auto& tm = ThemeManager::instance();
        const QString prevThemeId = tm.activeThemeId();
        const ThemePolarity prevPolarity = tm.isDarkMode() ? ThemePolarity::Dark : ThemePolarity::Light;
        auto restoreThemeGuard = qScopeGuard([&tm, prevThemeId, prevPolarity]() {
            if (!prevThemeId.isEmpty()) {
                tm.setTheme(prevThemeId, prevPolarity, ThemeManager::ThemePersistence::Transient);
            }
        });

        auto verifyGridButtonGeometry = [&](const char* themeLabel) {
            QApplication::processEvents();
            QVERIFY2(gridWidget->panelButtons().size() >= 23, themeLabel);
            for (QToolButton* btn : gridWidget->panelButtons()) {
                QVERIFY(btn != nullptr);
                QCOMPARE(btn->objectName(), QStringLiteral("DocksPanelToggleBtn"));
                QVERIFY2(btn->isVisible(),
                         qPrintable(QStringLiteral("[%1] Panel button not visible: %2").arg(QLatin1String(themeLabel), btn->text())));
                QVERIFY2(!btn->text().trimmed().isEmpty(),
                         qPrintable(QStringLiteral("[%1] Panel button has empty text").arg(QLatin1String(themeLabel))));
                QVERIFY2(btn->height() >= 26,
                         qPrintable(QStringLiteral("[%1] Panel button collapsed (%2px): %3")
                                        .arg(QLatin1String(themeLabel)).arg(btn->height()).arg(btn->text())));
                QVERIFY2(btn->width() >= 120,
                         qPrintable(QStringLiteral("[%1] Panel button too narrow (%2px): %3")
                                        .arg(QLatin1String(themeLabel)).arg(btn->width()).arg(btn->text())));
            }
            const QVector<QToolButton*> footerBtns = gridWidget->footerButtons();
            QCOMPARE(footerBtns.size(), 2);
            for (QToolButton* btn : footerBtns) {
                QVERIFY(btn != nullptr);
                QCOMPARE(btn->objectName(), QStringLiteral("DocksPanelFooterBtn"));
                QVERIFY2(btn->isVisible(),
                         qPrintable(QStringLiteral("[%1] Footer button not visible: %2").arg(QLatin1String(themeLabel), btn->text())));
                QVERIFY2(!btn->text().trimmed().isEmpty(),
                         qPrintable(QStringLiteral("[%1] Footer button has empty text").arg(QLatin1String(themeLabel))));
                QVERIFY2(btn->height() >= 26,
                         qPrintable(QStringLiteral("[%1] Footer button collapsed (%2px): %3")
                                        .arg(QLatin1String(themeLabel)).arg(btn->height()).arg(btn->text())));
                QVERIFY2(btn->width() >= 120,
                         qPrintable(QStringLiteral("[%1] Footer button too narrow (%2px): %3")
                                        .arg(QLatin1String(themeLabel)).arg(btn->width()).arg(btn->text())));
            }
        };

        tm.setTheme(QStringLiteral("gridlock_slate"), ThemePolarity::Dark, ThemeManager::ThemePersistence::Transient);
        QApplication::processEvents();
        const QString darkCss = gridWidget->styleSheet();
        QVERIFY(darkCss.contains(QStringLiteral("QToolButton#DocksPanelToggleBtn")));
        QVERIFY(darkCss.contains(QStringLiteral("QToolButton#DocksPanelFooterBtn")));
        verifyGridButtonGeometry("gridlock_slate");

        tm.setTheme(QStringLiteral("one_light"), ThemePolarity::Light, ThemeManager::ThemePersistence::Transient);
        QApplication::processEvents();
        const QString lightCss = gridWidget->styleSheet();
        QVERIFY(lightCss.contains(QStringLiteral("QToolButton#DocksPanelToggleBtn")));
        QVERIFY(lightCss.contains(QStringLiteral("QToolButton#DocksPanelFooterBtn")));
        QVERIFY2(lightCss != darkCss,
                 "Theme switch must re-apply scoped Docks & Panels QSS with new palette tokens");
        verifyGridButtonGeometry("one_light");
    }

    // Verify no secondary stacked OpenMpInspectorDock sits below the bottom dock;
    // instead, Threading / OpenMP sits directly below MPI on the bottom-left activity rail.
    QVERIFY2(mw.findChild<QDockWidget*>(QStringLiteral("OpenMpInspectorDock")) == nullptr,
             "OpenMP Inspector must be hosted in the bottom Threading rail category, not a stacked bottom dock");
    auto* bottomRail = mw.findChild<QWidget*>(QStringLiteral("bottomToolWindowRail"));
    auto* mpiRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_MPI"));
    auto* threadRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Threading"));
    auto* termRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Terminal"));
    QVERIFY(bottomRail && mpiRailBtn && threadRailBtn && termRailBtn);
    QVERIFY(!threadRailBtn->icon().isNull());
    for (const char* railName : {"bottomRailBtn_Build", "bottomRailBtn_Debug", "bottomRailBtn_MPI",
                                 "bottomRailBtn_Threading", "bottomRailBtn_Terminal", "bottomRailBtn_Docs"}) {
        auto* btn = mw.findChild<QToolButton*>(QLatin1String(railName));
        QVERIFY2(btn != nullptr && !btn->icon().isNull(), railName);
        QCOMPARE(btn->focusPolicy(), Qt::StrongFocus);
    }
    QCOMPARE(mw.bottomToolGroups(),
             (QStringList{QStringLiteral("Build"), QStringLiteral("Debug"), QStringLiteral("MPI"),
                          QStringLiteral("Threading"), QStringLiteral("Terminal"), QStringLiteral("Docs")}));
    QVERIFY2(threadRailBtn->y() > mpiRailBtn->y() && threadRailBtn->y() < termRailBtn->y(),
             "Threading/OpenMP rail icon must be positioned directly below MPI and above Terminal");

    // In Source Only with right-side docks closed: Project/Files & Terminal report true,
    // while Variables, Call Stack, Disassembly/CFG, and Server Rack report false.
    prefs.docksPanelsPage()->syncFromMainWindow();

    QToolButton* projBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_ProjectExplorerDock"));
    QToolButton* varsBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_VariablesDock"));
    QToolButton* watchBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_WatchExpressionsDock"));
    QToolButton* csBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_CallStackDock"));
    QToolButton* disBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleDisassemblyCfg"));
    QToolButton* buildBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleBuildOutput"));
    QToolButton* termBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleTerminal"));
    QToolButton* ompBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleOpenMpInspector"));
    QToolButton* mpiBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleMpiDiagnostics"));
    QToolButton* rackBtn = gridWidget->buttonForActionName(QStringLiteral("actionDockToggle_ServerRackDock"));
    QVERIFY(projBtn && varsBtn && watchBtn && csBtn && disBtn && buildBtn && termBtn && ompBtn && mpiBtn && rackBtn);

    QVERIFY2(projBtn->isChecked() && projBtn->font().bold(),
             "Visible Project / Files dock must be checked & bold in Docks & Panels");
    QVERIFY2(termBtn->isChecked() && termBtn->font().bold(),
             "Enabled Terminal panel must be checked & bold in Docks & Panels");
    QVERIFY2(buildBtn->isChecked() && buildBtn->font().bold(),
             "Visible Build Output bottom tab must be checked & bold in Docks & Panels");
    QVERIFY2(!varsBtn->isChecked() && !varsBtn->font().bold(),
             "Closed Variables dock in Source Only must be unchecked & regular weight");
    QVERIFY2(!csBtn->isChecked() && !csBtn->font().bold(),
             "Closed Call Stack dock in Source Only must be unchecked & regular weight");
    QVERIFY2(!disBtn->isChecked() && !disBtn->font().bold(),
             "Disassembly / CFG in Source Only must be unchecked & regular weight");
    QVERIFY2(!rackBtn->isChecked() && !rackBtn->font().bold(),
             "Hidden Server Rack dock must be unchecked & regular weight");

    // In Debug perspective: active front tabs (Variables, Call Stack) report true while
    // inactive tabified tabs behind them (Watch) report false!
    mw.setWorkspacePerspective(MainWindow::WorkspacePerspective::Debug);
    QApplication::processEvents();
    prefs.docksPanelsPage()->syncFromMainWindow();
    QVERIFY2(varsBtn->isChecked(), "Active front Variables dock must report true");
    QVERIFY2(csBtn->isChecked(), "Active front Call Stack dock must report true");
    QVERIFY2(!watchBtn->isChecked(), "Inactive tabified Watch dock behind Variables must report false");

    // Opening Preferences -> Docks & Panels and switching Layout Profile must load the
    // selected profile's saved/default panel set instead of mirroring live open docks.
    {
        mw.setWorkspacePerspective(MainWindow::WorkspacePerspective::Source);
        auto* projDock = mw.findChild<QDockWidget*>(QStringLiteral("ProjectExplorerDock"));
        QVERIFY(projDock != nullptr);
        projDock->setVisible(false);
        mw.setBottomTabVisibleByName(QStringLiteral("BuildDiagnosticsDock"), QStringLiteral("Build"), false);
        QApplication::processEvents();

        gridlock::core::ConfigManager::instance().resetBuiltInLayoutProfiles();
        gridlock::core::ConfigManager::instance().setActiveLayoutProfile(QStringLiteral("source"));

        PreferencesDialog livePrefs(&mw);
        livePrefs.show();
        QApplication::processEvents();
        livePrefs.selectCategoryPage(11);
        QApplication::processEvents();

        auto* page = livePrefs.docksPanelsPage();
        QVERIFY(page != nullptr);
        auto* profileCombo = page->findChild<QComboBox*>(QStringLiteral("layoutProfileCombo"));
        auto* resetProfilesBtn = page->findChild<QPushButton*>(QStringLiteral("resetLayoutProfilesBtn"));
        auto* liveGrid = page->gridWidget();
        QVERIFY(profileCombo && resetProfilesBtn && liveGrid);

        auto* liveProjBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_ProjectExplorerDock"));
        auto* liveVarsBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_VariablesDock"));
        auto* liveWatchBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_WatchExpressionsDock"));
        auto* liveCsBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_CallStackDock"));
        auto* liveBpBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_BreakpointsDock"));
        auto* liveDisBtn = liveGrid->buttonForActionName(QStringLiteral("actionPanelToggleDisassemblyCfg"));
        auto* liveRegBtn = liveGrid->buttonForActionName(QStringLiteral("actionDockToggle_RegisterViewDock"));
        auto* liveBuildBtn = liveGrid->buttonForActionName(QStringLiteral("actionPanelToggleBuildOutput"));
        QVERIFY(liveProjBtn && liveVarsBtn && liveWatchBtn && liveCsBtn && liveBpBtn && liveDisBtn && liveRegBtn && liveBuildBtn);

        // Source profile defaults must be shown even though Project/Build are hidden live.
        QVERIFY2(liveProjBtn->isChecked() && liveBuildBtn->isChecked(),
                 "Source profile must show Project / Files and Build Output checked from defaults");
        QVERIFY2(!liveVarsBtn->isChecked() && !liveWatchBtn->isChecked() && !liveDisBtn->isChecked(),
                 "Source profile must not check Debug-only panels");

        // Switching Layout Profile dropdown to Debug while MainWindow is in SOURCE mode
        // must immediately preview Debug defaults (Variables, Watch, Call Stack, Breakpoints, Disassembly, Registers).
        const int debugIdx = profileCombo->findData(QStringLiteral("debug"));
        QVERIFY(debugIdx >= 0);
        profileCombo->setCurrentIndex(debugIdx);
        QApplication::processEvents();
        QVERIFY2(liveVarsBtn->isChecked() && liveWatchBtn->isChecked() && liveCsBtn->isChecked() &&
                     liveBpBtn->isChecked() && liveDisBtn->isChecked() && liveRegBtn->isChecked(),
                 "Debug profile must check Variables, Watch, Call Stack, Breakpoints, Disassembly / CFG, and Registers & SIMD");

        // Toggling a panel and clicking Reset Defaults must restore Debug canonical defaults.
        liveWatchBtn->click();
        QVERIFY(!liveWatchBtn->isChecked());
        resetProfilesBtn->click();
        QApplication::processEvents();
        QVERIFY2(liveWatchBtn->isChecked(), "Reset Defaults must restore selected Debug profile defaults");

        // Switching to Binary must uncheck Variables/Watch and keep Disassembly/Registers checked.
        const int binIdx = profileCombo->findData(QStringLiteral("binary"));
        QVERIFY(binIdx >= 0);
        profileCombo->setCurrentIndex(binIdx);
        QApplication::processEvents();
        QVERIFY2(liveDisBtn->isChecked() && liveRegBtn->isChecked() && !liveVarsBtn->isChecked() && !liveWatchBtn->isChecked(),
                 "Binary profile must check Disassembly/Registers and uncheck Variables/Watch");

        // Apply on Source profile restores Project / Files in MainWindow cleanly.
        const int srcIdx = profileCombo->findData(QStringLiteral("source"));
        QVERIFY(srcIdx >= 0);
        profileCombo->setCurrentIndex(srcIdx);
        QApplication::processEvents();
        page->applySettings();
        QApplication::processEvents();
        QVERIFY2(!projDock->isHidden(), "Applying Source profile must restore Project / Files dock");

        // Clicking footer 'Show Active Session Panels' and 'Reset Default Layout' must immediately update grid buttons.
        auto* liveShowActive = liveGrid->footerButtonForActionName(QStringLiteral("actionShowActiveSessionPanels"));
        auto* liveResetBtn = liveGrid->footerButtonForActionName(QStringLiteral("actionDocksResetDefaultLayout"));
        QVERIFY(liveShowActive && liveResetBtn);
        liveShowActive->click();
        QApplication::processEvents();
        QVERIFY2(liveVarsBtn->isChecked() && liveCsBtn->isChecked() && liveBuildBtn->isChecked(),
                 "Show Active Session Panels must immediately update grid buttons");
        liveResetBtn->click();
        QApplication::processEvents();
        QVERIFY2(liveProjBtn->isChecked() && !liveVarsBtn->isChecked() && !liveCsBtn->isChecked(),
                 "Reset Default Layout in SOURCE mode must immediately update grid buttons");
    }

    mw.setEditorViewMode(MainWindow::EditorViewMode::SourceOnly);
    QApplication::processEvents();
    prefs.docksPanelsPage()->syncFromMainWindow();
    QVERIFY(!varsBtn->isChecked() && !csBtn->isChecked() && !disBtn->isChecked());

    // Unchecking OpenMP Inspector hides both its tab and its bottom-left rail icon button;
    // re-checking restores both.
    auto* bottomContainer = mw.findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    QVERIFY(bottomContainer != nullptr && !bottomContainer->isHidden());
    QVERIFY(ompBtn->isChecked() && !threadRailBtn->isHidden());
    ompBtn->click();
    prefs.docksPanelsPage()->applySettings();
    QApplication::processEvents();
    QVERIFY2(!ompBtn->isChecked() && !ompBtn->font().bold(), "OpenMP Inspector must be unchecked after toggle off");
    QVERIFY2(threadRailBtn->isHidden(), "Threading rail icon must hide when OpenMP Inspector is unchecked");
    QVERIFY2(!bottomContainer->isHidden(), "Bottom workspace must stay visible while other categories remain enabled");

    ompBtn->click();
    prefs.docksPanelsPage()->applySettings();
    QApplication::processEvents();
    QVERIFY2(!threadRailBtn->isHidden(), "Re-checking OpenMP Inspector must restore Threading rail icon");
    QVERIFY2(ompBtn->isChecked() && ompBtn->font().bold(), "Re-checking OpenMP Inspector must check & bold button");

    // Unchecking MPI Diagnostics hides MPI rail icon; re-checking restores it.
    QVERIFY(mpiBtn->isChecked() && !mpiRailBtn->isHidden());
    mpiBtn->click();
    prefs.docksPanelsPage()->applySettings();
    QApplication::processEvents();
    QVERIFY2(!mpiBtn->isChecked(), "MPI Diagnostics must be unchecked after toggle off");
    QVERIFY2(mpiRailBtn->isHidden(), "MPI rail icon must hide when MPI Diagnostics is unchecked");
    mpiBtn->click();
    prefs.docksPanelsPage()->applySettings();
    QApplication::processEvents();
    QVERIFY2(!mpiRailBtn->isHidden(), "Re-checking MPI Diagnostics must restore MPI rail icon");
    QVERIFY(mpiBtn->isChecked());

    // Verify per-tab bottom panel toggle: turning Terminal off hides Terminal rail icon while keeping
    // bottom workspace visible, and hiding the last remaining bottom tab hides the bottom workspace.
    termBtn->click();
    prefs.docksPanelsPage()->applySettings();
    QApplication::processEvents();
    QVERIFY2(!termBtn->isChecked() && !termBtn->font().bold(), "Terminal tab must be hidden after toggle off");
    QVERIFY2(termRailBtn->isHidden(), "Terminal rail icon must hide when Terminal is unchecked");
    QVERIFY2(!bottomContainer->isHidden(),
             "Bottom workspace must stay visible when Build Output / other tabs remain open");

    // Hide all remaining bottom tabs -> bottom workspace container must hide.
    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(bottomTabs != nullptr);
    const QStringList allBottomObjNames = {
        QStringLiteral("BuildDiagnosticsDock"), QStringLiteral("CodeDiagnosticsDock"),
        QStringLiteral("ProgramOutputDock"),
        QStringLiteral("FindInFilesDock"),      QStringLiteral("GdbConsoleWidget"),
        QStringLiteral("MemViewDock"),          QStringLiteral("ExpressionEvaluatorDock"),
        QStringLiteral("MpiDiagnosticsWidget"), QStringLiteral("OpenMpInspectorWidget"),
        QStringLiteral("CaliperReportWidget"),  QStringLiteral("HpcConsoleDock"),
        QStringLiteral("TerminalDock"),         QStringLiteral("ReferenceManualWidget")};
    for (const QString& obj : allBottomObjNames) {
        mw.setBottomTabVisibleByName(obj, QString(), false);
    }
    QApplication::processEvents();
    QVERIFY2(bottomContainer->isHidden(), "Hiding the last remaining bottom tab must hide bottom workspace");

    // Toggling Terminal back on restores bottom workspace, Terminal rail icon, and Terminal tab.
    prefs.docksPanelsPage()->syncFromMainWindow();
    termBtn->click();
    prefs.docksPanelsPage()->applySettings();
    QApplication::processEvents();
    QVERIFY2(!bottomContainer->isHidden(), "Toggling Terminal back on must restore bottom workspace");
    QVERIFY2(!termRailBtn->isHidden(), "Toggling Terminal back on must restore Terminal rail icon");
    QVERIFY(termBtn->isChecked() && termBtn->font().bold());

    // Re-checking OpenMP Inspector in Preferences -> Docks & Panels restores Threading rail icon and activates it.
    ompBtn->click();
    prefs.docksPanelsPage()->applySettings();
    QApplication::processEvents();
    prefs.docksPanelsPage()->syncFromMainWindow();
    QVERIFY(!threadRailBtn->isHidden());
    QVERIFY(threadRailBtn->isChecked());
    QVERIFY(ompBtn->isChecked() && ompBtn->font().bold());

    OpenMpInspectorWidget* ompUi = mw.openMpInspectorWidget();
    QVERIFY(ompUi != nullptr);
    QVERIFY(bottomTabs->currentWidget() == ompUi);
    QTabWidget* tabs = ompUi->tabWidget();
    QVERIFY(tabs != nullptr);
    QCOMPARE(tabs->count(), 4);
    QVERIFY(tabs->tabText(0).contains(QStringLiteral("Teams")));
    QVERIFY(tabs->tabText(1).contains(QStringLiteral("Tasks")));
    QVERIFY(tabs->tabText(2).contains(QStringLiteral("ICV")));
    QVERIFY(tabs->tabText(3).contains(QStringLiteral("CPU")));

    const QByteArray mockJson = QByteArrayLiteral(R"JSON({
      "ompd_available": true,
      "regions": [{
        "region_id": 1, "name": "stencil_loop", "location": "stencil.cpp:42",
        "teams": [{
          "team_id": 7, "nesting_level": 1, "num_threads": 2,
          "threads": [
            {"omp_thread_num": 0, "debugger_thread_id": 1, "os_tid": 4001, "barrier_state": "none", "file": "stencil.cpp", "line": 48},
            {"omp_thread_num": 1, "debugger_thread_id": 2, "os_tid": 4002, "barrier_state": "explicit", "file": "stencil.cpp", "line": 55}
          ]
        }]
      }],
      "tasks": [
        {"task_id": 10, "omp_thread_num": 0, "team_id": 7, "state": "executing", "label": "produce_halo", "tied": true,
         "depends": [{"kind": "out", "address": "0x70010000", "expr": "halo[0]"}]},
        {"task_id": 11, "parent_task_id": 10, "omp_thread_num": 1, "team_id": 7, "state": "queued", "label": "consume_halo", "untied": true,
         "depends": [{"kind": "in", "address": "0x70010000", "expr": "halo[0]", "satisfied": false}]}
      ]
    })JSON");
    ompUi->displaySnapshot(OmpdInspector::parseStructuredOmpdJson(mockJson, true));

    OmpLockRecord lkA;
    lkA.lockId = QStringLiteral("0x100"); lkA.displayName = QStringLiteral("omp_lock_t lockA");
    lkA.kind = OmpLockKind::Lock; lkA.ownerThreadId = 1; lkA.waitingThreadIds = {2};
    OmpLockRecord lkB;
    lkB.lockId = QStringLiteral("0x200"); lkB.displayName = QStringLiteral("omp_lock_t lockB");
    lkB.kind = OmpLockKind::Lock; lkB.ownerThreadId = 2; lkB.waitingThreadIds = {1};
    ompUi->setOpenMpLocks({lkA, lkB});

    NumaTopology topo;
    topo.nodeCount = 2;
    topo.totalLogicalCpus = 4;
    topo.cpuToNode = {{0, 0}, {1, 0}, {2, 1}, {3, 1}};
    topo.onlineCpus = {0, 1, 2, 3};
    ThreadAffinityInfo a0; a0.debuggerThreadId = 1; a0.osTid = 4001; a0.ompThreadNum = 0; a0.activeCpu = 0; a0.allowedCpus = {0};
    ThreadAffinityInfo a1; a1.debuggerThreadId = 2; a1.osTid = 4002; a1.ompThreadNum = 1; a1.activeCpu = 0; a1.allowedCpus = {0, 1, 2, 3};
    ompUi->setAffinityReport(ThreadAffinityProbe::analyzeAffinity({a0, a1}, topo));
    if (auto* mainVertSplitter = mw.findChild<QSplitter*>(QStringLiteral("MainVerticalSplitter"));
        mainVertSplitter && mainVertSplitter->count() >= 2) {
        mainVertSplitter->setSizes({480, 360});
    }
    QApplication::processEvents();

    // Verify alert banner renders with wordWrap and zero vertical clipping.
    QVERIFY(ompUi->deadlockBannerFrame() != nullptr);
    QVERIFY(ompUi->deadlockBannerFrame()->isVisible());
    QVERIFY(ompUi->deadlockBannerLabel() != nullptr);
    QVERIFY(ompUi->deadlockBannerLabel()->wordWrap());
    const QFontMetrics uiFm(gridlock::core::ThemeManager::uiFont());
    QVERIFY2(ompUi->deadlockBannerLabel()->height() >= uiFm.height() + 10,
             qPrintable(QStringLiteral("Deadlock banner clipped: height=%1, fontH=%2")
                            .arg(ompUi->deadlockBannerLabel()->height())
                            .arg(uiFm.height())));

    // Switch across all 4 tabs and verify DAG node height + CPU/NUMA table rows.
    for (int i = 0; i < 4; ++i) {
        tabs->setCurrentIndex(i);
        QApplication::processEvents();
        QCOMPARE(tabs->currentIndex(), i);
    }

    tabs->setCurrentIndex(1);  // Tasks & DAG
    QApplication::processEvents();
    QVERIFY(ompUi->taskWidget() != nullptr);
    auto* graphView = ompUi->taskWidget()->graphView();
    QVERIFY(graphView != nullptr);
    graphView->refreshLayout();
    QCOMPARE(graphView->renderedNodeCount(), 2);
    QFont smallCodeF = gridlock::core::ThemeManager::codeFont();
    smallCodeF.setPointSizeF((std::max)(7.5, smallCodeF.pointSizeF() - 1.0));
    const QFontMetrics smallCodeFm(smallCodeF);
    QVERIFY2(graphView->minRenderedNodeHeight() >= static_cast<double>(smallCodeFm.height() * 2 + 12),
             qPrintable(QStringLiteral("DAG node height clipped: nodeH=%1, 2*fontH=%2")
                            .arg(graphView->minRenderedNodeHeight())
                            .arg(smallCodeFm.height() * 2)));

    tabs->setCurrentIndex(3);  // CPU & NUMA
    QApplication::processEvents();
    QVERIFY(ompUi->affinityTableWidget() != nullptr);
    QCOMPARE(ompUi->affinityTableWidget()->rowCount(), 2);
    QCOMPARE(ompUi->affinityTableWidget()->columnCount(), 6);
    QVERIFY(ompUi->affinitySummaryLabel()->text().contains(QStringLiteral("oversubscribed")));

    // Toggling OpenMP Inspector off hides only its tab & rail icon while keeping the bottom workspace visible
    // (since Terminal is still open); toggling Memory View / MPI Diagnostics reveals and checks each cleanly.
    QToolButton* memBtn = gridWidget->buttonForActionName(QStringLiteral("actionPanelToggleMemoryView"));
    QVERIFY(memBtn != nullptr);
    QVERIFY(!bottomContainer->isHidden());

    ompBtn->click();
    prefs.docksPanelsPage()->applySettings();
    QApplication::processEvents();
    QVERIFY(!ompBtn->isChecked() && !ompBtn->font().bold());
    QVERIFY(threadRailBtn->isHidden());
    QVERIFY(!bottomContainer->isHidden());

    if (!memBtn->isChecked()) {
        memBtn->click();
        prefs.docksPanelsPage()->applySettings();
    }
    QApplication::processEvents();
    QVERIFY(!bottomContainer->isHidden());
    QVERIFY(memBtn->isChecked() && memBtn->font().bold());
    QVERIFY(!ompBtn->isChecked());

    if (!mpiBtn->isChecked()) {
        mpiBtn->click();
        prefs.docksPanelsPage()->applySettings();
    }
    QApplication::processEvents();
    QVERIFY(mpiBtn->isChecked() && mpiBtn->font().bold());
    if (auto* mpiTable = mw.findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"))) {
        const QFontMetrics tblFm(mpiTable->font());
        QVERIFY2(mpiTable->columnWidth(1) >= tblFm.horizontalAdvance(QStringLiteral("DEADLOCK")) + 12,
                 "MPI Rank Wait STATE column must not truncate DEADLOCK");
        QVERIFY2(mpiTable->columnWidth(4) >= tblFm.horizontalAdvance(QStringLiteral("MPI_COMM_WORLD")) + 12,
                 "MPI Rank Wait COMMUNICATOR column must not truncate MPI_COMM_WORLD");
    }

    // Toggling a dock item reveals/checks and hides/unchecks cleanly.
    rackBtn->click();
    QApplication::processEvents();
    QVERIFY(rackBtn->isChecked() && rackBtn->font().bold());
    rackBtn->click();
    QApplication::processEvents();
    QVERIFY(!rackBtn->isChecked() && !rackBtn->font().bold());

    // Restore clean default layout for subsequent shared-window tests.
    prefs.close();
    mw.resetDefaultWindowLayout();
    QApplication::processEvents();
}

void TestMainWindowUI::testStartupBreakpointRestoreNoWriteStormAndThemeQssCache() {
    using namespace gridlock::core;
    using namespace gridlock::core::execution;
    using namespace gridlock::core::managers;
    using namespace gridlock::ui;

    // --- Part A: Breakpoint & EventPoint restore must perform ZERO writes to workspace.toml ---
    QTemporaryDir wsTmp;
    QVERIFY(wsTmp.isValid());
    const QString wsRoot = wsTmp.path();
    QVERIFY(QDir(wsRoot).mkpath(QStringLiteral(".gridlock")));
    const QString srcPath = QDir(wsRoot).filePath(QStringLiteral("demo.cpp"));
    {
        QFile sf(srcPath);
        QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
        sf.write("int main() {\n  int a = 1;\n  int b = 2;\n  int c = a + b;\n  return c;\n}\n");
    }

    const QString wsTomlPath = QDir(wsRoot).filePath(QStringLiteral(".gridlock/workspace.toml"));
    {
        QFile wf(wsTomlPath);
        QVERIFY(wf.open(QIODevice::WriteOnly | QIODevice::Text));
        const QString escapedSrc = QString(srcPath).replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        const QString tomlBody = QStringLiteral(
            "[appearance]\n"
            "theme_id = 'gridlock_slate'\n\n"
            "[[breakpoint_configs.'']]\n"
            "cond = 'a > 0'\n"
            "enabled = true\n"
            "file = '%1'\n"
            "ignore = 0\n"
            "line = 2\n"
            "log = ''\n"
            "rank = -1\n\n"
            "[[breakpoint_configs.'']]\n"
            "cond = ''\n"
            "enabled = false\n"
            "file = '%1'\n"
            "ignore = 2\n"
            "line = 4\n"
            "log = ''\n"
            "rank = -1\n\n"
            "[[breakpoint_configs.'']]\n"
            "cond = ''\n"
            "enabled = true\n"
            "file = ''\n"
            "ignore = 0\n"
            "line = 0\n"
            "log = ''\n"
            "pending = true\n"
            "rank = -1\n"
            "symbol = 'MPI_Barrier'\n\n"
            "[breakpoints.'']\n"
            "'%1' = [ 2, 4 ]\n\n"
            "[event_points]\n"
            "'' = '{\"event_points\":[],\"schema_version\":1}'\n").arg(escapedSrc);
        wf.write(tomlBody.toUtf8());
    }

    // Backdate workspace.toml mtime by 60 seconds so any stray QSaveFile::commit() is immediately detectable.
    const QDateTime pastTime = QDateTime::currentDateTimeUtc().addSecs(-60);
    {
        QFile wf(wsTomlPath);
        QVERIFY(wf.open(QIODevice::ReadWrite));
        QVERIFY(wf.setFileTime(pastTime, QFileDevice::FileModificationTime));
    }
    const qint64 mtimeBeforeRestore = QFileInfo(wsTomlPath).lastModified().toMSecsSinceEpoch();

    EventPointRegistry::instance().clear();
    MainWindow& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
    auto& cfg = ConfigManager::instance();
    const QString prevWs = cfg.workspacePath();
    auto restoreWsGuard = qScopeGuard([&cfg, prevWs]() {
        cfg.setWorkspace(prevWs);
        EventPointRegistry::instance().clear();
    });

    cfg.setWorkspace(wsRoot);
    mw.loadSourceFile(srcPath);
    mw.loadBreakpointMetadataFromConfig();
    QApplication::processEvents();

    // Verify all breakpoints restored into SourceCodeView, BreakpointManager, and EventPointRegistry.
    SourceCodeView* sv = mw.sourceCodeView();
    QVERIFY(sv != nullptr);
    QVERIFY(sv->hasBreakpoint(2));
    QVERIFY(sv->hasBreakpoint(4));
    QVERIFY(!sv->isBreakpointEnabledForLine(4));
    QCOMPARE(sv->breakpointCondition(2), QStringLiteral("a > 0"));
    QCOMPARE(BreakpointManager::instance().symbolicBreakpoints().size(), 1);
    QCOMPARE(BreakpointManager::instance().symbolicBreakpoints().first().symbol, QStringLiteral("MPI_Barrier"));
    QVERIFY(EventPointRegistry::instance().allEventPoints().size() >= 3);

    // Zero writes to workspace.toml during startup/restore!
    const qint64 mtimeAfterRestore = QFileInfo(wsTomlPath).lastModified().toMSecsSinceEpoch();
    QCOMPARE(mtimeAfterRestore, mtimeBeforeRestore);

    // Subsequent user toggle MUST still persist to workspace.toml.
    sv->toggleBreakpoint(3);
    QApplication::processEvents();
    QVERIFY(sv->hasBreakpoint(3));
    const qint64 mtimeAfterUserToggle = QFileInfo(wsTomlPath).lastModified().toMSecsSinceEpoch();
    QVERIFY2(mtimeAfterUserToggle > mtimeBeforeRestore,
             "User breakpoint toggle after restore must persist to workspace.toml");

    // --- Part B: ThemeManager warm QSS disk cache hit on second initialize() / setTheme() ---
    QTemporaryDir cfgTmp;
    QVERIFY(cfgTmp.isValid());
    const QByteArray prevTestCfgEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    auto restoreCfgGuard = qScopeGuard([prevTestCfgEnv]() {
        if (prevTestCfgEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
        else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestCfgEnv);
        ThemeManager::instance().clearInMemoryStyleCache();
    });

    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
    auto& tm = ThemeManager::instance();
    tm.clearInMemoryStyleCache();
    tm.setTheme(QStringLiteral("gridlock_slate"), ThemePolarity::Dark, ThemeManager::ThemePersistence::Transient);
    QVERIFY(!tm.lastThemeLoadedFromDiskCache());

    const QString qssCachePath = cfgTmp.path() + QStringLiteral("/acss/gridlock_slate-") + Version::string() + QStringLiteral(".qss");
    QVERIFY(QFileInfo::exists(qssCachePath));
    QVERIFY(QFileInfo::exists(cfgTmp.path() + QStringLiteral("/acss/qt_material/primary/close.svg")));

    {
        QFile qf(qssCachePath);
        QVERIFY(qf.open(QIODevice::ReadWrite));
        QVERIFY(qf.setFileTime(pastTime, QFileDevice::FileModificationTime));
    }
    const qint64 qssMtimeBefore = QFileInfo(qssCachePath).lastModified().toMSecsSinceEpoch();

    // Simulate warm restart: clear in-memory QSS cache and re-apply theme.
    tm.clearInMemoryStyleCache();
    tm.setTheme(QStringLiteral("gridlock_slate"), ThemePolarity::Dark, ThemeManager::ThemePersistence::Transient);
    QVERIFY2(tm.lastThemeLoadedFromDiskCache(),
             "Second warm ThemeManager::setTheme() must hit the on-disk QSS cache");
    QVERIFY(tm.lastThemeLoadedFromCache());
    QCOMPARE(QFileInfo(qssCachePath).lastModified().toMSecsSinceEpoch(), qssMtimeBefore);
}
