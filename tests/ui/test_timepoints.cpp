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

#include <QApplication>
#include <QtTest/QtTest>

#include <chrono>
#include <cmath>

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
    QCOMPARE(stored->effectiveTargetLabel(), QStringLiteral("solver.cpp:112 -> solver.cpp:189"));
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
    QVERIFY(dlg.previewHeadlineText().contains(QStringLiteral("solver.cpp:112 -> solver.cpp:189")));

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

  void testExecutionControlDockTimepointsCategoryAndMetricsTable() {
    EventPointRegistry reg;
    EventPointSpec spec;
    spec.type = EventPointType::Timepoint;
    spec.file = QStringLiteral("solver.cpp");
    spec.line = 112;
    spec.endFile = QStringLiteral("solver.cpp");
    spec.endLine = 189;
    spec.endTarget = QStringLiteral("solver.cpp:189");
    const uint64_t tpId = reg.addEventPoint(spec);

    TimepointTracker tracker;
    const auto t0 = TimepointTracker::Clock::now();
    tracker.recordStartHit(tpId, 0, t0);
    (void)tracker.recordEndHit(tpId, 0, t0 + std::chrono::milliseconds(12));
    tracker.recordStartHit(tpId, 1, t0);
    (void)tracker.recordEndHit(tpId, 1, t0 + std::chrono::milliseconds(20));

    ExecutionControlDock dock(&reg);
    dock.setTimepointTracker(&tracker);
    dock.resize(960, 720);
    dock.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dock));

    QCOMPARE(dock.categoryBadgeCount(ExecutionControlDock::SidebarCategory::Timepoints), 1);
    dock.selectCategory(ExecutionControlDock::SidebarCategory::Timepoints);
    QVERIFY(dock.focusEventPoint(tpId));
    QCoreApplication::processEvents();

    QVERIFY(dock.timingMetricsTable() != nullptr);
    QCOMPARE(dock.timingMetricsTable()->rowCount(), 2);
    QCOMPARE(dock.timingMetricsTable()->item(0, 0)->text(), QStringLiteral("0"));
    QCOMPARE(dock.timingMetricsTable()->item(1, 0)->text(), QStringLiteral("1"));
    QVERIFY(dock.timingSummaryLabel()->text().contains(QStringLiteral("Skew:")));

    // Clicking Reset Stats clears accumulated metrics.
    QVERIFY(dock.resetTimingStatsButton() != nullptr);
    dock.resetTimingStatsButton()->click();
    QCoreApplication::processEvents();
    QCOMPARE(dock.timingMetricsTable()->rowCount(), 0);
  }
};

}  // namespace

int run_timepoints(int argc, char** argv) {
  TimepointsTests tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_timepoints.moc"
