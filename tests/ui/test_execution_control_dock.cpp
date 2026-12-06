/**
 * @file test_execution_control_dock.cpp
 * @brief Offscreen Qt6 widget tests for `ExecutionControlDock` and the gutter breakpoint
 *        popup `"Execution Control Center..."` launcher.
 */

#include "core/execution_control/ActionPipeline.hpp"
#include "core/execution_control/EventPointRegistry.hpp"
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
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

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
    auto* act = mw.findChild<QAction*>(QStringLiteral("actionExecutionControlCenter"));
    QVERIFY2(act != nullptr, "View menu must register actionExecutionControlCenter (Ctrl+Shift+B)");
    QCOMPARE(act->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B));

    QVERIFY(mw.editorTabManager()->openFile(srcPath));
    auto* sv = mw.editorTabManager()->currentSourceCodeView();
    QVERIFY(sv != nullptr);
    sv->toggleBreakpoint(3);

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

  void testSidebarCategoriesAndBadgeCounts() {
    EventPointRegistry reg;
    HitHistoryStore history;
    gridlock::ui::ExecutionControlDock dock(&reg, &history);
    dock.resize(980, 680);
    dock.show();

    const uint64_t bp1 = reg.addEventPoint(makeSpec(EventPointType::SourceBreakpoint, QStringLiteral("main.cpp:18")));
    const uint64_t bp2 = reg.addEventPoint(makeSpec(EventPointType::SymbolicBreakpoint, QStringLiteral("MPI_Allreduce")));
    Q_UNUSED(bp2);

    auto wp1Spec = makeSpec(EventPointType::Watchpoint, QStringLiteral("residual"));
    wp1Spec.dependsOnId = bp1;
    reg.addEventPoint(wp1Spec);
    reg.addEventPoint(makeSpec(EventPointType::Watchpoint, QStringLiteral("norm_inf")));

    reg.addEventPoint(makeSpec(EventPointType::Catchpoint, QStringLiteral("C++ throw")));
    reg.addEventPoint(makeSpec(EventPointType::Catchpoint, QStringLiteral("futex")));
    auto cp3 = makeSpec(EventPointType::Catchpoint, QStringLiteral("fork"));
    cp3.dependsOnId = bp1;
    reg.addEventPoint(cp3);

    reg.addEventPoint(makeSpec(EventPointType::Tracepoint, QStringLiteral("MPI_Send")));
    reg.addEventPoint(makeSpec(EventPointType::MpiEvent, QStringLiteral("MPI_Barrier")));

    QCOMPARE(dock.categoryBadgeCount(SidebarCategory::Breakpoints), 2);
    QCOMPARE(dock.categoryBadgeCount(SidebarCategory::Watchpoints), 2);
    QCOMPARE(dock.categoryBadgeCount(SidebarCategory::Catchpoints), 3);
    QCOMPARE(dock.categoryBadgeCount(SidebarCategory::Tracepoints), 1);
    QCOMPARE(dock.categoryBadgeCount(SidebarCategory::MpiEvents), 1);
    QCOMPARE(dock.categoryBadgeCount(SidebarCategory::Dependencies), 2);

    // Selecting each event-point category filters table rows accurately:
    dock.selectCategory(SidebarCategory::Breakpoints);
    QCOMPARE(dock.eventPointsTable()->rowCount(), 2);

    dock.selectCategory(SidebarCategory::Watchpoints);
    QCOMPARE(dock.eventPointsTable()->rowCount(), 2);

    dock.selectCategory(SidebarCategory::Catchpoints);
    QCOMPARE(dock.eventPointsTable()->rowCount(), 3);

    dock.selectCategory(SidebarCategory::Tracepoints);
    QCOMPARE(dock.eventPointsTable()->rowCount(), 1);

    dock.selectCategory(SidebarCategory::MpiEvents);
    QCOMPARE(dock.eventPointsTable()->rowCount(), 1);

    dock.selectCategory(SidebarCategory::Dependencies);
    QCOMPARE(dock.eventPointsTable()->rowCount(), 2);

    // Selecting runtime policy, execution state, and configuration categories switches main pane:
    const QList<QPair<SidebarCategory, QString>> secondary = {
        {SidebarCategory::SignalDisposition, QStringLiteral("Signal Disposition")},
        {SidebarCategory::ExecutionScope, QStringLiteral("Execution Scope")},
        {SidebarCategory::Checkpoints, QStringLiteral("Checkpoints")},
        {SidebarCategory::Snapshots, QStringLiteral("Snapshots")},
        {SidebarCategory::HitHistory, QStringLiteral("Hit History")},
        {SidebarCategory::GroupsAndPresets, QStringLiteral("Groups & Presets")},
        {SidebarCategory::Defaults, QStringLiteral("Defaults")},
    };
    for (const auto& [cat, expectedTitle] : secondary) {
      dock.selectCategory(cat);
      QCOMPARE(dock.activeCategory(), cat);
      QVERIFY2(dock.activePageHeading().contains(expectedTitle, Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Expected heading '%1', got '%2'")
                              .arg(expectedTitle, dock.activePageHeading())));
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
};

QTEST_MAIN(TestExecutionControlDock)
#include "test_execution_control_dock.moc"
