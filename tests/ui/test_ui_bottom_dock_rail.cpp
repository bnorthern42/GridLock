/**
 * @file test_ui_bottom_dock_rail.cpp
 * @brief Focused behavioral tests verifying separation of the bottom dock vertical rail's
 *        Build & Code category (`Build`, `Code Diagnostics`, `Find in Files`, `Program Output`)
 *        from the Debugger category (`GDB Console`, `Memory View`, `Evaluator`).
 */

#include <QtTest/QtTest>

#include <QAction>
#include <QApplication>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>

#include "ui/mainwindow/MainWindow.hpp"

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
};

QTEST_MAIN(TestUiBottomDockRail)
#include "test_ui_bottom_dock_rail.moc"
