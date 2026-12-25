/// @file test_mpi_diagnostics_timestamps.cpp
/// @brief Focused tests for MPI Diagnostics non-zero advancing timestamps.

#include <QTableWidget>
#include <QtTest>

#include "../../src/core/mpi/MpiLimits.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiNetworkLogWidget.hpp"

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
};

QTEST_MAIN(TestMpiDiagnosticsTimestamps)
#include "test_mpi_diagnostics_timestamps.moc"
