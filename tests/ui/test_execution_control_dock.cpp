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
#include "ui/docks/ExecutionControlDock.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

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

    // 3. ExecutionControlDock displays full "inspection_demo.cpp:15 -> :22" interval.
    auto* dock = mw.executionControlDock();
    QVERIFY(dock != nullptr);
    dock->selectCategory(SidebarCategory::Timepoints);
    QVERIFY(dock->focusEventPoint(tpId));
    QCOMPARE(dock->eventPointsTable()->item(0, 1)->text(),
             QStringLiteral("inspection_demo.cpp:15 -> :22"));
    QCOMPARE(dock->detailTargetText(), QStringLiteral("inspection_demo.cpp:15 -> :22"));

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
};

int run_execution_control_dock(int argc, char** argv) {
  TestExecutionControlDock tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_execution_control_dock.moc"
