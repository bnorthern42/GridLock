/// @file test_mpi_diagnostics_timestamps.cpp
/// @brief Focused tests for MPI Diagnostics timestamps, lazy replay-mode wiring,
///        sorted ServerRackView lazy hydration, and hidden Variables rank scope sync.

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QScopeGuard>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

#ifdef __linux__
#include <fcntl.h>
#include <sys/inotify.h>
#include <unistd.h>
#endif

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/mpi/MpiDeterministicReplay.hpp"
#include "../../src/core/mpi/MpiLimits.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiNetworkLogWidget.hpp"

namespace {

bool writeTextFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(content) == content.size();
}

#ifdef __linux__
int countMovedToSettingsTomlEvents(int inotifyFd) {
  if (inotifyFd < 0) return 0;
  int count = 0;
  alignas(struct inotify_event) char buf[4096];
  for (;;) {
    const ssize_t len = ::read(inotifyFd, buf, sizeof(buf));
    if (len <= 0) break;
    ssize_t off = 0;
    while (off < len) {
      const auto* ev = reinterpret_cast<const struct inotify_event*>(buf + off);
      if ((ev->mask & IN_MOVED_TO) != 0 && ev->len > 0 &&
          QByteArray(ev->name) == QByteArrayLiteral("settings.toml")) {
        ++count;
      }
      off += static_cast<ssize_t>(sizeof(struct inotify_event) + ev->len);
    }
  }
  return count;
}
#endif

}  // namespace

class TestMpiDiagnosticsTimestamps : public QObject {
  Q_OBJECT

 private slots:
  void testLiveSessionAndAdvancingTimestamps() {
    gridlock::ui::MpiDiagnosticsWidget diag;
    diag.beginLiveSession(4);

    auto* netLog = diag.networkLogWidget();
    QVERIFY(netLog != nullptr);
    QVERIFY(netLog->logRowCount() >= 1);

    auto* table = netLog->findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    const QString firstTs = table->item(0, 0)->text();
    QVERIFY(!firstTs.isEmpty());
    QVERIFY(firstTs != QLatin1String("00:00:00"));
    QVERIFY(firstTs != QLatin1String("00:00.000"));
    QVERIFY(firstTs != QLatin1String("00:00:00.000"));

    QTest::qWait(25);
    diag.onRankProcessCrashed(1, QStringLiteral("SIGSEGV"));
    QVERIFY(table->rowCount() >= 2);
    const QString secondTs = table->item(table->rowCount() - 1, 0)->text();
    QVERIFY(!secondTs.isEmpty());
    QVERIFY(secondTs != QLatin1String("00:00:00"));
    QVERIFY(secondTs != QLatin1String("00:00.000"));
    QVERIFY(secondTs >= firstTs);
  }

  void testNetworkLogRejectsZeroTimestampPlaceholder() {
    gridlock::ui::MpiNetworkLogWidget netLog(QStringLiteral("MPI Network Log"));
    netLog.appendLog(
        QStringLiteral("[00:00:00] Rank 0 -> Rank 1 | MPI_Send | Tag=0 | 64 B"));
    QCOMPARE(netLog.logRowCount(), 1);

    auto* table = netLog.findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    const QString ts = table->item(0, 0)->text();
    QVERIFY(!ts.isEmpty());
    QVERIFY(ts != QLatin1String("00:00:00"));
    QVERIFY(ts != QLatin1String("00:00.000"));
  }

  void testOutOfBoundsRankIdClampedInServerRackAndMpiDiagnostics() {
    gridlock::ui::ServerRackView rack;
    rack.setSessionIdle(4);
    const int initialRackCount = rack.count();
    QCOMPARE(initialRackCount, 4);

    gridlock::RankState st;
    st.currentState = gridlock::RankExecutionState::Stopped;
    rack.updateRankState(gridlock::core::mpi::kMaxMpiRanks + 64, st);
    rack.updateRankState(3727439, st);
    QVERIFY2(rack.count() <= gridlock::core::mpi::kMaxMpiRanks,
             qPrintable(QStringLiteral("ServerRackView expanded to %1 items").arg(rack.count())));
    QCOMPARE(rack.count(), initialRackCount);

    gridlock::ui::MpiDiagnosticsWidget diag;
    diag.beginLiveSession(4);
    diag.updateLiveRankRow(gridlock::core::mpi::kMaxMpiRanks + 64, 12345, QStringLiteral("PAUSED"),
                           QStringLiteral("breakpoint"), QStringLiteral("main"), QStringLiteral("main.c:10"), 4);
    diag.updateLiveRankRow(3727439, 12345, QStringLiteral("PAUSED"),
                           QStringLiteral("breakpoint"), QStringLiteral("main"), QStringLiteral("main.c:10"), 4);
    auto* waitTable = diag.findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"));
    QVERIFY(waitTable != nullptr);
    QVERIFY2(waitTable->rowCount() <= gridlock::core::mpi::kMaxMpiRanks,
             qPrintable(QStringLiteral("MpiDiagnosticsWidget expanded to %1 rows").arg(waitTable->rowCount())));
    QCOMPARE(waitTable->rowCount(), 4);
  }

  void testLazyMpiDiagnosticsSyncsPreseededReplayModeWithoutRedundantWrite() {
    using gridlock::core::ConfigManager;
    using gridlock::core::mpi::MpiReplayMode;
    using gridlock::ui::MainWindow;
    using gridlock::ui::MpiDiagnosticsWidget;

    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const QString prevWs = ConfigManager::instance().workspacePath();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    ConfigManager::instance().loadConfig();

    auto restore = qScopeGuard([&]() {
      if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      ConfigManager::instance().loadConfig();
      ConfigManager::instance().setWorkspace(prevWs);
    });

    const QString settingsPath = wsDir.filePath(QStringLiteral(".gridlock/settings.toml"));
    QVERIFY(writeTextFile(settingsPath,
                          QByteArrayLiteral("[project]\nmpiReplayMode = \"record\"\n")));
    ConfigManager::instance().setWorkspace(wsDir.path());

    MainWindow mw;
    gridlock::GdbRankCoordinator coord;
    mw.setCoordinator(&coord);
    QVERIFY2(!mw.isBottomTabMaterialized(QStringLiteral("MpiDiagnosticsWidget")),
             "MpiDiagnosticsWidget must remain lazy prior to first open");

#ifdef __linux__
    const int inotifyFd = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    QVERIFY(inotifyFd >= 0);
    const QByteArray watchDir = QFile::encodeName(wsDir.filePath(QStringLiteral(".gridlock")));
    const int wd = ::inotify_add_watch(inotifyFd, watchDir.constData(), IN_MOVED_TO);
    QVERIFY(wd >= 0);
    auto closeInotify = qScopeGuard([&]() { ::close(inotifyFd); });
#endif

    MpiDiagnosticsWidget* mpi = mw.mpiDiagnosticsWidget();
    QVERIFY(mpi != nullptr);
    QVERIFY(mw.isBottomTabMaterialized(QStringLiteral("MpiDiagnosticsWidget")));
    auto* combo = mpi->findChild<QComboBox*>(QStringLiteral("mpiReplayModeCombo"));
    QVERIFY(combo != nullptr);
    QCOMPARE(mpi->replayMode(), MpiReplayMode::Record);
    QCOMPARE(combo->currentText(), QStringLiteral("Replay: Record"));

#ifdef __linux__
    QCOMPARE(countMovedToSettingsTomlEvents(inotifyFd), 0);
#endif
    QCOMPARE(ConfigManager::instance().loadProjectSettings().mpiReplayMode, QStringLiteral("record"));
    mw.setCoordinator(nullptr);
    mw.close();
  }

  void testLazyMpiDiagnosticsReplayComboPersistsToSettingsToml() {
    using gridlock::core::ConfigManager;
    using gridlock::core::mpi::MpiReplayMode;
    using gridlock::ui::MainWindow;
    using gridlock::ui::MpiDiagnosticsWidget;

    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const QString prevWs = ConfigManager::instance().workspacePath();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    ConfigManager::instance().loadConfig();

    auto restore = qScopeGuard([&]() {
      if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      ConfigManager::instance().loadConfig();
      ConfigManager::instance().setWorkspace(prevWs);
    });

    const QString settingsPath = wsDir.filePath(QStringLiteral(".gridlock/settings.toml"));
    QVERIFY(writeTextFile(settingsPath,
                          QByteArrayLiteral("[project]\nmpiReplayMode = \"off\"\n")));
    ConfigManager::instance().setWorkspace(wsDir.path());

    MainWindow mw;
    gridlock::GdbRankCoordinator coord;
    mw.setCoordinator(&coord);
    QVERIFY(!mw.isBottomTabMaterialized(QStringLiteral("MpiDiagnosticsWidget")));

    MpiDiagnosticsWidget* mpi = mw.mpiDiagnosticsWidget();
    QVERIFY(mpi != nullptr);
    auto* combo = mpi->findChild<QComboBox*>(QStringLiteral("mpiReplayModeCombo"));
    QVERIFY(combo != nullptr);
    QCOMPARE(combo->currentText(), QStringLiteral("Replay: Off"));

    const int recordIdx = combo->findData(static_cast<int>(MpiReplayMode::Record));
    const int replayIdx = combo->findData(static_cast<int>(MpiReplayMode::Replay));
    const int offIdx = combo->findData(static_cast<int>(MpiReplayMode::Off));
    QVERIFY(recordIdx >= 0 && replayIdx >= 0 && offIdx >= 0);

    combo->setCurrentIndex(recordIdx);
    QApplication::processEvents();
    {
      const auto ps = ConfigManager::instance().loadProjectSettings();
      QCOMPARE(ps.mpiReplayMode, QStringLiteral("record"));
      QVERIFY(ps.enablePmpiQueueSidecar);
    }

    combo->setCurrentIndex(replayIdx);
    QApplication::processEvents();
    QCOMPARE(ConfigManager::instance().loadProjectSettings().mpiReplayMode, QStringLiteral("replay"));

    combo->setCurrentIndex(offIdx);
    QApplication::processEvents();
    QCOMPARE(ConfigManager::instance().loadProjectSettings().mpiReplayMode, QStringLiteral("off"));

    mw.setCoordinator(nullptr);
    mw.close();
  }

  void testRebindingCoordinatorDoesNotDuplicateReplayOrTargetOutputHandlers() {
    using gridlock::core::ConfigManager;
    using gridlock::core::mpi::MpiReplayMode;
    using gridlock::ui::MainWindow;
    using gridlock::ui::MpiDiagnosticsWidget;

    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const QString prevWs = ConfigManager::instance().workspacePath();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    ConfigManager::instance().loadConfig();

    auto restore = qScopeGuard([&]() {
      if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      ConfigManager::instance().loadConfig();
      ConfigManager::instance().setWorkspace(prevWs);
    });

    const QString settingsPath = wsDir.filePath(QStringLiteral(".gridlock/settings.toml"));
    QVERIFY(writeTextFile(settingsPath,
                          QByteArrayLiteral("[project]\nmpiReplayMode = \"off\"\n")));
    ConfigManager::instance().setWorkspace(wsDir.path());

    MainWindow mw;
    gridlock::GdbRankCoordinator coord1;
    gridlock::GdbRankCoordinator coord2;
    mw.setCoordinator(&coord1);  // bindMpiQueueRoutes() before lazy construction
    MpiDiagnosticsWidget* mpi = mw.mpiDiagnosticsWidget();
    QVERIFY(mpi != nullptr);

    // Lazy targetOutputReceived route must work immediately upon first lazy open (without rebinding coordinator).
    auto* netLog = mpi->networkLogWidget();
    QVERIFY(netLog != nullptr);
    const int lazyBeforeRows = netLog->logRowCount();
    emit coord1.targetOutputReceived(QStringLiteral("MPI"), QStringLiteral("Rank 0 -> Rank 1 | MPI_Send | 4 B"));
    QApplication::processEvents();
    QCOMPARE(netLog->logRowCount(), lazyBeforeRows + 1);

    mw.setCoordinator(&coord2);  // bindMpiQueueRoutes() after lazy construction
    mw.setCoordinator(&coord1);  // rebind again to verify zero duplicate connections

#ifdef __linux__
    const int inotifyFd = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    QVERIFY(inotifyFd >= 0);
    const QByteArray watchDir = QFile::encodeName(wsDir.filePath(QStringLiteral(".gridlock")));
    const int wd = ::inotify_add_watch(inotifyFd, watchDir.constData(), IN_MOVED_TO);
    QVERIFY(wd >= 0);
    auto closeInotify = qScopeGuard([&]() { ::close(inotifyFd); });
#endif

    emit mpi->replayModeChanged(MpiReplayMode::Record);
    QApplication::processEvents();
    QCOMPARE(ConfigManager::instance().loadProjectSettings().mpiReplayMode, QStringLiteral("record"));
#ifdef __linux__
    QCOMPARE(countMovedToSettingsTomlEvents(inotifyFd), 1);
#endif

    // Verify rebinding coordinator did not duplicate targetOutputReceived either.
    const int beforeRows = netLog->logRowCount();
    emit coord1.targetOutputReceived(QStringLiteral("MPI"), QStringLiteral("Rank 0 -> Rank 1 | MPI_Send | 8 B"));
    QApplication::processEvents();
    QCOMPARE(netLog->logRowCount(), beforeRows + 1);

    mw.setCoordinator(nullptr);
    mw.close();
  }

  void testServerRackViewLazyHydrationSortsAscendingAndUpdatesHiddenVariablesDock() {
    using gridlock::core::ConfigManager;
    using gridlock::ui::MainWindow;
    using gridlock::ui::ServerRackView;

    // 1. Direct ServerRackView::updateRanks() must always lay out tiles in ascending rank ID order.
    {
      ServerRackView rack;
      QList<gridlock::RankState> unsorted;
      for (int rk : {3, 1, 2, 0}) {
        gridlock::RankState st;
        st.rankId = rk;
        st.currentState = gridlock::RankExecutionState::Stopped;
        unsorted.append(st);
      }
      rack.updateRanks(unsorted);
      QCOMPARE(rack.count(), 4);
      QList<int> got;
      for (int i = 0; i < rack.count(); ++i) got.append(rack.item(i)->data(Qt::UserRole).toInt());
      QCOMPARE(got, (QList<int>{0, 1, 2, 3}));
    }

    // 2. MainWindow lazy ServerRackView hydration from unordered_map latestStates must sort [0, 1, 2, 3],
    //    and selecting Rank 1 while Variables dock is hidden behind Server Rack must update Rank Scope immediately.
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    ConfigManager::instance().loadConfig();
    auto restore = qScopeGuard([&]() {
      if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      ConfigManager::instance().loadConfig();
    });

    MainWindow mw;
    mw.resize(1280, 800);
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(4, false);
    mw.setCoordinator(&coord);

    QVERIFY2(!mw.isDockMaterialized(QStringLiteral("ServerRackDock")),
             "ServerRackDock must remain unmaterialized before first open");

    // Seed latestStates in non-ascending order before ServerRackView is materialized
    // (with a real source file:line so sourceless assembly auto-surfacing does not trigger).
    const QString dummySrc = cfgDir.filePath(QStringLiteral("mpi_demo.c"));
    QVERIFY(writeTextFile(dummySrc, QByteArrayLiteral("int main(void) { return 0; }\n")));
    for (int rk : {3, 1, 2, 0}) {
      gridlock::RankState st;
      st.rankId = rk;
      st.currentState = gridlock::RankExecutionState::Stopped;
      st.currentFunction = QStringLiteral("main");
      st.currentFile = dummySrc;
      st.currentLine = 1;
      st.registers[16] = QStringLiteral("0x004011%1").arg(20 + rk);
      mw.onRankStateChanged(rk, st);
    }
    QVERIFY(!mw.isDockMaterialized(QStringLiteral("ServerRackDock")));

    ServerRackView* rack = mw.serverRackView();
    QVERIFY(rack != nullptr);
    QVERIFY(mw.isDockMaterialized(QStringLiteral("ServerRackDock")));
    QCOMPARE(rack->count(), 4);
    QList<int> lazyOrder;
    for (int i = 0; i < rack->count(); ++i) lazyOrder.append(rack->item(i)->data(Qt::UserRole).toInt());
    QCOMPARE(lazyOrder, (QList<int>{0, 1, 2, 3}));

    // Tabify Variables dock behind Server Rack so Variables is hidden/obscured, then select Rank 1 in Server Rack.
    auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    auto* rackDock = mw.findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
    auto* varsWidget = mw.findChild<gridlock::VariablesDockWidget*>();
    QVERIFY(varsDock != nullptr && rackDock != nullptr && varsWidget != nullptr);
    mw.show();
    QApplication::processEvents();
    varsDock->setVisible(true);
    rackDock->setVisible(true);
    mw.tabifyDockWidget(varsDock, rackDock);
    QApplication::processEvents();
    rackDock->raise();
    QApplication::processEvents();
    QVERIFY2(!varsWidget->isVisible() || varsWidget->visibleRegion().isEmpty(),
             "VariablesDockWidget must be hidden behind ServerRackDock for this verification");

    QListWidgetItem* rank1Tile = rack->item(1);
    QVERIFY(rank1Tile != nullptr);
    QCOMPARE(rank1Tile->data(Qt::UserRole).toInt(), 1);
    emit rack->itemClicked(rank1Tile);
    QApplication::processEvents();

    QCOMPARE(mw.focusedRank(), 1);
    auto* rankCombo = varsWidget->findChild<QComboBox*>(QStringLiteral("variablesRankSelector"));
    QVERIFY(rankCombo != nullptr);
    QCOMPARE(rankCombo->currentData().toInt(), 1);
    QCOMPARE(rankCombo->currentText(), QStringLiteral("Rank 1"));

    mw.setCoordinator(nullptr);
    mw.close();
  }
};

QTEST_MAIN(TestMpiDiagnosticsTimestamps)
#include "test_mpi_diagnostics_timestamps.moc"
