/**
 * @file test_lazy_view_binding_contracts.cpp
 * @brief Headless Qt regression tests for `MainWindowLazy*` view binding, pre-materialization
 *        buffering/hydration, once-flag rebind hygiene, View menu UAF safety, deterministic
 *        breakpoint ordering, hidden-tab sync, and clean teardown/reuse.
 */

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPointer>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <memory>

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/docks/BreakpointsDockWidget.hpp"
#include "ui/docks/CallStackDockWidget.hpp"
#include "ui/docks/HierarchyExplorerWidget.hpp"
#include "ui/docks/ReferencesResultsWidget.hpp"
#include "ui/docks/TerminalDockWidget.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/memory/RegisterView.hpp"
#include "ui/views/threads/OsThreadsView.hpp"
#include "ui/widgets/DetachablePaneHost.hpp"
#include "ui/widgets/OpenMpInspectorWidget.hpp"
#include "ui/widgets/console/GdbConsoleWidget.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "ui/widgets/mpi/MpiNetworkLogWidget.hpp"

class TestLazyViewBindingContracts : public QObject {
  Q_OBJECT

 private:
  QTemporaryDir m_cfgDir;

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setConfigDirectoryOverride(m_cfgDir.path());
  }

  void cleanupTestCase() {
    qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
  }

  // 1. Shared bottom-tab binding & DetachablePaneHost parity + eager startup wiring
  void testSharedBottomTabBindingAndEagerStartupWiring() {
    gridlock::ui::MainWindow mw;

    // Eager startup wiring must already be active before loadSourceFile / MemView materialization.
    QVERIFY(mw.projectExplorerWidget() != nullptr);
    QVERIFY2(mw.projectExplorerWidget()->property("crudWired").toBool(),
             "ProjectExplorerWidget CRUD signals must be wired eagerly in setupDocks()");
    QVERIFY(mw.callStackDockWidget() != nullptr);
    QVERIFY2(mw.callStackDockWidget()->property("gl_exec_wired").toBool(),
             "CallStackDockWidget forceEarlyReturnRequested must be wired eagerly in setupCallStackDock()");
    QVERIFY(!mw.isBottomTabMaterialized(QStringLiteral("MemViewDock")));
    QVERIFY(!mw.isBottomTabMaterialized(QStringLiteral("GdbConsoleWidget")));

    // Materialize MemView via ensure accessor and confirm DetachablePaneHost binds content.
    gridlock::ui::MemView* mv = mw.memView();
    QVERIFY(mv != nullptr);
    QVERIFY(mw.isBottomTabMaterialized(QStringLiteral("MemViewDock")));

    bool foundMemHost = false;
    for (auto* host : mw.findChildren<gridlock::ui::DetachablePaneHost*>()) {
      if (host && host->homeTabObjectName() == QLatin1String("MemViewDock")) {
        foundMemHost = true;
        QCOMPARE(host->contentWidget(), static_cast<QWidget*>(mv));
      }
    }
    QVERIFY2(foundMemHost, "Expected DetachablePaneHost for MemViewDock bound to materialized MemView");

    // Materialize GdbConsoleWidget via ensure accessor and confirm DetachablePaneHost binds content.
    gridlock::ui::GdbConsoleWidget* console = mw.gdbConsoleWidget();
    QVERIFY(console != nullptr);
    bool foundConsoleHost = false;
    for (auto* host : mw.findChildren<gridlock::ui::DetachablePaneHost*>()) {
      if (host && host->homeTabObjectName() == QLatin1String("GdbConsoleWidget")) {
        foundConsoleHost = true;
        QCOMPARE(host->contentWidget(), static_cast<QWidget*>(console));
      }
    }
    QVERIFY2(foundConsoleHost, "Expected DetachablePaneHost for GdbConsoleWidget bound to materialized console");
  }

  // 2. Pre-materialization console replay & lazy GDB/OpenMP/OsThreads signal wiring
  void testPreMaterializationGdbConsoleReplayAndLazySignals() {
    gridlock::ui::MainWindow mw;
    auto coord = std::make_unique<gridlock::GdbRankCoordinator>();
    mw.setCoordinator(coord.get());

    QVERIFY(!mw.isBottomTabMaterialized(QStringLiteral("GdbConsoleWidget")));

    // Emit console output/input BEFORE GdbConsoleWidget is materialized.
    emit coord->commandSentToGdb(0, QStringLiteral("-exec-continue"));
    emit coord->gdbOutputReceived(0, QStringLiteral("~\"pre_mat_gdb_marker\\n\"\n"));
    emit coord->debuggerConsoleOutput(0, QStringLiteral("pre_mat_console_marker"), false);

    // Now materialize GdbConsoleWidget and confirm replay + live forwarding.
    gridlock::ui::GdbConsoleWidget* console = mw.gdbConsoleWidget();
    QVERIFY(console != nullptr);
    auto* consoleView = console->findChild<QPlainTextEdit*>();
    QVERIFY(consoleView != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(consoleView->toPlainText().contains(QStringLiteral("pre_mat_console_marker")), 2000);
    QVERIFY2(consoleView->toPlainText().contains(QStringLiteral("pre_mat_gdb_marker")),
             qPrintable(QStringLiteral("Expected replayed gdbOutputReceived, got: %1").arg(consoleView->toPlainText())));

    // Emit a post-materialization output and confirm live signal wiring.
    emit coord->debuggerConsoleOutput(0, QStringLiteral("live_post_mat_marker"), false);
    QTRY_VERIFY_WITH_TIMEOUT(consoleView->toPlainText().contains(QStringLiteral("live_post_mat_marker")), 2000);

    // Materialize OpenMpInspectorWidget and verify openMpDeadlockDetected updates status bar cleanly.
    gridlock::ui::OpenMpInspectorWidget* omp = mw.openMpInspectorWidget();
    QVERIFY(omp != nullptr);
    gridlock::core::hpc::OmpDeadlockFinding finding;
    finding.title = QStringLiteral("Barrier Deadlock");
    finding.summary = QStringLiteral("Barrier deadlock across team 0");
    emit omp->openMpDeadlockDetected(finding);
    QVERIFY(mw.statusBar() != nullptr);
    QVERIFY2(mw.statusBar()->currentMessage().contains(QStringLiteral("OpenMP Deadlock")),
             qPrintable(mw.statusBar()->currentMessage()));

    // Materialize OsThreadsView and verify refreshRequested runs safely.
    mw.setBottomTabVisibleByName(QStringLiteral("OsThreadsView"), QStringLiteral("Threading"), true);
    auto* osView = mw.findChild<gridlock::ui::OsThreadsView*>(QStringLiteral("OsThreadsView"));
    QVERIFY(osView != nullptr);
    emit osView->refreshRequested();

    mw.setCoordinator(nullptr);
  }

  // 3. Coordinator swap resets once-flags (gl_tbreak_hit_wired & gl_inline_eval_bound)
  void testCoordinatorRebindResetsOnceFlags() {
    gridlock::ui::MainWindow mw;
    auto coordA = std::make_unique<gridlock::GdbRankCoordinator>();
    auto coordB = std::make_unique<gridlock::GdbRankCoordinator>();

    mw.setCoordinator(coordA.get());
    coordA->setProperty("gl_tbreak_hit_wired", true);
    coordA->setProperty("gl_inline_eval_bound", true);

    mw.setCoordinator(coordB.get());
    QVERIFY2(!coordA->property("gl_tbreak_hit_wired").toBool(),
             "Switching coordinators must reset gl_tbreak_hit_wired on the disconnected coordinator");
    QVERIFY2(!coordA->property("gl_inline_eval_bound").toBool(),
             "Switching coordinators must reset gl_inline_eval_bound on the disconnected coordinator");

    mw.setCoordinator(nullptr);
  }

  // 4. ViewMenu repeated rebuild must not UAF stale gitBlameAct QAction
  void testViewMenuRepeatedRebuildNoUaf() {
    gridlock::ui::MainWindow mw;
    QMenu* viewMenu = nullptr;
    for (QAction* act : mw.menuBar()->actions()) {
      if (act && act->menu() && act->text().remove(QLatin1Char('&')) == QLatin1String("View")) {
        viewMenu = act->menu();
        break;
      }
    }
    QVERIFY(viewMenu != nullptr);

    // Trigger rebuild multiple times and toggle ThemeManager to exercise connected lambdas.
    emit viewMenu->aboutToShow();
    emit viewMenu->aboutToShow();
    emit viewMenu->aboutToShow();

    auto& tm = gridlock::core::ThemeManager::instance();
    tm.setTheme(QStringLiteral("solarized_light"),
                gridlock::core::ThemeManager::polarityForTheme(QStringLiteral("solarized_light")),
                gridlock::core::ThemeManager::ThemePersistence::Transient);
    tm.setTheme(QStringLiteral("tokyo_night"),
                gridlock::core::ThemeManager::polarityForTheme(QStringLiteral("tokyo_night")),
                gridlock::core::ThemeManager::ThemePersistence::Transient);
    QCoreApplication::processEvents();
  }

  // 5. RegisterView hydration (registers + FTZ/DAZ) and Terminal custom workingDirectory
  void testRegisterViewAndTerminalHydrationParity() {
    QTemporaryDir customWd;
    QVERIFY(customWd.isValid());
    auto ps = gridlock::core::ConfigManager::instance().projectSettings();
    ps.workingDirectory = customWd.path().toStdString();
    gridlock::core::ConfigManager::instance().saveProjectSettings(ps);

    gridlock::ui::MainWindow mw;
    auto coord = std::make_unique<gridlock::GdbRankCoordinator>();
    mw.setCoordinator(coord.get());

    QVERIFY(!mw.isDockMaterialized(QStringLiteral("RegisterViewDock")));

    QJsonArray regs;
    regs.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("rip")},
                            {QStringLiteral("value"), QStringLiteral("0x0000000000401234")}});
    regs.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("rax")},
                            {QStringLiteral("value"), QStringLiteral("0x000000000000002a")}});
    regs.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("mxcsr")},
                            {QStringLiteral("value"), QStringLiteral("0x00009fc0")}});
    emit coord->registersUpdated(0, regs);

    gridlock::ui::RegisterView* rv = mw.registerView();
    QVERIFY(rv != nullptr);
    QVERIFY2(!rv->orderedRegisters().isEmpty(),
             "Lazy RegisterView must hydrate cached register snapshot emitted before materialization");
    const auto ftzReport = rv->ftzDazAuditReport();
    QVERIFY2(ftzReport.sampleCount > 0,
             "Lazy RegisterView must hydrate cached FTZ/DAZ MXCSR samples emitted before materialization");

    // Materialize TerminalDock and confirm it respects custom ProjectSettings::workingDirectory.
    mw.setBottomTabVisibleByName(QStringLiteral("TerminalDock"), QStringLiteral("Terminal"), true);
    auto* term = mw.findChild<gridlock::ui::TerminalDockWidget*>(QStringLiteral("TerminalDock"));
    QVERIFY(term != nullptr);
    QCOMPARE(QDir::cleanPath(term->workingDirectory()), QDir::cleanPath(customWd.path()));

    mw.setCoordinator(nullptr);
    ps.workingDirectory.clear();
    gridlock::core::ConfigManager::instance().saveProjectSettings(ps);
  }

  // 6. Deterministic breakpoint ordering in BreakpointsDockWidget
  void testDeterministicBreakpointsDockOrdering() {
    gridlock::ui::BreakpointsDockWidget dock;
    QList<gridlock::core::BreakpointConfig> unsorted;
    unsorted.append({QStringLiteral("/tmp/z_file.cpp"), 40, -1, QString(), 0, QString(), true, QString(), true, false, QString(), false});
    unsorted.append({QStringLiteral("/tmp/a_file.cpp"), 20, -1, QString(), 0, QString(), true, QString(), true, false, QString(), false});
    unsorted.append({QStringLiteral("/tmp/a_file.cpp"), 5, -1, QString(), 0, QString(), true, QString(), true, false, QString(), false});
    unsorted.append({QStringLiteral("/tmp/m_file.cpp"), 12, -1, QString(), 0, QString(), true, QString(), true, false, QString(), false});

    dock.setLineBreakpoints(unsorted);
    auto* tree = dock.findChild<QTreeWidget*>();
    QVERIFY(tree != nullptr);
    QCOMPARE(tree->topLevelItemCount(), 4);
    QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("a_file.cpp:5"));
    QCOMPARE(tree->topLevelItem(1)->text(0), QStringLiteral("a_file.cpp:20"));
    QCOMPARE(tree->topLevelItem(2)->text(0), QStringLiteral("m_file.cpp:12"));
    QCOMPARE(tree->topLevelItem(3)->text(0), QStringLiteral("z_file.cpp:40"));
  }

  // 7. HierarchyDock menu/theme parity, floating DetachablePaneHost teardown safety & resetForTestReuse
  void testHierarchyMenuThemeFloatingTeardownAndReset() {
    {
      auto mw = std::make_unique<gridlock::ui::MainWindow>();

      // Verify View -> Docks & Panels exposes HierarchyDock toggle and materializes it cleanly.
      auto* hierarchyAct = mw->findChild<QAction*>(QStringLiteral("actionPanelToggleHierarchyDock"));
      QVERIFY2(hierarchyAct != nullptr, "Expected actionPanelToggleHierarchyDock in View -> Docks & Panels");
      hierarchyAct->trigger();
      auto* hDock = mw->findChild<QDockWidget*>(QStringLiteral("HierarchyDock"));
      QVERIFY2(hDock != nullptr, "Triggering actionPanelToggleHierarchyDock must materialize HierarchyDock");

      // Materialize MemView and pop it out into a floating standalone window before ~MainWindow().
      gridlock::ui::MemView* mv = mw->memView();
      QVERIFY(mv != nullptr);
      gridlock::ui::DetachablePaneHost* memHost = nullptr;
      for (auto* host : mw->findChildren<gridlock::ui::DetachablePaneHost*>()) {
        if (host && host->homeTabObjectName() == QLatin1String("MemViewDock")) {
          memHost = host;
          break;
        }
      }
      QVERIFY(memHost != nullptr);
      QVERIFY(memHost->popOut(false));
      QVERIFY(memHost->isFloating());

      // Reset for test reuse must redock and clear state cleanly.
      mw->resetForTestReuse(1280, 720);
      QVERIFY(!memHost->isFloating());

      // Pop out again right before destruction to verify ~MainWindow() cleans up unparented floating windows.
      QVERIFY(memHost->popOut(false));
      QVERIFY(memHost->isFloating());
      mw.reset();
    }

    // Emitting global ThemeManager signals after ~MainWindow() must not crash.
    auto& tm = gridlock::core::ThemeManager::instance();
    tm.setTheme(QStringLiteral("solarized_light"),
                gridlock::core::ThemeManager::polarityForTheme(QStringLiteral("solarized_light")),
                gridlock::core::ThemeManager::ThemePersistence::Transient);
    tm.setTheme(QStringLiteral("tokyo_night"),
                gridlock::core::ThemeManager::polarityForTheme(QStringLiteral("tokyo_night")),
                gridlock::core::ThemeManager::ThemePersistence::Transient);
    QCoreApplication::processEvents();
  }
};

QTEST_MAIN(TestLazyViewBindingContracts)
#include "test_lazy_view_binding_contracts.moc"
