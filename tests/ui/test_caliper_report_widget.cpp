/// @file test_caliper_report_widget.cpp
/// @brief Focused tests for CaliperQueryParser, CaliperReportWidget, and .cali Explorer context menu.

#include <QAction>
#include <QFile>
#include <QFileDevice>
#include <QFontMetrics>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/hpc/analysis/CaliperQueryParser.hpp"
#include "../../src/ui/dialogs/plotter/TimingPlotterDialog.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/widgets/CaliperReportWidget.hpp"
#include "../../src/ui/widgets/caliper/CaliperProfilerView.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"

namespace {

const char* const kTraceJsonFixture =
    "{\n"
    "\"records\": [\n"
    "{\"path\":\"main\",\"mpi.rank\":0,\"omp.thread.id\":0,\"time.offset.us\":100.0,\"time.duration.us\":4000.0},\n"
    "{\"path\":\"main/compute\",\"mpi.rank\":0,\"omp.thread.id\":0,\"time.offset.us\":400.0,\"time.duration.us\":2200.0},\n"
    "{\"path\":\"main/mpi_allreduce\",\"mpi.rank\":1,\"omp.thread.id\":0,\"time.offset.us\":500.0,\"time.duration.us\":1500.0}\n"
    "],\n"
    "\"globals\": {\"cali.channel\": \"event-trace\", \"mpi.world.size\": \"2\"}\n"
    "}\n";

const char* const kSpotCompareJsonFixture =
    "{\n"
    "\"records\": [\n"
    "{\"path\":\"main\",\"avg#inclusive#sum#time.duration\":0.004000,\"avg#scale#sum#time.duration.ns\":0.000500,\"avg#sum#rc.count\":1},\n"
    "{\"path\":\"main/gemm_kernel\",\"avg#inclusive#sum#time.duration\":0.003000,\"avg#scale#sum#time.duration.ns\":0.003000,\"avg#sum#rc.count\":1},\n"
    "{\"path\":\"main/only_in_run2\",\"avg#inclusive#sum#time.duration\":0.000500,\"avg#scale#sum#time.duration.ns\":0.000500,\"avg#sum#rc.count\":1}\n"
    "],\n"
    "\"globals\": {\"cali.channel\": \"spot\", \"compiler\": \"gcc-15\"}\n"
    "}\n";

const char* const kSpotJsonFixture =
    "{\n"
    "\"records\": [\n"
    "{\"spot.channel\":\"regionprofile\",\"avg#inclusive#sum#time.duration\":0.000201,\"avg#scale#sum#time.duration.ns\":0.000201,\"max#inclusive#sum#time.duration\":0.000201,\"max#scale#sum#time.duration.ns\":0.000201,\"min#inclusive#sum#time.duration\":0.000201,\"min#min#aggregate.slot\":0,\"min#scale#sum#time.duration.ns\":0.000201,\"sum#inclusive#sum#time.duration\":0.000201,\"sum#scale#sum#time.duration.ns\":0.000201},\n"
    "{\"path\":\"main\",\"spot.channel\":\"regionprofile\",\"avg#inclusive#sum#time.duration\":0.003362,\"avg#scale#sum#time.duration.ns\":0.000687,\"avg#sum#rc.count\":1,\"max#inclusive#sum#time.duration\":0.003362,\"max#scale#sum#time.duration.ns\":0.000687,\"max#sum#rc.count\":1,\"min#inclusive#sum#time.duration\":0.003362,\"min#min#aggregate.slot\":1,\"min#scale#sum#time.duration.ns\":0.000687,\"min#sum#rc.count\":1,\"sum#inclusive#sum#time.duration\":0.003362,\"sum#scale#sum#time.duration.ns\":0.000687,\"sum#sum#rc.count\":1},\n"
    "{\"path\":\"main/gemm_kernel\",\"spot.channel\":\"regionprofile\",\"avg#inclusive#sum#time.duration\":0.002517,\"avg#scale#sum#time.duration.ns\":0.002517,\"avg#sum#rc.count\":1,\"max#inclusive#sum#time.duration\":0.002517,\"max#scale#sum#time.duration.ns\":0.002517,\"max#sum#rc.count\":1,\"min#inclusive#sum#time.duration\":0.002517,\"min#min#aggregate.slot\":2,\"min#scale#sum#time.duration.ns\":0.002517,\"min#sum#rc.count\":1,\"sum#inclusive#sum#time.duration\":0.002517,\"sum#scale#sum#time.duration.ns\":0.002517,\"sum#sum#rc.count\":1}\n"
    "],\n"
    "\"globals\": {\n"
    "\"spot.channels\": \"regionprofile\",\n"
    "\"cali.caliper.version\": \"2.17.0-dev\",\n"
    "\"cali.channel\": \"spot\"\n"
    "},\n"
    "\"attributes\": {\n"
    "\"avg#inclusive#sum#time.duration\": {\"attribute.alias\": \"Avg time/rank\", \"attribute.unit\": \"sec\", \"cali.attribute.type\": \"double\"},\n"
    "\"min#inclusive#sum#time.duration\": {\"attribute.alias\": \"Min time/rank\", \"attribute.unit\": \"sec\", \"cali.attribute.type\": \"double\"},\n"
    "\"max#inclusive#sum#time.duration\": {\"attribute.alias\": \"Max time/rank\", \"attribute.unit\": \"sec\", \"cali.attribute.type\": \"double\"},\n"
    "\"sum#inclusive#sum#time.duration\": {\"attribute.alias\": \"Total time\", \"attribute.unit\": \"sec\", \"cali.attribute.type\": \"double\"},\n"
    "\"avg#scale#sum#time.duration.ns\": {\"attribute.alias\": \"Avg time/rank (exc)\", \"attribute.unit\": \"sec\", \"cali.attribute.type\": \"double\"},\n"
    "\"min#scale#sum#time.duration.ns\": {\"attribute.alias\": \"Min time/rank (exc)\", \"attribute.unit\": \"sec\", \"cali.attribute.type\": \"double\"},\n"
    "\"max#scale#sum#time.duration.ns\": {\"attribute.alias\": \"Max time/rank (exc)\", \"attribute.unit\": \"sec\", \"cali.attribute.type\": \"double\"},\n"
    "\"sum#scale#sum#time.duration.ns\": {\"attribute.alias\": \"Total time (exc)\", \"attribute.unit\": \"sec\", \"cali.attribute.type\": \"double\"},\n"
    "\"min#sum#rc.count\": {\"attribute.alias\": \"Calls/rank (min)\", \"attribute.unit\": \"count\", \"cali.attribute.type\": \"uint\"},\n"
    "\"avg#sum#rc.count\": {\"attribute.alias\": \"Calls/rank (avg)\", \"attribute.unit\": \"count\", \"cali.attribute.type\": \"uint\"},\n"
    "\"max#sum#rc.count\": {\"attribute.alias\": \"Calls/rank (max)\", \"attribute.unit\": \"count\", \"cali.attribute.type\": \"uint\"},\n"
    "\"sum#sum#rc.count\": {\"attribute.alias\": \"Calls (total)\", \"attribute.unit\": \"count\", \"cali.attribute.type\": \"uint\"},\n"
    "\"min#min#aggregate.slot\": {\"attribute.alias\": \"Node order\", \"cali.attribute.type\": \"uint\"}\n"
    "}\n"
    "}";

}  // namespace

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

  void testParseRealSpotRegionprofileJsonAndFixedWidthTable() {
    // 1. Real cali-query -q "FORMAT json(object)" output (matmul.cali Spot regionprofile).
    const QString spotJson = QString::fromUtf8(kSpotJsonFixture);

    const auto jsonParsed = gridlock::core::CaliperQueryParser::parseTabularOutput(spotJson);
    QCOMPARE(jsonParsed.rows.size(), 3);
    QCOMPARE(jsonParsed.headers[0], QStringLiteral("Region"));
    QVERIFY(!jsonParsed.headers.contains(QStringLiteral("spot.channel")));
    QVERIFY(jsonParsed.metadataSummary.contains(QStringLiteral("channel=regionprofile")));
    QCOMPARE(jsonParsed.rows[0][0], QStringLiteral("(uninstrumented)"));
    QCOMPARE(jsonParsed.rows[1][0], QStringLiteral("main"));
    QCOMPARE(jsonParsed.rows[2][0], QStringLiteral("main/gemm_kernel"));

    const int avgCol = jsonParsed.headers.indexOf(QStringLiteral("Avg time/rank"));
    const int totalCol = jsonParsed.headers.indexOf(QStringLiteral("Total time"));
    const int callsCol = jsonParsed.headers.indexOf(QStringLiteral("Calls (total)"));
    QVERIFY(avgCol > 0);
    QVERIFY(totalCol > 0);
    QVERIFY(callsCol > 0);
    QCOMPARE(jsonParsed.rows[2][avgCol], QStringLiteral("0.002517"));
    QCOMPARE(jsonParsed.rows[2][totalCol], QStringLiteral("0.002517"));
    QCOMPARE(jsonParsed.rows[2][callsCol], QStringLiteral("1"));

    // Populate widget, filter by gemm_kernel, and verify numeric columns remain populated.
    gridlock::ui::CaliperReportWidget viewer;
    viewer.populateFromRawOutput(spotJson, QStringLiteral("matmul.cali"));
    QVERIFY(!viewer.isEmptyStateVisible());
    QCOMPARE(viewer.reportTable()->rowCount(), 3);
    QCOMPARE(viewer.reportTable()->horizontalHeaderItem(0)->text(), QStringLiteral("Region"));

    viewer.setFilterText(QStringLiteral("gemm_kernel"));
    int gemmRow = -1;
    int visible = 0;
    for (int r = 0; r < viewer.reportTable()->rowCount(); ++r) {
      if (!viewer.reportTable()->isRowHidden(r)) {
        ++visible;
        gemmRow = r;
      }
    }
    QCOMPARE(visible, 1);
    QVERIFY(gemmRow >= 0);
    QCOMPARE(viewer.reportTable()->item(gemmRow, 0)->text(), QStringLiteral("main/gemm_kernel"));
    QCOMPARE(viewer.reportTable()->item(gemmRow, avgCol)->text(), QStringLiteral("0.002517"));

    // 2. Real cali-query -t fallback with single-space gaps between multi-word headers.
    const QString spotTable = QStringLiteral(
        "spot.channel  Min time/rank Max time/rank Avg time/rank Total time Node order Min time/rank (exc) Max time/rank (exc) Avg time/rank (exc) Total time (exc) region               Calls/rank (min) Calls/rank (avg) Calls/rank (max) Calls (total) \n"
        "regionprofile      0.000201      0.000201      0.000201   0.000201          0            0.000201            0.000201            0.000201         0.000201 \n"
        "regionprofile      0.003362      0.003362      0.003362   0.003362          1            0.000687            0.000687            0.000687         0.000687 main                                1                1                1             1 \n"
        "regionprofile      0.002517      0.002517      0.002517   0.002517          2            0.002517            0.002517            0.002517         0.002517 main/gemm_kernel                    1                1                1             1 \n");

    const auto tblParsed = gridlock::core::CaliperQueryParser::parseTabularOutput(spotTable);
    QCOMPARE(tblParsed.rows.size(), 3);
    QCOMPARE(tblParsed.headers[0], QStringLiteral("Region"));
    QVERIFY(!tblParsed.headers.contains(QStringLiteral("spot.channel")));
    QVERIFY(tblParsed.metadataSummary.contains(QStringLiteral("channel=regionprofile")));
    const int tblAvgCol = tblParsed.headers.indexOf(QStringLiteral("Avg time/rank"));
    const int tblCallsCol = tblParsed.headers.indexOf(QStringLiteral("Calls (total)"));
    QVERIFY(tblAvgCol > 0);
    QVERIFY(tblCallsCol > 0);
    QCOMPARE(tblParsed.rows[0][0], QStringLiteral("(uninstrumented)"));
    QCOMPARE(tblParsed.rows[2][0], QStringLiteral("main/gemm_kernel"));
    QCOMPARE(tblParsed.rows[2][tblAvgCol], QStringLiteral("0.002517"));
    QCOMPARE(tblParsed.rows[2][tblCallsCol], QStringLiteral("1"));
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

  void testTimingPlotterTimepointsCaliperAndExports() {
    using gridlock::core::execution::RankTimingStats;
    using gridlock::core::execution::TimepointHitEntry;
    using gridlock::core::execution::TimepointSummary;
    using gridlock::ui::PlotChartType;
    using gridlock::ui::PlotDataset;
    using gridlock::ui::TimingPlotCanvasWidget;
    using gridlock::ui::TimingPlotterDialog;

    // 1. Empty and single-point Timepoints edge cases.
    const PlotDataset emptyTp = PlotDataset::fromTimepoints({});
    QVERIFY(emptyTp.isEmpty());
    double minY = -1.0, maxY = -1.0, minX = -1.0, maxX = -1.0;
    emptyTp.computeYBounds(minY, maxY);
    emptyTp.computeXBounds(minX, maxX);
    QVERIFY(maxY > minY);
    QVERIFY(maxX > minX);

    TimepointHitEntry singleHit;
    singleHit.displayCode = QStringLiteral("TM-1");
    singleHit.rank = 0;
    singleHit.elapsedMs = 4.25;
    const PlotDataset singleTp = PlotDataset::fromTimepoints({singleHit});
    QCOMPARE(singleTp.series.size(), 1);
    QCOMPARE(singleTp.totalPointCount(), 1);
    singleTp.computeYBounds(minY, maxY);
    QCOMPARE(minY, 0.0);
    QVERIFY(maxY > 4.25);

    // 2. Multi-rank Timepoints summary fallback when hit log is empty.
    TimepointSummary tpSummary;
    tpSummary.displayCode = QStringLiteral("TM-2");
    tpSummary.startTarget = QStringLiteral("solver.cpp:10");
    tpSummary.endTarget = QStringLiteral("solver.cpp:42");
    tpSummary.perRank = {
        RankTimingStats{1.2, 1.0, 1.5, 1.25, 4, 0, 0, false},
        RankTimingStats{2.4, 2.0, 2.8, 2.35, 4, 0, 1, false},
    };
    const PlotDataset summaryDs = PlotDataset::fromTimepoints({}, &tpSummary);
    QCOMPARE(summaryDs.series.size(), 3);
    QVERIFY(summaryDs.isCategorical());
    QCOMPARE(summaryDs.recommendedChartType, PlotChartType::Bar);

    // 3. Caliper report conversion + region filter.
    const auto parsed = gridlock::core::CaliperQueryParser::parseJsonOutput(
        QString::fromUtf8(kSpotJsonFixture));
    const PlotDataset fullCali = PlotDataset::fromCaliperReport(parsed, QStringLiteral("matmul.cali"));
    QVERIFY(!fullCali.isEmpty());
    QVERIFY(fullCali.isCategorical());
    QCOMPARE(fullCali.series.first().categories.size(), 3);

    const PlotDataset filteredCali =
        PlotDataset::fromCaliperReport(parsed, QStringLiteral("matmul.cali"), QStringLiteral("gemm_kernel"));
    QVERIFY(!filteredCali.isEmpty());
    QCOMPARE(filteredCali.series.first().categories.size(), 1);
    QCOMPARE(filteredCali.series.first().categories.first(), QStringLiteral("main/gemm_kernel"));

    // 4. CaliperReportWidget Plot Report button state.
    gridlock::ui::CaliperReportWidget reportWidget;
    QVERIFY(reportWidget.plotReportButton() != nullptr);
    QVERIFY(!reportWidget.plotReportButton()->isEnabled());
    reportWidget.populateFromRawOutput(QString::fromUtf8(kSpotJsonFixture), QStringLiteral("matmul.cali"));
    QVERIFY(reportWidget.plotReportButton()->isEnabled());

    // 5. TimingPlotterDialog window flags + PNG, SVG, and CSV exports.
    TimingPlotterDialog dlg;
    QVERIFY(!dlg.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    dlg.setDataset(fullCali);
    dlg.canvas()->setChartType(PlotChartType::Bar);

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QString pngPath = tmpDir.filePath(QStringLiteral("caliper_plot.png"));
    QString err;
    QVERIFY2(dlg.exportPng(pngPath, 2.0, &err), qPrintable(err));
    QImage loadedPng(pngPath);
    QVERIFY(!loadedPng.isNull());
    QCOMPARE(loadedPng.width(), 2400);
    QCOMPARE(loadedPng.height(), 1440);

    const QString csvPath = tmpDir.filePath(QStringLiteral("caliper_plot.csv"));
    QVERIFY2(dlg.exportCsv(csvPath, &err), qPrintable(err));
    QFile csvFile(csvPath);
    QVERIFY(csvFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString csvText = QString::fromUtf8(csvFile.readAll());
    QVERIFY(csvText.contains(QStringLiteral("Region")));
    QVERIFY(csvText.contains(QStringLiteral("main/gemm_kernel")));
    QVERIFY(csvText.contains(QStringLiteral("0.002517")));

    if (TimingPlotCanvasWidget::isSvgExportAvailable()) {
      const QString svgPath = tmpDir.filePath(QStringLiteral("caliper_plot.svg"));
      QVERIFY2(dlg.exportSvg(svgPath, &err), qPrintable(err));
      QFile svgFile(svgPath);
      QVERIFY(svgFile.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString svgText = QString::fromUtf8(svgFile.readAll());
      QVERIFY(svgText.contains(QStringLiteral("<svg")));
    }
  }

  void testCaliperProfilerFlamegraphTimelineAndCompare() {
    using gridlock::ui::CaliperFlamegraphWidget;
    using gridlock::ui::CaliperProfileModel;
    using gridlock::ui::CaliperProfilerView;
    using gridlock::ui::CaliperRun;
    using gridlock::ui::CaliperTimelineWidget;

    // 1. Parse aggregate Spot JSON -> Flamegraph frames with exclusive time and % of total.
    const CaliperRun aggRun = CaliperProfileModel::parseFromRawOutput(
        QString::fromUtf8(kSpotJsonFixture), QStringLiteral("/tmp/clang.cali"), QStringLiteral("clang"));
    QVERIFY(!aggRun.isEmpty());
    QVERIFY(!aggRun.hasTimestamps);
    QVERIFY(aggRun.metadata.contains(QStringLiteral("cali.caliper.version")));

    const auto frames = CaliperProfileModel::buildFlamegraphFrames(aggRun);
    QVERIFY(frames.size() >= 3);
    bool sawGemm = false;
    bool sawMain = false;
    for (const auto& f : frames) {
      if (f.path == QLatin1String("main/gemm_kernel")) {
        sawGemm = true;
        QVERIFY(f.inclusiveMs > 2.4 && f.inclusiveMs < 2.6);
        QVERIFY(f.pctOfTotal > 0.0 && f.pctOfTotal <= 100.0);
        QVERIFY(f.pctOfParent > 70.0 && f.pctOfParent < 80.0);
      } else if (f.path == QLatin1String("main")) {
        sawMain = true;
        QVERIFY(f.exclusiveMs > 0.0 && f.exclusiveMs < f.inclusiveMs);
      }
    }
    QVERIFY(sawGemm);
    QVERIFY(sawMain);

    // 2. Parse timestamped event-trace JSON -> Swimlane Timeline lanes.
    const CaliperRun traceRun = CaliperProfileModel::parseFromRawOutput(
        QString::fromUtf8(kTraceJsonFixture), QStringLiteral("/tmp/trace.cali"), QStringLiteral("trace"));
    QVERIFY(!traceRun.isEmpty());
    QVERIFY(traceRun.hasTimestamps);
    QCOMPARE(traceRun.spans.size(), 3);

    CaliperTimelineWidget timeline;
    timeline.setRun(traceRun);
    QVERIFY(timeline.hasTimelineData());
    QCOMPARE(timeline.laneCount(), 2);

    // 3. Multi-run comparison delta calculation (matching + single-run-only regions).
    const CaliperRun cmpRun = CaliperProfileModel::parseFromRawOutput(
        QString::fromUtf8(kSpotCompareJsonFixture), QStringLiteral("/tmp/gcc.cali"), QStringLiteral("gcc"));
    const auto cmpRows = CaliperProfileModel::buildComparisonRows({aggRun, cmpRun});
    QVERIFY(cmpRows.size() >= 3);
    bool sawGemmDelta = false;
    bool sawRun2Only = false;
    for (const auto& r : cmpRows) {
      if (r.path == QLatin1String("main/gemm_kernel")) {
        sawGemmDelta = true;
        QVERIFY(r.presentInBaseline && r.presentInCompare);
        QVERIFY(r.deltaMs > 0.4);
        QVERIFY(r.deltaPct > 15.0);
      } else if (r.path == QLatin1String("main/only_in_run2")) {
        sawRun2Only = true;
        QVERIFY(!r.presentInBaseline && r.presentInCompare);
        QCOMPARE(r.baselineMs, 0.0);
        QVERIFY(r.compareMs > 0.4);
      }
    }
    QVERIFY(sawGemmDelta);
    QVERIFY(sawRun2Only);

    // 4. Offscreen renderToImage() and keyboard navigation for Flamegraph and Timeline canvases.
    CaliperFlamegraphWidget flame;
    flame.setRun(aggRun);
    QCOMPARE(flame.focusPolicy(), Qt::StrongFocus);
    QSignalSpy flameSelSpy(&flame, &CaliperFlamegraphWidget::frameSelected);
    QKeyEvent rightEv(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
    QApplication::sendEvent(&flame, &rightEv);
    QApplication::sendEvent(&flame, &rightEv);
    QCOMPARE(flameSelSpy.count(), 2);
    QKeyEvent enterEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(&flame, &enterEv);
    QVERIFY(!flame.currentZoomPath().isEmpty());
    QKeyEvent escEv(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&flame, &escEv);
    QVERIFY(flame.currentZoomPath().isEmpty());
    const QImage flameImg = flame.renderToImage(QSize(800, 400), 2.0);
    QVERIFY(!flameImg.isNull());
    QCOMPARE(flameImg.width(), 1600);
    QCOMPARE(flameImg.height(), 800);

    const QImage timelineImg = timeline.renderToImage(QSize(800, 400), 2.0);
    QVERIFY(!timelineImg.isNull());
    QCOMPARE(timelineImg.width(), 1600);
    QCOMPARE(timelineImg.height(), 800);

    // 5. CaliperReportWidget hosts Timeline & Flamegraph tab and populates CaliperProfilerView.
    gridlock::ui::CaliperReportWidget reportWidget;
    QVERIFY(reportWidget.viewTabs() != nullptr);
    QCOMPARE(reportWidget.viewTabs()->count(), 2);
    QVERIFY(reportWidget.profilerView() != nullptr);
    reportWidget.populateFromRawOutput(QString::fromUtf8(kSpotJsonFixture), QStringLiteral("matmul.cali"));
    QCOMPARE(reportWidget.profilerView()->loadedRuns().size(), 1);
    reportWidget.profilerView()->addComparisonRunData(cmpRun);
    QCOMPARE(reportWidget.profilerView()->loadedRuns().size(), 2);
    QCOMPARE(reportWidget.profilerView()->activeMode(), CaliperProfilerView::ActiveMode::Compare);
    QVERIFY(reportWidget.profilerView()->compareTable()->rowCount() >= 3);
    QVERIFY(reportWidget.profilerView()->metadataTable()->rowCount() >= 4);
  }

  void testAsyncCaliQueryFallbackAndGenerationGuard() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QString shimPath = tmpDir.filePath(QStringLiteral("cali-query"));
    QFile shimFile(shimPath);
    QVERIFY(shimFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
    shimFile.write(
        "#!/bin/sh\n"
        "if [ \"$1\" = \"-q\" ]; then\n"
        "  exit 1\n"
        "fi\n"
        "if [ \"$1\" = \"-t\" ]; then\n"
        "  case \"$2\" in\n"
        "    *slow.cali)\n"
        "      sleep 0.25\n"
        "      printf 'Path  Avg time/rank  Time %%\\n'\n"
        "      printf '----  -------------  ------\\n'\n"
        "      printf 'slow_kernel  0.050000  100.0\\n'\n"
        "      ;;\n"
        "    *)\n"
        "      printf 'Path  Avg time/rank  Time %%\\n'\n"
        "      printf '----  -------------  ------\\n'\n"
        "      printf 'fast_kernel  0.010000  100.0\\n'\n"
        "      ;;\n"
        "  esac\n"
        "  exit 0\n"
        "fi\n"
        "exit 1\n");
    shimFile.close();
    QVERIFY(shimFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                    QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                    QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                    QFileDevice::ExeOther));

    const QString slowFile = tmpDir.filePath(QStringLiteral("slow.cali"));
    const QString fastFile = tmpDir.filePath(QStringLiteral("fast.cali"));
    {
      QFile f1(slowFile);
      QVERIFY(f1.open(QIODevice::WriteOnly));
      f1.write("dummy");
      QFile f2(fastFile);
      QVERIFY(f2.open(QIODevice::WriteOnly));
      f2.write("dummy");
    }

    const QByteArray oldPath = qgetenv("PATH");
    auto restorePath = qScopeGuard([oldPath]() { qputenv("PATH", oldPath); });
    qputenv("PATH", tmpDir.path().toUtf8() + ":" + oldPath);

    gridlock::ui::CaliperProfilerView view;
    view.loadCaliFile(slowFile);
    view.loadCaliFile(fastFile);

    QTRY_COMPARE_WITH_TIMEOUT(view.loadedRuns().size(), 1, 3000);
    QCOMPARE(view.loadedRuns().first().filePath, fastFile);

    // Wait past slow.cali's delay to ensure the stale fallback never overwrites fast.cali.
    QTest::qWait(400);
    QCOMPARE(view.loadedRuns().size(), 1);
    QCOMPARE(view.loadedRuns().first().filePath, fastFile);
  }

  void testDockedCaliperTimelineAndFlamegraphLayoutInvariantsAt1080p() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const bool hadCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto restoreCfg = qScopeGuard([prevCfg, hadCfg]() {
      if (hadCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    });

    gridlock::ui::MainWindow mw;
    mw.resize(1920, 1080);
    mw.show();
    QApplication::processEvents();

    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    QVERIFY(bottomTabs != nullptr);
    mw.setBottomTabVisibleByName(QStringLiteral("CaliperReportWidget"), QStringLiteral("MPI"), true);
    auto* caliper = mw.caliperReportWidget();
    QVERIFY(caliper != nullptr);
    mw.activateBottomTab(caliper);
    caliper->populateFromRawOutput(QString::fromUtf8(kTraceJsonFixture), QStringLiteral("trace.cali"));
    caliper->viewTabs()->setCurrentIndex(1);
    QApplication::processEvents();
    QTest::qWait(50);

    auto* profView = caliper->profilerView();
    QVERIFY(profView != nullptr);
    QVERIFY2(caliper->isVisible(), "CaliperReportWidget must be visible in BottomConsoleTabs");
    QVERIFY2(profView->isVisible(), "CaliperProfilerView must be visible on Timeline & Flamegraph tab");
    auto* flame = profView->flamegraphWidget();
    auto* timeline = profView->timelineWidget();
    QVERIFY(flame != nullptr && timeline != nullptr);

    const int dockBodyH = caliper->height();
    const QRect flameInCaliper(flame->mapTo(caliper, QPoint(0, 0)), flame->size());
    const int visibleFlameH = flameInCaliper.intersected(caliper->rect()).height();
    const int stackedChromeH = flameInCaliper.top();
    const int minUsableH = 6 * flame->fontMetrics().height();
    auto* profSplitter = profView->findChild<QWidget*>(QStringLiteral("caliperProfSplitter"));
    auto* profToolbar = profView->findChild<QWidget*>(QStringLiteral("caliperProfToolbar"));
    qInfo() << "[Caliper1080p] dockBodyH=" << dockBodyH
            << "viewTabsH=" << caliper->viewTabs()->height()
            << "profViewH=" << profView->height()
            << "profToolbarH=" << (profToolbar ? profToolbar->height() : -1)
            << "profSplitterH=" << (profSplitter ? profSplitter->height() : -1)
            << "viewStackH=" << (flame->parentWidget() ? flame->parentWidget()->height() : -1)
            << "stackedChromeH=" << stackedChromeH
            << "flameRawH=" << flame->height()
            << "visibleFlameH=" << visibleFlameH
            << "pct=" << (dockBodyH > 0 ? (100.0 * visibleFlameH / dockBodyH) : 0.0)
            << "minUsableH=" << minUsableH;

    QVERIFY2(visibleFlameH >= minUsableH,
             qPrintable(QStringLiteral("Docked Flamegraph visible canvas too short: %1 < %2 (6x font height, dockBodyH=%3, chromeH=%4)")
                            .arg(visibleFlameH).arg(minUsableH).arg(dockBodyH).arg(stackedChromeH)));
    QVERIFY2(visibleFlameH > stackedChromeH,
             qPrintable(QStringLiteral("Docked Flamegraph visible canvas (%1) must exceed stacked chrome height (%2) in dock body (%3)")
                            .arg(visibleFlameH).arg(stackedChromeH).arg(dockBodyH)));

    // Verify visible toolbar controls in CaliperProfilerView do not overlap each other.
    QList<QWidget*> visibleControls;
    for (QPushButton* btn : profView->findChildren<QPushButton*>()) {
      if (!btn || !btn->isVisibleTo(profView)) continue;
      if (btn->objectName().startsWith(QStringLiteral("caliperProf"))) {
        visibleControls.append(btn);
      }
    }
    QVERIFY(visibleControls.size() >= 6);
    for (int i = 0; i < visibleControls.size(); ++i) {
      const QRect ri(visibleControls[i]->mapTo(profView, QPoint(0, 0)), visibleControls[i]->size());
      QVERIFY2(ri.width() > 0 && ri.height() > 0, qPrintable(visibleControls[i]->objectName()));
      for (int j = i + 1; j < visibleControls.size(); ++j) {
        const QRect rj(visibleControls[j]->mapTo(profView, QPoint(0, 0)), visibleControls[j]->size());
        QVERIFY2(!ri.intersects(rj),
                 qPrintable(QStringLiteral("Toolbar controls overlap: %1 and %2")
                                .arg(visibleControls[i]->objectName(), visibleControls[j]->objectName())));
      }
    }

    // Switch to Timeline mode and verify Timeline canvas also receives usable docked height.
    profView->setActiveMode(gridlock::ui::CaliperProfilerView::ActiveMode::Timeline);
    QApplication::processEvents();
    QTest::qWait(30);
    const QRect timelineInCaliper(timeline->mapTo(caliper, QPoint(0, 0)), timeline->size());
    const int visibleTimelineH = timelineInCaliper.intersected(caliper->rect()).height();
    const int timelineChromeH = timelineInCaliper.top();
    const int timelineMinH = 6 * timeline->fontMetrics().height();
    qInfo() << "[Caliper1080p] timelineRawH=" << timeline->height()
            << "visibleTimelineH=" << visibleTimelineH
            << "timelineChromeH=" << timelineChromeH
            << "timelineMinH=" << timelineMinH;
    QVERIFY2(visibleTimelineH >= timelineMinH,
             qPrintable(QStringLiteral("Docked Timeline visible canvas too short: %1 < %2")
                            .arg(visibleTimelineH).arg(timelineMinH)));
    QVERIFY2(visibleTimelineH > timelineChromeH,
             qPrintable(QStringLiteral("Docked Timeline visible canvas (%1) must exceed chrome height (%2)")
                            .arg(visibleTimelineH).arg(timelineChromeH)));

    // Verify popped-out / standalone mode renders full-featured with generous canvas height.
    gridlock::ui::CaliperReportWidget floating;
    floating.resize(960, 620);
    floating.show();
    floating.populateFromRawOutput(QString::fromUtf8(kTraceJsonFixture), QStringLiteral("trace.cali"));
    floating.viewTabs()->setCurrentIndex(1);
    QApplication::processEvents();
    QTest::qWait(30);
    auto* floatFlame = floating.profilerView()->flamegraphWidget();
    QVERIFY(floatFlame != nullptr);
    QVERIFY2(floatFlame->height() >= 10 * floatFlame->fontMetrics().height(),
             qPrintable(QStringLiteral("Floating Flamegraph canvas too short: %1").arg(floatFlame->height())));
    floating.hide();
    mw.hide();
  }
};

QTEST_MAIN(TestCaliperReportWidget)
#include "test_caliper_report_widget.moc"
