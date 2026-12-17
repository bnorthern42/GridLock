/// @file test_mpi_diagnostics_timestamps.cpp
/// @brief Focused tests for MPI Diagnostics non-zero advancing timestamps and TerminalDockWidget init.

#include <QTableWidget>
#include <QtTest>

#include "../../src/ui/docks/TerminalDockWidget.hpp"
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

  void testTerminalDockInitializesSafely() {
    gridlock::ui::TerminalDockWidget term(QStringLiteral("Terminal"));
    term.resize(640, 240);
    QVERIFY(term.size().width() >= 160);
    QVERIFY(term.size().height() >= 80);
  }
};

QTEST_MAIN(TestMpiDiagnosticsTimestamps)
#include "test_mpi_diagnostics_timestamps.moc"
