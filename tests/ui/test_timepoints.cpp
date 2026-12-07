/**
 * @file test_timepoints.cpp
 * @brief Unit and offscreen Qt6 UI tests for Execution Control Center Timepoints:
 *        paired Start -> End per-rank timing, min/max/avg/skew statistics, unmatched-start
 *        warnings, non-stopping defaults, AnchorStore inline lenses, EventPointEditorDialog,
 *        and ExecutionControlDock Timing Metrics table + Reset Stats.
 */

#include "core/editor/BufferEngine.hpp"
#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/execution_control/TimepointTracker.hpp"
#include "ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "ui/docks/ExecutionControlDock.hpp"
#include "ui/views/editor/EventPointVisuals.hpp"

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QtTest/QtTest>

#include <chrono>
#include <cmath>
#include <memory>

namespace {

using namespace gridlock::core::execution;
using gridlock::core::editor::AnchorCategory;
using gridlock::core::editor::BufferEngine;
using gridlock::ui::EventPointEditorDialog;
using gridlock::ui::ExecutionControlDock;

class TimepointsTests : public QObject {
  Q_OBJECT

 private slots:
  void testPairedStartEndTimingSkewAndInlineLens() {
    EventPointRegistry reg;
    EventPointSpec spec;
    spec.type = EventPointType::Timepoint;
    spec.file = QStringLiteral("solver.cpp");
    spec.line = 112;
    spec.endFile = QStringLiteral("solver.cpp");
    spec.endLine = 189;
    spec.endTarget = QStringLiteral("solver.cpp:189");
    spec.showInlineLens = true;
    const uint64_t tpId = reg.addEventPoint(spec);
    QVERIFY(tpId != 0);

    const auto stored = reg.eventPoint(tpId);
    QVERIFY(stored.has_value());
    QVERIFY(stored->displayCode.startsWith(QStringLiteral("TM-")));
    QCOMPARE(stored->effectiveTargetLabel(), QStringLiteral("All \u2022 solver.cpp:112 -> :189"));
    QCOMPARE(stored->effectiveTargetTooltip(),
             QStringLiteral("All \u2022 solver.cpp:112 -> All \u2022 solver.cpp:189"));
    QVERIFY(!stored->hasSuspendAction());

    // Verify JSON & TOML serialization round-trip.
    EventPointRegistry jsonReg;
    QVERIFY(jsonReg.importFromJson(reg.exportToJson(QStringLiteral("tp")), true));
    const auto jTp = jsonReg.eventPoint(tpId);
    QVERIFY(jTp.has_value());
    QCOMPARE(jTp->type, EventPointType::Timepoint);
    QCOMPARE(jTp->endTarget, QStringLiteral("solver.cpp:189"));
    QCOMPARE(jTp->endLine, 189);
    QVERIFY(jTp->showInlineLens);

    EventPointRegistry tomlReg;
    QVERIFY(tomlReg.importFromToml(reg.exportToToml(QStringLiteral("tp")), true));
    const auto tTp = tomlReg.eventPoint(tpId);
    QVERIFY(tTp.has_value());
    QCOMPARE(tTp->type, EventPointType::Timepoint);
    QCOMPARE(tTp->endTarget, QStringLiteral("solver.cpp:189"));

    // Paired Start -> End timing across ranks with repeated iterations.
    TimepointTracker tracker;
    const auto t0 = TimepointTracker::Clock::now();
    auto atMs = [&](int ms) { return t0 + std::chrono::milliseconds(ms); };

    // Rank 0: 10 ms, 12 ms, 14 ms (avg = 12 ms, last = 14 ms)
    tracker.recordStartHit(tpId, 0, atMs(0));
    QCOMPARE(*tracker.recordEndHit(tpId, 0, atMs(10)), 10.0);
    tracker.recordStartHit(tpId, 0, atMs(20));
    QCOMPARE(*tracker.recordEndHit(tpId, 0, atMs(32)), 12.0);
    tracker.recordStartHit(tpId, 0, atMs(50));
    QCOMPARE(*tracker.recordEndHit(tpId, 0, atMs(64)), 14.0);

    // Rank 5: 20 ms, 24 ms (avg = 22 ms, last = 24 ms)
    tracker.recordStartHit(tpId, 5, atMs(0));
    QCOMPARE(*tracker.recordEndHit(tpId, 5, atMs(20)), 20.0);
    tracker.recordStartHit(tpId, 5, atMs(30));
    QCOMPARE(*tracker.recordEndHit(tpId, 5, atMs(54)), 24.0);

    // Rank 2: unmatched re-entry warning
    tracker.recordStartHit(tpId, 2, atMs(100));
    tracker.recordStartHit(tpId, 2, atMs(105));

    const TimepointSummary sum = tracker.summary(tpId, &reg);
    QCOMPARE(sum.totalSamples, uint64_t{5});
    QCOMPARE(sum.minMs, 10.0);
    QCOMPARE(sum.maxMs, 24.0);
    QCOMPARE(sum.avgMs, 16.0);
    QVERIFY(std::abs(sum.skewPct - 87.5) < 0.01);
    QVERIFY(!sum.warnings.isEmpty());

    // Inline AnchorStore virtual-text lens at End target line.
    BufferEngine buf("line0\nline1\nline2\n");
    const auto aid = TimepointTracker::applyInlineLens(buf, 2, sum);
    QVERIFY(aid != gridlock::core::editor::kInvalidAnchorId);
    const auto extmarks = buf.anchors().by_category(AnchorCategory::Extmark);
    QCOMPARE(extmarks.size(), size_t{1});
    const QString virt = QString::fromStdString(extmarks[0].virt_text);
    QVERIFY(virt.contains(QStringLiteral("avg 16.0 ms")));
    QVERIFY(virt.contains(QStringLiteral("r0: 12.0 ms")));
    QVERIFY(virt.contains(QStringLiteral("r5: 22.0 ms")));
    TimepointTracker::clearInlineLenses(buf);
    QVERIFY(buf.anchors().by_category(AnchorCategory::Extmark).empty());
  }

  void testTimepointDialogNonStoppingDefaultAndPreview() {
    EventPointRegistry reg;
    EventPointEditorDialog dlg(&reg);
    dlg.setEventType(EventPointType::Timepoint);
    QVERIFY(!dlg.isActionChecked(EventActionKind::Suspend));

    QVERIFY(dlg.timepointStartEdit() != nullptr);
    QVERIFY(dlg.timepointEndEdit() != nullptr);
    dlg.timepointStartEdit()->setText(QStringLiteral("solver.cpp:112"));
    dlg.timepointEndEdit()->setText(QStringLiteral("solver.cpp:189"));
    QCoreApplication::processEvents();

    QVERIFY(dlg.previewHeadlineText().contains(QStringLiteral("Timepoint")));
    QVERIFY(dlg.previewHeadlineText().contains(QStringLiteral("All \u2022 solver.cpp:112 -> :189")));

    dlg.accept();
    QVERIFY(dlg.createdEventPointId() != 0);
    const auto created = reg.eventPoint(dlg.createdEventPointId());
    QVERIFY(created.has_value());
    QCOMPARE(created->type, EventPointType::Timepoint);
    QCOMPARE(created->file, QStringLiteral("solver.cpp"));
    QCOMPARE(created->line, 112);
    QCOMPARE(created->endFile, QStringLiteral("solver.cpp"));
    QCOMPARE(created->endLine, 189);
    QVERIFY(created->showInlineLens);
    QVERIFY(!created->hasSuspendAction());
  }

  void testTimepointIntervalFormattingCrossFileAndPending() {
    EventPointRegistry reg;

    EventPointSpec sameFile;
    sameFile.type = EventPointType::Timepoint;
    sameFile.file = QStringLiteral("/tmp/project/inspection_demo.cpp");
    sameFile.line = 15;
    sameFile.endFile = QStringLiteral("/tmp/project/inspection_demo.cpp");
    sameFile.endLine = 22;
    // Even if target was pre-populated with only T0, effectiveTargetLabel must render T0 -> T1.
    sameFile.target = QStringLiteral("inspection_demo.cpp:15");
    const uint64_t idSame = reg.addEventPoint(sameFile);
    const auto gotSame = reg.eventPoint(idSame);
    QVERIFY(gotSame.has_value());
    QCOMPARE(gotSame->effectiveTargetLabel(),
             QStringLiteral("All \u2022 inspection_demo.cpp:15 -> :22"));
    QCOMPARE(
        gotSame->effectiveTargetTooltip(),
        QStringLiteral("All \u2022 /tmp/project/inspection_demo.cpp:15 -> All \u2022 /tmp/project/inspection_demo.cpp:22"));

    EventPointSpec crossFile;
    crossFile.type = EventPointType::Timepoint;
    crossFile.file = QStringLiteral("/tmp/project/kernel_a.cpp");
    crossFile.line = 10;
    crossFile.endFile = QStringLiteral("/tmp/project/kernel_b.cpp");
    crossFile.endLine = 44;
    const uint64_t idCross = reg.addEventPoint(crossFile);
    const auto gotCross = reg.eventPoint(idCross);
    QVERIFY(gotCross.has_value());
    QCOMPARE(gotCross->effectiveTargetLabel(),
             QStringLiteral("All \u2022 kernel_a.cpp:10 -> kernel_b.cpp:44"));

    EventPointSpec crossRankFile;
    crossRankFile.type = EventPointType::Timepoint;
    crossRankFile.file = QStringLiteral("/tmp/project/main.cpp");
    crossRankFile.line = 12;
    crossRankFile.startScope = TriggerScope::rankList({1});
    crossRankFile.endFile = QStringLiteral("/tmp/project/bob.cpp");
    crossRankFile.endLine = 2;
    crossRankFile.endScope = TriggerScope::rankList({2});
    const uint64_t idCrossRank = reg.addEventPoint(crossRankFile);
    const auto gotCrossRank = reg.eventPoint(idCrossRank);
    QVERIFY(gotCrossRank.has_value());
    QCOMPARE(gotCrossRank->effectiveTargetLabel(),
             QStringLiteral("Rank 1 \u2022 main.cpp:12 -> Rank 2 \u2022 bob.cpp:2"));

    EventPointSpec pendingEnd;
    pendingEnd.type = EventPointType::Timepoint;
    pendingEnd.file = QStringLiteral("/tmp/project/kernel_a.cpp");
    pendingEnd.line = 7;
    pendingEnd.endLine = 0;
    const uint64_t idPending = reg.addEventPoint(pendingEnd);
    const auto gotPending = reg.eventPoint(idPending);
    QVERIFY(gotPending.has_value());
    QCOMPARE(gotPending->effectiveTargetLabel(),
             QStringLiteral("All \u2022 kernel_a.cpp:7 -> (pending T1)"));
  }

  void testEventPointVisualsShapesAndRankColors() {
    using namespace gridlock::ui;
    QCOMPARE(shapeForEventPointType(EventPointType::SourceBreakpoint), EventPointShape::Circle);
    QCOMPARE(shapeForEventPointType(EventPointType::Timepoint), EventPointShape::Diamond);
    QCOMPARE(shapeForEventPointType(EventPointType::Catchpoint), EventPointShape::Triangle);
    QCOMPARE(shapeForEventPointType(EventPointType::Watchpoint), EventPointShape::RoundedSquare);
    QCOMPARE(shapeForEventPointType(EventPointType::Tracepoint), EventPointShape::Hexagon);

    const auto allStyle = colorStyleForScope(TriggerScope::allRanks());
    QCOMPARE(allStyle.fill, QColor(QStringLiteral("#38BDF8")));
    QCOMPARE(allStyle.border, QColor(QStringLiteral("#F8FAFC")));
    QVERIFY(allStyle.isAllRanks && !allStyle.isSubsetAccent);

    const auto r1Style = colorStyleForScope(TriggerScope::rankList({1}));
    const auto r2Style = colorStyleForScope(TriggerScope::rankList({2}));
    QCOMPARE(r1Style.fill, rankColor(1));
    QCOMPARE(r2Style.fill, rankColor(2));
    QVERIFY(r1Style.fill != r2Style.fill);
    QVERIFY(!r1Style.isSubsetAccent);

    const auto subsetStyle = colorStyleForScope(TriggerScope::rankRange(1, 4));
    QVERIFY(subsetStyle.isSubsetAccent);
    QCOMPARE(subsetStyle.fill, rankColor(1));

    // Render every shape into a non-empty pixmap (both enabled and disabled hollow outlines).
    for (EventPointShape sh : {EventPointShape::Circle, EventPointShape::Diamond,
                               EventPointShape::Triangle, EventPointShape::RoundedSquare,
                               EventPointShape::Hexagon}) {
      const QPixmap pmEnabled = buildEventPointPixmap(sh, r1Style, true, QString(), 18);
      const QPixmap pmDisabled = buildEventPointPixmap(sh, r2Style, false, QString(), 18);
      QVERIFY(!pmEnabled.isNull() && !pmDisabled.isNull());
    }
  }

  void testExecutionControlDockTimepointsCategoryAndMetricsTable() {
    EventPointRegistry reg;
    HitHistoryStore hist;
    EventPointSpec spec;
    spec.type = EventPointType::Timepoint;
    spec.file = QStringLiteral("solver.cpp");
    spec.line = 112;
    spec.endFile = QStringLiteral("solver.cpp");
    spec.endLine = 189;
    spec.endTarget = QStringLiteral("solver.cpp:189");
    const uint64_t tpId = reg.addEventPoint(spec);

    TimepointTracker tracker;
    tracker.setRegistry(&reg);
    tracker.setHitHistoryStore(&hist);
    const auto t0 = TimepointTracker::Clock::now();
    tracker.recordStartHit(tpId, 0, t0);
    (void)tracker.recordEndHit(tpId, 0, t0 + std::chrono::milliseconds(12));
    tracker.recordStartHit(tpId, 1, t0);
    (void)tracker.recordEndHit(tpId, 1, t0 + std::chrono::milliseconds(20));

    ExecutionControlDock dock(&reg, &hist);
    dock.setTimepointTracker(&tracker);
    dock.resize(960, 720);
    dock.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dock));

    QCOMPARE(dock.categoryBadgeCount(ExecutionControlDock::SidebarCategory::Timepoints), 1);
    dock.selectCategory(ExecutionControlDock::SidebarCategory::Timepoints);
    QVERIFY(dock.focusEventPoint(tpId));
    QCoreApplication::processEvents();

    // Target column and detail header display full T0 -> T1 interval.
    QCOMPARE(dock.eventPointsTable()->item(0, 1)->text(),
             QStringLiteral("All \u2022 solver.cpp:112 -> :189"));
    QCOMPARE(dock.detailTargetText(), QStringLiteral("All \u2022 solver.cpp:112 -> :189"));
    QCOMPARE(dock.eventPointsTable()->item(0, 0)->text(), QStringLiteral("\u25C6"));
    QVERIFY(dock.timepointStartLineSpin() != nullptr && dock.timepointEndLineSpin() != nullptr);
    QCOMPARE(dock.timepointStartLineSpin()->value(), 112);
    QCOMPARE(dock.timepointEndLineSpin()->value(), 189);

    QVERIFY(dock.timingMetricsTable() != nullptr);
    QCOMPARE(dock.timingMetricsTable()->rowCount(), 2);
    QCOMPARE(dock.timingMetricsTable()->item(0, 0)->text(), QStringLiteral("0"));
    QCOMPARE(dock.timingMetricsTable()->item(1, 0)->text(), QStringLiteral("1"));
    QVERIFY(dock.timingSummaryLabel()->text().contains(QStringLiteral("Skew:")));

    // Live Interval & Hit Log table and output-stream banner populate on T0 -> T1 hits.
    QVERIFY(dock.timingOutputBannerLabel() != nullptr);
    QVERIFY(dock.timingOutputBannerLabel()->text().contains(QStringLiteral("Hit History")));
    QVERIFY(dock.timingHitLogTable() != nullptr);
    QCOMPARE(dock.timingHitLogTable()->rowCount(), 2);
    QCOMPARE(dock.timingHitLogTable()->item(0, 2)->text(),
             QStringLiteral("All \u2022 solver.cpp:112 -> :189"));

    // Clicking "Open Full Hit History" jumps to Hit History filtered to this TM-* display code.
    QVERIFY(dock.openTimepointHitHistoryButton() != nullptr);
    dock.openTimepointHitHistoryButton()->click();
    QCoreApplication::processEvents();
    QCOMPARE(dock.activeCategory(), ExecutionControlDock::SidebarCategory::HitHistory);
    QVERIFY(dock.hitHistoryFilterEdit()->text().startsWith(QStringLiteral("TM-")));
    QCOMPARE(dock.hitHistoryTable()->rowCount(), 2);
    QVERIFY(dock.hitHistoryTable()->item(0, 4)->text().contains(
        QStringLiteral("All \u2022 solver.cpp:112 -> :189")));

    // Event Points table context menu exposes all expected actions.
    dock.selectCategory(ExecutionControlDock::SidebarCategory::Timepoints);
    std::unique_ptr<QMenu> ctxMenu(dock.createEventPointContextMenu(tpId));
    QVERIFY(ctxMenu != nullptr);
    QStringList actionTexts;
    for (QAction* a : ctxMenu->actions()) {
      if (a && !a->isSeparator()) actionTexts.append(a->text());
    }
    QVERIFY(actionTexts.contains(QStringLiteral("Edit Target / Interval...")));
    QVERIFY(actionTexts.contains(QStringLiteral("Open Timing Metrics")));
    QVERIFY(actionTexts.contains(QStringLiteral("Open Hit History")));
    QVERIFY(actionTexts.contains(QStringLiteral("Delete Event Point")));

    // Clicking Reset Stats clears accumulated metrics and live hit log.
    QVERIFY(dock.openTimingMetricsForEventPoint(tpId));
    QVERIFY(dock.resetTimingStatsButton() != nullptr);
    dock.resetTimingStatsButton()->click();
    QCoreApplication::processEvents();
    QCOMPARE(dock.timingMetricsTable()->rowCount(), 0);
    QCOMPARE(dock.timingHitLogTable()->rowCount(), 0);
  }
};

}  // namespace

int run_timepoints(int argc, char** argv) {
  TimepointsTests tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_timepoints.moc"
