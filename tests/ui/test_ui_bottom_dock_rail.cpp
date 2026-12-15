/**
 * @file test_ui_bottom_dock_rail.cpp
 * @brief Focused behavioral tests verifying separation of the bottom dock vertical rail's
 *        Build & Code category (`Build`, `Code Diagnostics`, `Find in Files`, `Program Output`)
 *        from the Debugger category (`GDB Console`, `Memory View`, `Evaluator`).
 */

#include <QtTest/QtTest>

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
};

QTEST_MAIN(TestUiBottomDockRail)
#include "test_ui_bottom_dock_rail.moc"
