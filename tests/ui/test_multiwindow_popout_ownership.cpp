/**
 * @file test_multiwindow_popout_ownership.cpp
 * @brief Regression tests verifying strict originating MainWindow ownership for floating docks
 *        and detachable popouts across multiple simultaneously open MainWindow instances.
 */

#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QPointer>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/widgets/DetachablePaneHost.hpp"
#include "ScopedEnvGuard.hpp"

namespace {

bool makeDir(const QString& path) {
  return QDir().mkpath(path);
}

}  // namespace

class TestMultiWindowPopoutOwnership : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
  }

  void testForeignDockAdoptionRejectedAndRedocksToOriginatingOwner() {
    QTemporaryDir cfgDir;
    QTemporaryDir rootDir;
    QVERIFY(cfgDir.isValid() && rootDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    const QString projADir = rootDir.filePath(QStringLiteral("proj_a"));
    const QString projBDir = rootDir.filePath(QStringLiteral("proj_b"));
    QVERIFY(makeDir(projADir));
    QVERIFY(makeDir(projBDir));

    gridlock::ui::MainWindow winA;
    gridlock::ui::MainWindow winB;
    winA.switchWorkspaceDirectory(projADir);
    winB.switchWorkspaceDirectory(projBDir);
    winA.show();
    winB.show();
    QApplication::processEvents();

    auto* dockA = winA.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
    auto* dockB = winB.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"));
    QVERIFY(dockA != nullptr);
    QVERIFY(dockB != nullptr);
    QVERIFY(dockA != dockB);

    const Qt::DockWidgetArea origAreaA = winA.dockWidgetArea(dockA);
    QVERIFY(origAreaA != Qt::NoDockWidgetArea);
    const Qt::DockWidgetArea origAreaB = winB.dockWidgetArea(dockB);
    QVERIFY(origAreaB != Qt::NoDockWidgetArea);

    // 1. Float dockA belonging to Window A.
    dockA->setFloating(true);
    QApplication::processEvents();
    QVERIFY(dockA->isFloating());
    QVERIFY2(dockA->windowTitle().contains(QStringLiteral("[proj_a]")),
             qPrintable(QStringLiteral("Expected [proj_a] ownership tag on floating dock title, got: ") +
                        dockA->windowTitle()));

    // 2. Attempt to adopt/dock dockA into Window B (simulates drag-drop / ChildAdded reparenting).
    winB.addDockWidget(Qt::LeftDockWidgetArea, dockA);
    QApplication::processEvents();
    QTest::qWait(30);
    QApplication::processEvents();

    // Window B must reject adoption: dockA must NOT be docked in B and must remain owned by A.
    QCOMPARE(winB.dockWidgetArea(dockA), Qt::NoDockWidgetArea);
    QCOMPARE(dockA->parentWidget(), static_cast<QWidget*>(&winA));
    QVERIFY(dockA->isFloating());
    QCOMPARE(winB.dockWidgetArea(dockB), origAreaB);
    QVERIFY(winB.statusBar() != nullptr);
    QVERIFY2(winB.statusBar()->currentMessage().contains(QStringLiteral("proj_a")),
             qPrintable(QStringLiteral("Expected status bar ownership notice on Window B, got: ") +
                        winB.statusBar()->currentMessage()));

    // 3. Programmatic redock (setFloating(false)) must return dockA to Window A in its remembered area.
    dockA->setFloating(false);
    QApplication::processEvents();
    QCOMPARE(winA.dockWidgetArea(dockA), origAreaA);
    QCOMPARE(winB.dockWidgetArea(dockA), Qt::NoDockWidgetArea);
    QVERIFY(!dockA->windowTitle().contains(QStringLiteral("[proj_a]")));

    // 4. Custom MainWindow::toggleDockFloating / redockWidget must also tag and refuse foreign docks.
    winA.toggleDockFloating(dockA);
    QApplication::processEvents();
    QVERIFY(winA.isDockFloating(dockA));
    QVERIFY2(dockA->windowTitle().contains(QStringLiteral("[proj_a]")),
             qPrintable(QStringLiteral("Expected [proj_a] tag after toggleDockFloating, got: ") +
                        dockA->windowTitle()));
    // Window B attempting redockWidget(dockA) must be a no-op.
    winB.redockWidget(dockA);
    QApplication::processEvents();
    QCOMPARE(winB.dockWidgetArea(dockA), Qt::NoDockWidgetArea);
    QCOMPARE(dockA->parentWidget(), static_cast<QWidget*>(&winA));

    winA.redockWidget(dockA);
    QApplication::processEvents();
    QVERIFY(!winA.isDockFloating(dockA));
    QCOMPARE(winA.dockWidgetArea(dockA), origAreaA);
    QVERIFY(!dockA->windowTitle().contains(QStringLiteral("[proj_a]")));

    winA.close();
    winB.close();
  }

  void testFloatingTitleTagUpdatesAndTeardownIsIsolated() {
    QTemporaryDir cfgDir;
    QTemporaryDir rootDir;
    QVERIFY(cfgDir.isValid() && rootDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(cfgDir.path());

    const QString projADir = rootDir.filePath(QStringLiteral("alpha_sim"));
    const QString projBDir = rootDir.filePath(QStringLiteral("beta_solver"));
    QVERIFY(makeDir(projADir));
    QVERIFY(makeDir(projBDir));

    auto winA = std::make_unique<gridlock::ui::MainWindow>();
    auto winB = std::make_unique<gridlock::ui::MainWindow>();
    winA->switchWorkspaceDirectory(projADir);
    winB->switchWorkspaceDirectory(projBDir);
    winA->show();
    winB->show();
    QApplication::processEvents();

    QPointer<QDockWidget> dockA = winA->findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    QPointer<QDockWidget> dockB = winB->findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    QVERIFY(dockA && dockB);

    dockA->setFloating(true);
    dockA->show();
    dockB->setFloating(true);
    dockB->show();
    QApplication::processEvents();
    QVERIFY(dockA->isVisible());
    QVERIFY(dockB->isVisible());

    QVERIFY2(dockA->windowTitle().contains(QStringLiteral("[alpha_sim]")),
             qPrintable(dockA->windowTitle()));
    QVERIFY2(dockB->windowTitle().contains(QStringLiteral("[beta_solver]")),
             qPrintable(dockB->windowTitle()));

    // Pop out MemView via DetachablePaneHost on Window A and verify its standalone floating window is tagged.
    QPointer<QWidget> memFloatA;
    if (auto* memA = winA->memView()) {
      memA->setPoppedOut(true);
      QApplication::processEvents();
      if (auto* hostA = memA->detachablePaneHost()) {
        memFloatA = hostA->floatingHostWidget();
        if (memFloatA) {
          QVERIFY2(memFloatA->windowTitle().contains(QStringLiteral("[alpha_sim]")),
                   qPrintable(memFloatA->windowTitle()));
        }
      }
    }

    // Closing Window A closes A's floating popouts cleanly without disturbing Window B's floating dock.
    winA->close();
    QApplication::processEvents();
    QVERIFY(!dockA->isVisible());
    if (memFloatA) QVERIFY(!memFloatA->isVisible());
    winA.reset();
    QApplication::processEvents();
    QVERIFY(dockA.isNull());

    // Only Window B remains open -> B's floating dock stays open and drops the multi-window tag cleanly!
    QVERIFY(!dockB.isNull());
    QVERIFY(dockB->isVisible());
    QVERIFY(dockB->isFloating());
    QVERIFY2(!dockB->windowTitle().contains(QStringLiteral("[beta_solver]")),
             qPrintable(QStringLiteral("Single remaining window should strip multi-window tag, got: ") +
                        dockB->windowTitle()));

    // Window B can still redock its own floating dock cleanly.
    dockB->setFloating(false);
    QApplication::processEvents();
    QVERIFY(winB->dockWidgetArea(dockB) != Qt::NoDockWidgetArea);

    winB->close();
    winB.reset();
  }
};

QTEST_MAIN(TestMultiWindowPopoutOwnership)
#include "test_multiwindow_popout_ownership.moc"
