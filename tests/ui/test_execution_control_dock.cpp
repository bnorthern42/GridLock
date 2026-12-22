/**
 * @file test_execution_control_dock.cpp
 * @brief Offscreen Qt6 widget tests for `ExecutionControlDock` and the gutter breakpoint
 *        popup `"Execution Control Center..."` launcher.
 */

#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
#include "core/execution_control/TimepointTracker.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/docks/ExecutionControlDock.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/EventPointVisuals.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <chrono>
#include <memory>

namespace {

using namespace gridlock::core::execution;
using SidebarCategory = gridlock::ui::ExecutionControlDock::SidebarCategory;

EventPointSpec makeSpec(EventPointType type, const QString& target) {
  EventPointSpec s;
  s.type = type;
  s.target = target;
  s.actions = {EventAction::suspend()};
  switch (type) {
    case EventPointType::SourceBreakpoint:
      s.file = target.section(QLatin1Char(':'), 0, 0);
      s.line = target.section(QLatin1Char(':'), 1, 1).toInt();
      break;
    case EventPointType::SymbolicBreakpoint:
      s.symbol = target;
      s.pending = true;
      break;
    case EventPointType::Watchpoint:
      s.watchExpression = target;
      break;
    case EventPointType::Catchpoint:
      s.catchKind = CatchpointEventKind::CppThrow;
      s.catchFilter = target;
      break;
    case EventPointType::Tracepoint:
      s.symbol = target;
      s.actions = {EventAction::logMessage(QStringLiteral("trace {rank}"))};
      break;
    case EventPointType::MpiEvent:
      s.mpiKind = MpiEventKind::CollectiveMismatch;
      s.mpiSymbolFilter = target;
      break;
    case EventPointType::Timepoint:
      s.symbol = target;
      s.endTarget = target;
      s.actions.clear();
      break;
  }
  return s;
}

}  // namespace

class TestExecutionControlDock : public QObject {
  Q_OBJECT

 private slots:
  void testGutterPopupLauncherOpensDockAndFocusesEventPoint() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    EventPointRegistry::instance().clear();

    const QString srcPath = wsDir.filePath(QStringLiteral("solver.cpp"));
    {
      QFile f(srcPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("#include <mpi.h>\nint main() {\n  int iter = 0;\n  return iter;\n}\n");
    }

    // 1. Verify lightweight gutter popover preserves quick controls and adds "Execution Control Center..."
    {
      gridlock::ui::ConditionalBreakpointDialog pop(QStringLiteral("rank == 0"));
      pop.setTargetLineContext(3, QStringLiteral("int iter = 0;"));
      QPushButton* launchBtn = pop.executionControlCenterButton();
      QVERIFY2(launchBtn != nullptr, "Gutter breakpoint popup must include 'Execution Control Center...' button");
      QVERIFY(launchBtn->text().contains(QStringLiteral("Execution Control Center")));
      QVERIFY(pop.findChild<QPushButton*>(QStringLiteral("removeBreakpointBtn")) != nullptr);
      QVERIFY(pop.findChild<QPushButton*>(QStringLiteral("doneBreakpointBtn")) != nullptr);

      int signalCount = 0;
      connect(&pop, &gridlock::ui::ConditionalBreakpointDialog::openExecutionControlRequested,
              &pop, [&signalCount]() { ++signalCount; });
      launchBtn->click();
      QVERIFY(pop.isOpenExecutionControlRequested());
      QCOMPARE(signalCount, 1);
    }

    // 2. Verify gutter launcher on SourceCodeView opens/raises ExecutionControlDock in MainWindow
    //    and pre-selects the exact event point row!
    gridlock::ui::MainWindow mw;
    mw.resize(1440, 900);
    mw.show();
    QTest::qWait(20);
    EventPointRegistry::instance().clear();

    auto* dock = mw.executionControlDock();
    QVERIFY2(dock != nullptr, "MainWindow must instantiate ExecutionControlDock");
    QVERIFY2(dock->isFloating() && dock->isHidden(),
             "ExecutionControlDock must default to floating popup mode and start hidden on clean startup");
    auto* act = mw.findChild<QAction*>(QStringLiteral("actionExecutionControlCenter"));
    QVERIFY2(act != nullptr, "View menu must register actionExecutionControlCenter (Ctrl+Shift+B)");
    QCOMPARE(act->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B));

    QVERIFY(mw.editorTabManager()->openFile(srcPath));
    auto* sv = mw.editorTabManager()->currentSourceCodeView();
    QVERIFY(sv != nullptr);
    sv->toggleBreakpoint(3);

    // 2b. Verify Ctrl+LeftClick in breakpoint gutter arms T0 (emerald green) and completes T0 -> T1 pair.
    auto* gutter = sv->findChild<gridlock::ui::LineNumberArea*>();
    QVERIFY(gutter != nullptr);
    QCOMPARE(gridlock::ui::SourceCodeView::timepointBubbleColor(), QColor(QStringLiteral("#10B981")));
    QSignalSpy tpStatusSpy(sv, &gridlock::ui::SourceCodeView::timepointStatusMessage);
    const QPoint ptLine1(8, sv->lineCursorRect(1).center().y());
    const QPoint ptLine4(8, sv->lineCursorRect(4).center().y());
    QTest::mouseClick(gutter, Qt::LeftButton, Qt::ControlModifier, ptLine1);
    QApplication::processEvents();
    QVERIFY(sv->isPendingTimepointStartLine(1));
    QVERIFY(sv->gutterMarkerKindForLine(1) == gridlock::ui::GutterMarkerState::TimepointStart);
    QVERIFY(tpStatusSpy.count() >= 1 && tpStatusSpy.last().first().toString().contains(QStringLiteral("T0")));

    QTest::mouseClick(gutter, Qt::LeftButton, Qt::ControlModifier, ptLine4);
    QApplication::processEvents();
    QCOMPARE(sv->pendingTimepointStartLine(), -1);
    QVERIFY(sv->gutterMarkerKindForLine(1) == gridlock::ui::GutterMarkerState::TimepointStart);
    QVERIFY(sv->gutterMarkerKindForLine(4) == gridlock::ui::GutterMarkerState::TimepointEnd);
    EventPointFilter tpFilter;
    tpFilter.type = EventPointType::Timepoint;
    const auto tps = EventPointRegistry::instance().query(tpFilter);
    QVERIFY(!tps.isEmpty());
    QCOMPARE(tps.last().line, 1);
    QCOMPARE(tps.last().endLine, 4);
    QVERIFY(!tps.last().hasSuspendAction());

    // Clicking an existing emerald timepoint bubble clears both endpoints cleanly.
    QTest::mouseClick(gutter, Qt::LeftButton, Qt::NoModifier, ptLine1);
    QApplication::processEvents();
    QVERIFY(!sv->hasTimepointAtLine(1) && !sv->hasTimepointAtLine(4));
    QVERIFY(EventPointRegistry::instance().query(tpFilter).isEmpty());

    sv->openExecutionControlForLine(3);
    QApplication::processEvents();

    QVERIFY2(!dock->isHidden(), "ExecutionControlDock must open when launched from gutter");
    QCOMPARE(dock->activeCategory(), SidebarCategory::Breakpoints);
    QVERIFY(dock->selectedEventPointId() > 0);
    QCOMPARE(dock->detailTargetText(), QStringLiteral("solver.cpp:3"));

    if (const QByteArray snapPath = qgetenv("GRIDLOCK_CAPTURE_EXEC_CENTER_PNG"); !snapPath.isEmpty()) {
      mw.resize(1600, 960);
      dock->setFloating(true);
      dock->resize(920, 740);
      dock->move(mw.geometry().center() - QPoint(460, 370));
      dock->setBackendAndRankSummary(DebuggerBackendKind::GdbMi3, 8);
      QApplication::processEvents();
      QTest::qWait(30);
      QPixmap px = mw.grab();
      if (!dock->isHidden()) {
        QPainter p(&px);
        p.drawPixmap(dock->pos() - mw.pos(), dock->grab());
      }
      QVERIFY(px.save(QString::fromUtf8(snapPath), "PNG"));
    }
  }

  void testLiveFilterBarAndBottomPropertiesTabs() {
    EventPointRegistry reg;
    gridlock::ui::ExecutionControlDock dock(&reg);
    dock.setBackendAndRankSummary(DebuggerBackendKind::GdbMi3, 8);
    dock.resize(980, 720);
    dock.show();

    auto bpMain = makeSpec(EventPointType::SourceBreakpoint, QStringLiteral("main.cpp:18"));
    bpMain.condition = QStringLiteral("rank == 0 && iteration > 100");
    bpMain.hitPolicy = HitPolicy::everyNth(10);
    bpMain.scope = TriggerScope::allRanks();
    bpMain.hitCount = 24;
    bpMain.actions = {
        EventAction::logMessage(QStringLiteral("step={iteration}")),
        EventAction::createCheckpoint(QStringLiteral("iter-ckpt")),
        EventAction::suspend(SuspendScope::AllRanks),
    };
    const uint64_t idMain = reg.addEventPoint(bpMain);

    auto bpSolver = makeSpec(EventPointType::SourceBreakpoint, QStringLiteral("solver.cpp:248"));
    bpSolver.scope = TriggerScope::rankRange(0, 7);
    bpSolver.hitCount = 12;
    reg.addEventPoint(bpSolver);

    QCOMPARE(dock.footerBackendText(), QStringLiteral("GDB/MI3"));
    QVERIFY(dock.footerSummaryText().contains(QStringLiteral("2 event points")));
    QVERIFY(dock.footerSummaryText().contains(QStringLiteral("8 ranks")));

    // Live filter bar ("Filter by location, type, rank...")
    QVERIFY(dock.filterEdit() != nullptr);
    QCOMPARE(dock.filterEdit()->placeholderText(), QStringLiteral("Filter by location, type, rank..."));
    dock.setFilterText(QStringLiteral("0-7"));
    QCOMPARE(dock.eventPointsTable()->rowCount(), 1);
    QCOMPARE(dock.eventPointsTable()->item(0, 1)->text(), QStringLiteral("solver.cpp:248"));

    dock.setFilterText(QStringLiteral("solver.cpp"));
    QCOMPARE(dock.eventPointsTable()->rowCount(), 1);

    dock.setFilterText(QString());
    QCOMPARE(dock.eventPointsTable()->rowCount(), 2);

    // Selecting `main.cpp:18` populates the 5-tab properties card (`General`, `Conditions`, `Scope`, `Actions`, `Dependencies`)
    QVERIFY(dock.focusEventPoint(idMain));
    QCOMPARE(dock.detailTargetText(), QStringLiteral("main.cpp:18"));
    QVERIFY(dock.detailDisplayCode().startsWith(QStringLiteral("BP-")));
    QCOMPARE(dock.detailConditionText(), QStringLiteral("rank == 0 && iteration > 100"));

    QTabWidget* tabs = dock.detailTabs();
    QVERIFY(tabs != nullptr);
    QCOMPARE(tabs->count(), 6);
    QCOMPARE(tabs->tabText(0), QStringLiteral("General"));
    QCOMPARE(tabs->tabText(1), QStringLiteral("Conditions"));
    QCOMPARE(tabs->tabText(2), QStringLiteral("Scope"));
    QCOMPARE(tabs->tabText(3), QStringLiteral("Actions"));
    QCOMPARE(tabs->tabText(4), QStringLiteral("Dependencies"));

    const QStringList pills = dock.configuredActionLabels();
    QVERIFY(pills.contains(QStringLiteral("Log")));
    QVERIFY(pills.contains(QStringLiteral("Checkpoint")));
    QVERIFY(pills.contains(QStringLiteral("Suspend")));
  }

  void testTimepointGutterContextMenusAndOutputMirroring() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    EventPointRegistry::instance().clear();
    HitHistoryStore::instance().clear();
    TimepointTracker::instance().resetAll();

    const QString srcPath = wsDir.filePath(QStringLiteral("inspection_demo.cpp"));
    {
      QFile f(srcPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      QByteArray body;
      for (int i = 1; i <= 26; ++i) {
        body += "int line_" + QByteArray::number(i) + " = " + QByteArray::number(i) + ";\n";
      }
      f.write(body);
    }

    gridlock::ui::MainWindow mw;
    mw.resize(1440, 900);
    mw.show();
    QTest::qWait(20);
    EventPointRegistry::instance().clear();

    QVERIFY(mw.editorTabManager()->openFile(srcPath));
    auto* sv = mw.editorTabManager()->currentSourceCodeView();
    QVERIFY(sv != nullptr);

    // 1. Ctrl+Right-Click menu arms T0 on line 15, then enables and triggers T1 on line 22.
    {
      std::unique_ptr<QMenu> menu15(sv->createTimepointLogpointContextMenuAtLine(15));
      QVERIFY(menu15 != nullptr);
      QAction* setStartAct = nullptr;
      QAction* setEndAct = nullptr;
      QAction* logAct = nullptr;
      QAction* openLogAct = nullptr;
      QAction* clearAct = nullptr;
      for (QAction* a : menu15->actions()) {
        if (!a || a->isSeparator()) continue;
        if (a->text().contains(QStringLiteral("Set Timepoint Start"))) setStartAct = a;
        if (a->text().contains(QStringLiteral("Set Timepoint End"))) setEndAct = a;
        if (a->text().contains(QStringLiteral("Logpoint Message"))) logAct = a;
        if (a->text().contains(QStringLiteral("Open Timing Metrics"))) openLogAct = a;
        if (a->text().contains(QStringLiteral("Clear Timepoint"))) clearAct = a;
      }
      QVERIFY(setStartAct && setEndAct && logAct && openLogAct && clearAct);
      QVERIFY(!setEndAct->isEnabled());
      QVERIFY(!clearAct->isEnabled());
      setStartAct->trigger();
    }
    QVERIFY(sv->isPendingTimepointStartLine(15));

    {
      std::unique_ptr<QMenu> menu22(sv->createTimepointLogpointContextMenuAtLine(22));
      QAction* setEndAct = nullptr;
      for (QAction* a : menu22->actions()) {
        if (a && a->text().contains(QStringLiteral("Set Timepoint End"))) setEndAct = a;
      }
      QVERIFY(setEndAct != nullptr && setEndAct->isEnabled());
      setEndAct->trigger();
    }
    QCOMPARE(sv->pendingTimepointStartLine(), -1);
    QVERIFY(sv->hasTimepointAtLine(15));
    QVERIFY(sv->hasTimepointAtLine(22));
    const uint64_t tpId = sv->timepointIdAtLine(15);
    QVERIFY(tpId != 0);
    QCOMPARE(sv->timepointIdAtLine(22), tpId);

    // 2. Normal right-click on an emerald timepoint bubble and dismissing preserves T0 -> T1 intact.
    {
      std::unique_ptr<QMenu> nonDestructive(sv->createGutterTimepointOrLogpointMenuAtLine(15));
      QVERIFY(nonDestructive != nullptr && !nonDestructive->isEmpty());
      // Dismiss without triggering any action.
    }
    QVERIFY(sv->hasTimepointAtLine(15));
    QVERIFY(sv->hasTimepointAtLine(22));
    QVERIFY(EventPointRegistry::instance().eventPoint(tpId).has_value());

    // 3. ExecutionControlDock displays full "All • inspection_demo.cpp:15 -> :22" interval.
    auto* dock = mw.executionControlDock();
    QVERIFY(dock != nullptr);
    dock->selectCategory(SidebarCategory::Timepoints);
    QVERIFY(dock->focusEventPoint(tpId));
    QCOMPARE(dock->eventPointsTable()->item(0, 1)->text(),
             QStringLiteral("All \u2022 inspection_demo.cpp:15 -> :22"));
    QCOMPARE(dock->detailTargetText(), QStringLiteral("All \u2022 inspection_demo.cpp:15 -> :22"));

    // 4. Recording a T0 -> T1 interval hit populates Timing Metrics, Hit History, and Program Output.
    const auto t0 = TimepointTracker::Clock::now();
    TimepointTracker::instance().recordStartHit(tpId, 0, t0);
    const auto elapsed =
        TimepointTracker::instance().recordEndHit(tpId, 0, t0 + std::chrono::microseconds(450));
    QVERIFY(elapsed.has_value());
    QApplication::processEvents();

    QCOMPARE(dock->timingHitLogTable()->rowCount(), 1);
    QVERIFY(!HitHistoryStore::instance().recordsForEventPoint(tpId).isEmpty());
    auto* outputView = mw.findChild<QPlainTextEdit*>(QStringLiteral("programOutputView"));
    QVERIFY(outputView != nullptr);
    QVERIFY2(outputView->toPlainText().contains(QStringLiteral("inspection_demo.cpp:15 -> :22")),
             qPrintable(outputView->toPlainText()));
  }

  void testDynamicGutterSizingPreferencesAndCrossRankFilePairing() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.setGutterWidthBoundsPx(28, 72);
    EventPointRegistry::instance().clear();
    HitHistoryStore::instance().clear();
    TimepointTracker::instance().resetAll();

    const QString mainPath = wsDir.filePath(QStringLiteral("main.cpp"));
    const QString bobPath = wsDir.filePath(QStringLiteral("bob.cpp"));
    for (const QString& p : {mainPath, bobPath}) {
      QFile f(p);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      QByteArray body;
      for (int i = 1; i <= 20; ++i) {
        body += "int v" + QByteArray::number(i) + " = " + QByteArray::number(i) + ";\n";
      }
      f.write(body);
    }

    gridlock::ui::SourceCodeView mainView;
    mainView.resize(640, 480);
    mainView.setCurrentFile(mainPath);
    {
      QFile f(mainPath);
      QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
      mainView.setPlainText(QString::fromUtf8(f.readAll()));
    }
    QCOMPARE(mainView.gutterIconLaneWidth(), 28);

    // 1. Stacking 3 event points on line 10 grows gutter width; removing 2 shrinks it back.
    EventPointSpec ep1;
    ep1.type = EventPointType::SourceBreakpoint;
    ep1.file = mainPath;
    ep1.line = 10;
    ep1.scope = TriggerScope::allRanks();
    const uint64_t id1 = EventPointRegistry::instance().addEventPoint(ep1);

    EventPointSpec ep2;
    ep2.type = EventPointType::Catchpoint;
    ep2.file = mainPath;
    ep2.line = 10;
    ep2.scope = TriggerScope::rankList({1});
    const uint64_t id2 = EventPointRegistry::instance().addEventPoint(ep2);

    EventPointSpec ep3;
    ep3.type = EventPointType::Tracepoint;
    ep3.file = mainPath;
    ep3.line = 10;
    ep3.scope = TriggerScope::rankList({2});
    const uint64_t id3 = EventPointRegistry::instance().addEventPoint(ep3);
    QApplication::processEvents();

    QCOMPARE(mainView.maxGutterMarkersOnAnyLine(), 3);
    const int grownWidth = mainView.gutterIconLaneWidth();
    QVERIFY2(grownWidth > 28 && grownWidth <= 72, qPrintable(QString::number(grownWidth)));

    // Verify overflow +N badge and multi-line tooltip when capped below required width.
    cfg.setGutterWidthBoundsPx(28, 42);
    mainView.reloadStyle();
    QCOMPARE(mainView.gutterIconLaneWidth(), 42);
    QPixmap scratchPm(60, 24);
    scratchPm.fill(Qt::transparent);
    QPainter p(&scratchPm);
    const int overflow = gridlock::ui::paintGutterEventMarkerRow(
        p, mainView.gutterEventMarkersForLine(10), 42, 12.0, mainView.font());
    p.end();
    QVERIFY2(overflow > 0, "Overflowing 3 markers into 42px lane must collapse into +N badge");
    const QString multiTip = mainView.gutterTooltipForLine(10);
    QVERIFY(multiTip.contains(QStringLiteral("3 event points")));

    // Removing 2 of the 3 markers shrinks gutter width back to gutterMinWidthPx.
    cfg.setGutterWidthBoundsPx(28, 72);
    QVERIFY(EventPointRegistry::instance().removeEventPoint(id2));
    QVERIFY(EventPointRegistry::instance().removeEventPoint(id3));
    QApplication::processEvents();
    QCOMPARE(mainView.maxGutterMarkersOnAnyLine(), 1);
    QCOMPARE(mainView.gutterIconLaneWidth(), 28);
    (void)EventPointRegistry::instance().removeEventPoint(id1);

    // 2. PreferencesDialog persists custom min/max gutter widths cleanly.
    {
      gridlock::ui::PreferencesDialog prefs;
      auto* minSpin = prefs.findChild<QSpinBox*>(QStringLiteral("gutterMinWidthSpin"));
      auto* maxSpin = prefs.findChild<QSpinBox*>(QStringLiteral("gutterMaxWidthSpin"));
      QVERIFY(minSpin != nullptr && maxSpin != nullptr);
      minSpin->setValue(36);
      maxSpin->setValue(96);
      prefs.apply();
      QCOMPARE(cfg.gutterMinWidthPx(), 36);
      QCOMPARE(cfg.gutterMaxWidthPx(), 96);
    }
    cfg.setGutterWidthBoundsPx(28, 72);

    // 3. Cross-rank, cross-file timepoint pairing across two SourceCodeView tabs:
    //    Rank 1 • main.cpp:12 -> Rank 2 • bob.cpp:2
    gridlock::ui::SourceCodeView bobView;
    bobView.resize(640, 480);
    bobView.setCurrentFile(bobPath);
    {
      QFile f(bobPath);
      QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
      bobView.setPlainText(QString::fromUtf8(f.readAll()));
    }

    mainView.setActiveFocusRank(1);
    mainView.handleTimepointGutterCtrlClick(12);
    QVERIFY(mainView.isPendingTimepointStartLine(12));
    QVERIFY(bobView.hasAnyPendingTimepointStart());

    bobView.setActiveFocusRank(2);
    bobView.handleTimepointGutterCtrlClick(2);
    QVERIFY(!mainView.hasAnyPendingTimepointStart());

    const uint64_t tpId = mainView.timepointIdAtLine(12);
    QVERIFY(tpId != 0);
    QCOMPARE(bobView.timepointIdAtLine(2), tpId);

    const auto spec = EventPointRegistry::instance().eventPoint(tpId);
    QVERIFY(spec.has_value());
    QCOMPARE(spec->effectiveTargetLabel(),
             QStringLiteral("Rank 1 \u2022 main.cpp:12 -> Rank 2 \u2022 bob.cpp:2"));

    // Verify T0 diamond is colored by Rank 1 and T1 diamond by Rank 2.
    const auto t0Markers = mainView.gutterEventMarkersForLine(12);
    const auto t1Markers = bobView.gutterEventMarkersForLine(2);
    QCOMPARE(t0Markers.size(), 1);
    QCOMPARE(t1Markers.size(), 1);
    QCOMPARE(gridlock::ui::colorStyleForScope(t0Markers[0].scope).fill, gridlock::ui::rankColor(1));
    QCOMPARE(gridlock::ui::colorStyleForScope(t1Markers[0].scope).fill, gridlock::ui::rankColor(2));

    // Verify Rank 1 T0 -> Rank 2 T1 computes Δt in Timing Metrics and Hit History.
    const auto tStart = TimepointTracker::Clock::now();
    TimepointTracker::instance().recordStartHit(tpId, 1, tStart);
    const auto dtMs =
        TimepointTracker::instance().recordEndHit(tpId, 2, tStart + std::chrono::microseconds(215));
    QVERIFY(dtMs.has_value());
    const auto log = TimepointTracker::instance().hitLog(tpId);
    QCOMPARE(log.size(), 1);
    QVERIFY(log[0].formattedLine.contains(QStringLiteral("Rank 1 (main.cpp:12) -> Rank 2 (bob.cpp:2)")));
  }

  void testFloatingPopupResizableAndVerticalSplitterTableHeight() {
    EventPointRegistry reg;
    for (int i = 0; i < 5; ++i) {
      EventPointSpec tp;
      tp.type = EventPointType::Timepoint;
      tp.file = QStringLiteral("/ws/mfemSolver.cpp");
      tp.line = 10 + i * 10;
      tp.endFile = tp.file;
      tp.endLine = 15 + i * 10;
      tp.endTarget = QStringLiteral("mfemSolver.cpp:%1").arg(tp.endLine);
      (void)reg.addEventPoint(std::move(tp));
    }

    gridlock::ui::ExecutionControlDock dock(&reg);
    dock.setFloating(true);
    dock.resize(960, 660);
    dock.show();
    QCoreApplication::processEvents();

    QVERIFY(dock.minimumWidth() < dock.maximumWidth());
    QVERIFY(dock.minimumHeight() < dock.maximumHeight());
    QVERIFY(dock.sizeGrip() != nullptr);
    QVERIFY(dock.sizeGrip()->isVisible());

    QSplitter* splitter = dock.eventPointsSplitter();
    QVERIFY(splitter != nullptr);
    QCOMPARE(splitter->orientation(), Qt::Vertical);
    QVERIFY(!splitter->childrenCollapsible());
    QCOMPARE(splitter->count(), 2);

    dock.selectCategory(SidebarCategory::Timepoints);
    QCoreApplication::processEvents();
    QCOMPARE(dock.activePageHeading(), QStringLiteral("Event Points: Timepoints"));
    dock.selectCategory(SidebarCategory::Catchpoints);
    QCoreApplication::processEvents();
    QCOMPARE(dock.activePageHeading(), QStringLiteral("Event Points: Catchpoints"));
    dock.selectCategory(SidebarCategory::Watchpoints);
    QCoreApplication::processEvents();
    QCOMPARE(dock.activePageHeading(), QStringLiteral("Event Points: Watchpoints"));
    dock.selectCategory(SidebarCategory::Timepoints);
    QCoreApplication::processEvents();
    QTableWidget* table = dock.eventPointsTable();
    QVERIFY(table != nullptr);
    QCOMPARE(table->rowCount(), 5);
    const int rowH = (std::max)(table->verticalHeader()->defaultSectionSize(), table->fontMetrics().height());
    const int headerH = table->horizontalHeader()->isVisible() ? table->horizontalHeader()->height() : 0;
    const int minTableH = headerH + rowH * 3;
    QVERIFY2(table->height() >= minTableH,
             qPrintable(QStringLiteral("Expected Event Points table height >= %1 (hdr=%2, 3*row=%3), got %4")
                            .arg(minTableH).arg(headerH).arg(rowH * 3).arg(table->height())));

    // Resizing the floating popup must persist in preferredFloatingSize() across hide/show.
    dock.resize(1080, 720);
    QCoreApplication::processEvents();
    QCOMPARE(dock.preferredFloatingSize(), QSize(1080, 720));
  }

  void testDockedResponsiveLayoutReadOnlyTablesAndCapabilities() {
    EventPointRegistry reg;
    (void)reg.addEventPoint(makeSpec(EventPointType::SourceBreakpoint, QStringLiteral("main.cpp:25")));

    QMainWindow host;
    auto* dock = new gridlock::ui::ExecutionControlDock(&reg, nullptr, &host);
    host.addDockWidget(Qt::RightDockWidgetArea, dock);
    host.show();
    dock->show();
    QCoreApplication::processEvents();
    // UX-049: Docked minimum size fits narrow docks without crushing the central editor.
    QCOMPARE(dock->minimumSize(), QSize(320, 260));

    auto* sidebarScroll = dock->findChild<QScrollArea*>(QStringLiteral("executionControlSidebarScroll"));
    QVERIFY(sidebarScroll != nullptr);
    QVERIFY(sidebarScroll->widgetResizable());

    auto* generalScroll = dock->findChild<QScrollArea*>(QStringLiteral("detailGeneralScroll"));
    QVERIFY(generalScroll != nullptr);
    QVERIFY(generalScroll->widgetResizable());

    // UX-080: Action pills live inside a horizontal scroll strip so 4+ pills never widen the card.
    auto* pillsScroll = dock->findChild<QScrollArea*>(QStringLiteral("detailActionPillsScroll"));
    QVERIFY(pillsScroll != nullptr);
    QCOMPARE(pillsScroll->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);

    // UX-060: Signal Disposition, Checkpoints, and Snapshots tables must be read-only & row-select.
    for (const QString& objName : {QStringLiteral("execSignalDispositionTable"),
                                   QStringLiteral("execCheckpointsTable"),
                                   QStringLiteral("execSnapshotsTable")}) {
      auto* tbl = dock->findChild<QTableWidget*>(objName);
      QVERIFY2(tbl != nullptr, qPrintable(QStringLiteral("Missing table: %1").arg(objName)));
      QCOMPARE(tbl->editTriggers(), QAbstractItemView::NoEditTriggers);
      QCOMPARE(tbl->selectionBehavior(), QAbstractItemView::SelectRows);
    }

    // UX-073: Backend capability gating must disable Linux CoW checkpoints on LLDB DAP.
    dock->setBackendAndRankSummary(DebuggerBackendKind::LldbDap, 1);
    QCheckBox* ckptCb = nullptr;
    for (auto* cb : dock->findChildren<QCheckBox*>()) {
      if (cb->text().contains(QStringLiteral("Checkpoint"), Qt::CaseInsensitive)) {
        ckptCb = cb;
        break;
      }
    }
    QVERIFY(ckptCb != nullptr);
    QVERIFY(!ckptCb->isEnabled());
    QVERIFY(!ckptCb->toolTip().isEmpty());

    dock->setBackendAndRankSummary(DebuggerBackendKind::GdbMi3, 1);
    QVERIFY(!ckptCb->isEnabled());  // Idle GDB without a live PID still gates CoW checkpoints.
    QVERIFY(!ckptCb->toolTip().isEmpty());
  }
};

int run_execution_control_dock(int argc, char** argv) {
  TestExecutionControlDock tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_execution_control_dock.moc"
