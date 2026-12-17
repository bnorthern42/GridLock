/// @file test_caliper_report_widget.cpp
/// @brief Focused tests for CaliperQueryParser, CaliperReportWidget, and .cali Explorer context menu.

#include <QAction>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSignalSpy>
#include <QTableWidget>
#include <QtTest>

#include "../../src/core/hpc/analysis/CaliperQueryParser.hpp"
#include "../../src/ui/widgets/CaliperReportWidget.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"

class TestCaliperReportWidget : public QObject {
  Q_OBJECT

 private slots:
  void testParseSampleCaliQueryOutputAndRowContextMenu() {
    const QString sampleOutput = QStringLiteral(
        "# cali.caliper.version = 2.11.0\n"
        "mpi.world.size=4\n"
        "\n"
        "Path                     Min time/rank  Max time/rank  Avg time/rank  Time %\n"
        "----------------------------------------------------------------------------\n"
        "main                          0.012000       0.015000       0.013500    10.5\n"
        "  solver_step                 0.095000       0.112000       0.104000    81.2\n"
        "malformed_single_token_noise\n"
        "    MPI_Allreduce             0.008000       0.014000       0.010600     8.3\n"
        "============================================================================\n");

    const auto parsed = gridlock::core::CaliperQueryParser::parseTabularOutput(sampleOutput);
    QCOMPARE(parsed.headers.size(), 5);
    QCOMPARE(parsed.headers[0], QStringLiteral("Path"));
    QCOMPARE(parsed.rows.size(), 3);
    QVERIFY(parsed.metadataSummary.contains(QStringLiteral("2.11.0")));
    QVERIFY(parsed.metadataSummary.contains(QStringLiteral("mpi.world.size=4")));

    gridlock::ui::CaliperReportWidget viewer;
    viewer.populateFromRawOutput(sampleOutput, QStringLiteral("run.cali"));
    QVERIFY(!viewer.isEmptyStateVisible());
    QVERIFY(viewer.reportTable() != nullptr);
    QCOMPARE(viewer.reportTable()->rowCount(), 3);
    QCOMPARE(viewer.reportTable()->columnCount(), 5);

    // Row context menu: Filter by Region filters table to matching rows.
    std::unique_ptr<QMenu> rowMenu(viewer.createRowContextMenu(0));
    QVERIFY(rowMenu != nullptr);
    auto* copyRowAct = rowMenu->findChild<QAction*>(QStringLiteral("caliperCopyRowAction"));
    auto* copyRegionAct = rowMenu->findChild<QAction*>(QStringLiteral("caliperCopyRegionAction"));
    auto* filterRegionAct = rowMenu->findChild<QAction*>(QStringLiteral("caliperFilterByRegionAction"));
    QVERIFY(copyRowAct != nullptr);
    QVERIFY(copyRegionAct != nullptr);
    QVERIFY(filterRegionAct != nullptr);

    viewer.setFilterText(QStringLiteral("MPI_Allreduce"));
    int visibleRows = 0;
    for (int r = 0; r < viewer.reportTable()->rowCount(); ++r) {
      if (!viewer.reportTable()->isRowHidden(r)) ++visibleRows;
    }
    QCOMPARE(visibleRows, 1);
  }

  void testGracefulEmptyStateWhenCaliQueryMissing() {
    gridlock::ui::CaliperReportWidget viewer;
    viewer.setCaliQueryExecutableOverride(QStringLiteral("__missing__"));
    QVERIFY(viewer.isEmptyStateVisible());
    QVERIFY(viewer.emptyStateLabel() != nullptr);
    QVERIFY(viewer.emptyStateLabel()->text().contains(QStringLiteral("cali-query"), Qt::CaseInsensitive));

    viewer.loadCaliFile(QStringLiteral("/tmp/nonexistent_capture.cali"));
    QVERIFY(viewer.isEmptyStateVisible());
    QVERIFY(viewer.emptyStateLabel()->text().contains(QStringLiteral("cali-query"), Qt::CaseInsensitive));
  }

  void testCaliExtensionAndExplorerContextMenuActions() {
    QVERIFY(gridlock::core::CaliperQueryParser::isCaliFilePath(QStringLiteral("/tmp/profile.cali")));
    QVERIFY(gridlock::core::CaliperQueryParser::isCaliFilePath(QStringLiteral("RUN_01.CALI")));
    QVERIFY(!gridlock::core::CaliperQueryParser::isCaliFilePath(QStringLiteral("/tmp/main.cpp")));
    QVERIFY(!gridlock::core::CaliperQueryParser::isCaliFilePath(QString()));

    gridlock::ui::ProjectExplorerWidget explorer;
    QMenu nonCaliMenu;
    QVERIFY(!explorer.appendCaliContextMenuActions(&nonCaliMenu, QStringLiteral("/tmp/main.cpp")));
    QVERIFY(nonCaliMenu.actions().isEmpty());

    QMenu caliMenu;
    QSignalSpy openSpy(&explorer, &gridlock::ui::ProjectExplorerWidget::openCaliperReportRequested);
    QSignalSpy termSpy(&explorer, &gridlock::ui::ProjectExplorerWidget::runCaliQueryInTerminalRequested);

    QVERIFY(explorer.appendCaliContextMenuActions(&caliMenu, QStringLiteral("/tmp/run.cali")));
    auto* openAct = caliMenu.findChild<QAction*>(QStringLiteral("explorerOpenCaliperReportAction"));
    auto* termAct = caliMenu.findChild<QAction*>(QStringLiteral("explorerRunCaliQueryTerminalAction"));
    QVERIFY(openAct != nullptr);
    QVERIFY(termAct != nullptr);

    openAct->trigger();
    termAct->trigger();
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.takeFirst().at(0).toString(), QStringLiteral("/tmp/run.cali"));
    QCOMPARE(termSpy.count(), 1);
    QCOMPARE(termSpy.takeFirst().at(0).toString(), QStringLiteral("/tmp/run.cali"));
  }
};

QTEST_MAIN(TestCaliperReportWidget)
#include "test_caliper_report_widget.moc"
