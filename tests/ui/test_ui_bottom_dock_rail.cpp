/**
 * @file test_ui_bottom_dock_rail.cpp
 * @brief Focused behavioral tests verifying separation of the bottom dock vertical rail's
 *        Build & Code category (`Build`, `Code Diagnostics`, `Find in Files`, `Program Output`)
 *        from the Debugger category (`GDB Console`, `Memory View`, `Evaluator`).
 */

#include <QtTest/QtTest>

#include <QAction>
#include <QApplication>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>

#include "core/managers/ConfigManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/widgets/DetachablePaneHost.hpp"

using gridlock::ui::MainWindow;

class TestUiBottomDockRail : public QObject {
  Q_OBJECT

 private:
  static QStringList visibleTabTitles(QTabWidget* tabs) {
    QStringList out;
    if (!tabs) return out;
    for (int i = 0; i < tabs->count(); ++i) {
      if (tabs->isTabVisible(i)) out.append(tabs->tabText(i));
    }
    return out;
  }

 private slots:
  void bottomRailSeparatesBuildAndDebugCategories() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    auto* buildBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Build"));
    auto* debugBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Debug"));
    auto* tabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(buildBtn != nullptr);
    QVERIFY(debugBtn != nullptr);
    QVERIFY(tabs != nullptr);
    QVERIFY(!buildBtn->icon().isNull());
    QVERIFY(!debugBtn->icon().isNull());

    const QStringList groups = mw.bottomToolGroups();
    QVERIFY(groups.indexOf(QStringLiteral("Build")) >= 0);
    QVERIFY(groups.indexOf(QStringLiteral("Debug")) > groups.indexOf(QStringLiteral("Build")));

    // Build & Code rail shows Build, Code Diagnostics, Find in Files, and Program Output only.
    mw.selectBottomToolGroup(QStringLiteral("Build"));
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Build"));
    QVERIFY(buildBtn->isChecked());
    QVERIFY(!debugBtn->isChecked());

    const QStringList buildTabs = visibleTabTitles(tabs);
    QCOMPARE(buildTabs.size(), 4);
    QVERIFY(buildTabs[0].startsWith(QStringLiteral("Build")));
    QVERIFY(buildTabs[1].startsWith(QStringLiteral("Code Diagnostics")));
    QCOMPARE(buildTabs[2], QStringLiteral("Find in Files"));
    QCOMPARE(buildTabs[3], QStringLiteral("Program Output"));

    // Debugger rail shows GDB Console, Memory View, and Evaluator only.
    mw.selectBottomToolGroup(QStringLiteral("Debug"));
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Debug"));
    QVERIFY(debugBtn->isChecked());
    QVERIFY(!buildBtn->isChecked());

    const QStringList debugTabs = visibleTabTitles(tabs);
    QCOMPARE(debugTabs, (QStringList{QStringLiteral("GDB Console"), QStringLiteral("Memory View"),
                                     QStringLiteral("Evaluator")}));
  }

  void programmaticTriggersActivateBuildRailAndTargetTab() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    auto* buildBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Build"));
    auto* tabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    auto* bottomContainer = mw.findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    auto* diagPill = mw.findChild<QToolButton*>(QStringLiteral("statusCodeDiagnosticsPill"));
    QVERIFY(buildBtn && tabs && bottomContainer && diagPill);

    // Switch to Debug rail and collapse the bottom dock, then click the status-bar Diagnostics pill.
    mw.selectBottomToolGroup(QStringLiteral("Debug"));
    bottomContainer->hide();
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Debug"));
    QVERIFY(bottomContainer->isHidden());

    diagPill->click();
    QApplication::processEvents();
    QVERIFY(!bottomContainer->isHidden());
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Build"));
    QVERIFY(buildBtn->isChecked());
    QVERIFY(tabs->currentWidget() != nullptr);
    QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("CodeDiagnosticsDock"));

    // Switch back to Debug rail, then trigger Find in Files (Ctrl+Shift+F).
    mw.selectBottomToolGroup(QStringLiteral("Debug"));
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Debug"));

    mw.openFindInFilesDock(false);
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Build"));
    QVERIFY(buildBtn->isChecked());
    QVERIFY(tabs->currentWidget() != nullptr);
    QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("FindInFilesDock"));
  }

  void gitDockHasDedicatedRailButtonSeparateFromReferenceArea() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    mw.setWorkspacePerspective(MainWindow::WorkspacePerspective::Source);
    QApplication::processEvents();
    QCOMPARE(mw.workspacePerspectiveKind(), MainWindow::WorkspacePerspective::Source);

    auto* gitBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Git"));
    auto* docsBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Docs"));
    auto* tabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(gitBtn != nullptr);
    QVERIFY(docsBtn != nullptr);
    QVERIFY(gitBtn != docsBtn);
    QVERIFY(tabs != nullptr);
    QVERIFY(!gitBtn->isHidden());
    QVERIFY(!docsBtn->isHidden());
    QVERIFY(!gitBtn->icon().isNull());
    QCOMPARE(gitBtn->accessibleName(), QStringLiteral("Git"));

    // Clicking the Git rail button shows only Git and highlights only Git (not Docs), keeping Source perspective.
    gitBtn->click();
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Git"));
    QVERIFY(gitBtn->isChecked());
    QVERIFY(!docsBtn->isChecked());
    QCOMPARE(mw.workspacePerspectiveKind(), MainWindow::WorkspacePerspective::Source);
    QCOMPARE(visibleTabTitles(tabs), (QStringList{QStringLiteral("Git")}));
    QVERIFY(tabs->currentWidget() != nullptr);
    QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("GitDockWidget"));

    // Clicking the Docs rail button shows Package Manager / Reference Manual only (never Git).
    docsBtn->click();
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Docs"));
    QVERIFY(docsBtn->isChecked());
    QVERIFY(!gitBtn->isChecked());
    QCOMPARE(mw.workspacePerspectiveKind(), MainWindow::WorkspacePerspective::Source);
    const QStringList docsTabs = visibleTabTitles(tabs);
    QVERIFY(docsTabs.contains(QStringLiteral("Package Manager")));
    QVERIFY(docsTabs.contains(QStringLiteral("Reference Manual")));
    QVERIFY(!docsTabs.contains(QStringLiteral("Git")));

    // Triggering VCS -> Open Git Dock activates the standalone Git rail button and keeps Source perspective.
    auto* vcsOpenGitAct = mw.findChild<QAction*>(QStringLiteral("actionVcsOpenGitDock"));
    QVERIFY(vcsOpenGitAct != nullptr);
    vcsOpenGitAct->trigger();
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Git"));
    QVERIFY(gitBtn->isChecked());
    QVERIFY(!docsBtn->isChecked());
    QCOMPARE(mw.workspacePerspectiveKind(), MainWindow::WorkspacePerspective::Source);
  }

  void executionToolbarButtonsKeepAccessibleNamesWhenIconOnly() {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    auto guard = qScopeGuard([prevEnv]() {
      if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    });
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();
    QVERIFY2(!cfg.showExecutionButtonLabels(),
             "Clean default config must have show_execution_button_labels = false");

    MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    auto* stepIntoBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarStepIntoBtn"));
    QVERIFY(stepIntoBtn != nullptr);
    QVERIFY2(stepIntoBtn->text().isEmpty(),
             "toolbarStepIntoBtn must have empty visible text when show_execution_button_labels = false");
    QVERIFY2(!stepIntoBtn->accessibleName().trimmed().isEmpty(),
             "toolbarStepIntoBtn must retain a non-empty accessibleName in icon-only mode");
    QCOMPARE(stepIntoBtn->accessibleName(), QStringLiteral("Step Into"));

    const QStringList execIconButtons = {
        QStringLiteral("toolbarStepOverBtn"),
        QStringLiteral("toolbarStepIntoBtn"),
        QStringLiteral("toolbarStepOutBtn"),
        QStringLiteral("toolbarRunToCursorBtn"),
        QStringLiteral("toolbarPauseBtn"),
        QStringLiteral("toolbarPauseAllRanksBtn"),
        QStringLiteral("toolbarStopBtn"),
    };
    for (const QString& objName : execIconButtons) {
      auto* btn = mw.findChild<QToolButton*>(objName);
      QVERIFY2(btn != nullptr, qPrintable(QStringLiteral("Missing toolbar button %1").arg(objName)));
      QVERIFY2(btn->text().isEmpty(),
               qPrintable(QStringLiteral("%1 should be icon-only with empty text by default").arg(objName)));
      QVERIFY2(!btn->accessibleName().trimmed().isEmpty(),
               qPrintable(QStringLiteral("%1 must expose a non-empty accessibleName").arg(objName)));
    }
    if (auto* contBtn = mw.findChild<QToolButton*>(QStringLiteral("toolbarContinueBtn"))) {
      QVERIFY2(!contBtn->accessibleName().trimmed().isEmpty() || !contBtn->text().trimmed().isEmpty(),
               "toolbarContinueBtn must expose a non-empty accessible name or text");
    }
  }

  void inactiveBottomTabVisibilityAndToggleActionSemantics() {
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    auto guard = qScopeGuard([prevEnv]() {
      if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    });
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    auto* tabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    auto* bottomContainer = mw.findChild<QWidget*>(QStringLiteral("bottomDockContainer"));
    auto* memAct = mw.findChild<QAction*>(QStringLiteral("actionPanelToggleMemoryView"));
    auto* gdbAct = mw.findChild<QAction*>(QStringLiteral("actionPanelToggleGdbConsole"));
    auto* gitAct = mw.findChild<QAction*>(QStringLiteral("actionPanelToggleGit"));
    QVERIFY(tabs && bottomContainer && memAct && gdbAct && gitAct);

    // 1. Bottom dock open on Git group: Memory View (Debug group) is NOT currently shown.
    mw.selectBottomToolGroup(QStringLiteral("Git"));
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Git"));
    QVERIFY(!bottomContainer->isHidden());
    QVERIFY2(!mw.isBottomTabCurrentlyShown(QStringLiteral("MemViewDock")),
             "MemViewDock in inactive Debug group must report false when Git group is active");
    QVERIFY2(!memAct->isChecked(),
             "actionPanelToggleMemoryView must be unchecked when Git group is active");
    QVERIFY2(mw.isBottomTabCurrentlyShown(QStringLiteral("GitDockWidget")),
             "GitDockWidget must report true when Git group is active");
    QVERIFY2(gitAct->isChecked(),
             "actionPanelToggleGit must be checked when Git group is active");

    // 2. Triggering actionPanelToggleMemoryView (Command Palette 'View: Memory View') activates Debug + MemViewDock.
    memAct->trigger();
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Debug"));
    QVERIFY2(mw.isBottomTabCurrentlyShown(QStringLiteral("MemViewDock")),
             "Triggering actionPanelToggleMemoryView from Git must show MemViewDock instead of hiding it");
    QVERIFY(memAct->isChecked());
    QVERIFY(tabs->currentWidget() != nullptr);
    QCOMPARE(tabs->currentWidget()->objectName(), QStringLiteral("MemViewDock"));
    QVERIFY(!mw.isBottomTabCurrentlyShown(QStringLiteral("GitDockWidget")));
    QVERIFY(!gitAct->isChecked());

    // 3. Unselected sibling tab in the SAME active group (GDB Console while Memory View is selected):
    //    must report false so triggering View: GDB Console focuses it rather than hiding it.
    QVERIFY2(!mw.isBottomTabCurrentlyShown(QStringLiteral("GdbConsoleWidget")),
             "Unselected sibling tab GdbConsoleWidget in active Debug group must report false");
    QVERIFY(!gdbAct->isChecked());
    gdbAct->trigger();
    QApplication::processEvents();
    QCOMPARE(mw.activeBottomToolGroup(), QStringLiteral("Debug"));
    QVERIFY(mw.isBottomTabCurrentlyShown(QStringLiteral("GdbConsoleWidget")));
    QVERIFY(gdbAct->isChecked());
    QVERIFY(!mw.isBottomTabCurrentlyShown(QStringLiteral("MemViewDock")));
    QVERIFY(!memAct->isChecked());

    // 4. Switch back to Memory View, then trigger again while actively shown -> hides it cleanly.
    memAct->trigger();
    QApplication::processEvents();
    QVERIFY(mw.isBottomTabCurrentlyShown(QStringLiteral("MemViewDock")));
    QVERIFY(memAct->isChecked());

    memAct->trigger();
    QApplication::processEvents();
    QVERIFY2(!mw.isBottomTabCurrentlyShown(QStringLiteral("MemViewDock")),
             "Triggering actionPanelToggleMemoryView while actively shown must hide MemViewDock");
    QVERIFY(!memAct->isChecked());

    // 5. Popped-out floating bottom pane reports true even when bottom dock switches groups or hides.
    mw.selectBottomToolGroup(QStringLiteral("Git"));
    QApplication::processEvents();
    gridlock::ui::DetachablePaneHost* gitHost = nullptr;
    for (auto* h : mw.findChildren<gridlock::ui::DetachablePaneHost*>(QString(), Qt::FindDirectChildrenOnly)) {
      if (h && h->paneId() == QLatin1String("git.dock")) {
        gitHost = h;
        break;
      }
    }
    QVERIFY(gitHost != nullptr);
    QVERIFY(gitHost->popOut(false));
    QApplication::processEvents();
    mw.selectBottomToolGroup(QStringLiteral("Debug"));
    bottomContainer->hide();
    QApplication::processEvents();
    QVERIFY2(mw.isBottomTabCurrentlyShown(QStringLiteral("GitDockWidget")),
             "Floating popped-out GitDockWidget must still report true when bottom container is hidden");
    QVERIFY(gitAct->isChecked());
    QVERIFY2(!mw.isBottomTabCurrentlyShown(QStringLiteral("GdbConsoleWidget")),
             "Docked bottom tab must report false when bottom container is hidden");
    QVERIFY(gitHost->redock(false));
    QApplication::processEvents();
    QVERIFY2(!mw.isBottomTabCurrentlyShown(QStringLiteral("GitDockWidget")),
             "Redocked GitDockWidget must report false while bottom container remains hidden");
  }
};

QTEST_MAIN(TestUiBottomDockRail)
#include "test_ui_bottom_dock_rail.moc"
