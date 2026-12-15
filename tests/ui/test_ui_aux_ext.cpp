/**
 * @file test_ui_aux.cpp
 * @brief Companion UI integration tests for navigation/bookmarks, CFG rank divergence,
 *        ELF binary inspection, patched ELF export/deadlocks, and ProjectExplorer CRUD.
 */

#include "test_ui.hpp"

#include <memory>

#include <QtWidgets>
#include <QtTest/QtTest>

#include "../../src/core/binary/ElfBinaryInspector.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/SessionManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/dialogs/project/ProjectSettingsDialog.hpp"
#include "../../src/ui/docks/CallStackDockWidget.hpp"
#include "../../src/ui/docks/SymbolsDockWidget.hpp"
#include "../../src/ui/docks/TerminalDockWidget.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/core/analyzers/HybridMpiOmpAnalyzer.hpp"
#include "../../src/core/mpi/MpiDeterministicReplay.hpp"
#include "../../src/core/mpi/MpiLimits.hpp"
#include "../../src/ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../../src/ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"
#include "../../src/core/mpi/MpiRmaTracker.hpp"
#include "../../src/ui/dialogs/project/LaunchConfigDialog.hpp"
#include "../../src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "../../src/ui/widgets/mpi/MpiRmaAuditWidget.hpp"
#include "../../src/ui/widgets/OpenMpInspectorWidget.hpp"
#include "../../src/ui/widgets/openmp/OpenMpTaskWidget.hpp"
#include "../../src/ui/widgets/explorer/FileIconProvider.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"


void TestMainWindowUI::testOpenMpTaskDependGraphAndCpuNumaAffinity() {
    using namespace gridlock::core::hpc;

    const QByteArray depTaskJson = R"JSON({
      "api_version": 201811,
      "status": "libompd active",
      "regions": [{
        "id": 1, "name": "dag_wavefront._omp_fn.0", "location": "wavefront.cpp:42",
        "teams": [{
          "team_id": 21, "parallel_level": 1,
          "threads": [
            {"debugger_tid": 1, "os_tid": 9101, "omp_thread_num": 0, "is_master": true, "barrier": "", "function": "dag_wavefront._omp_fn.0", "file": "/src/wavefront.cpp", "line": 48, "address": "0x406100"},
            {"debugger_tid": 2, "os_tid": 9102, "omp_thread_num": 1, "is_master": false, "barrier": "", "function": "dag_wavefront._omp_fn.0", "file": "/src/wavefront.cpp", "line": 52, "address": "0x406140"},
            {"debugger_tid": 3, "os_tid": 9103, "omp_thread_num": 2, "is_master": false, "barrier": "", "function": "dag_wavefront._omp_fn.0", "file": "/src/wavefront.cpp", "line": 54, "address": "0x406180"},
            {"debugger_tid": 4, "os_tid": 9104, "omp_thread_num": 3, "is_master": false, "barrier": "", "function": "dag_wavefront._omp_fn.0", "file": "/src/wavefront.cpp", "line": 56, "address": "0x4061c0"}
          ]
        }]
      }],
      "tasks": [
        {
          "task_id": 10, "omp_thread_num": 0, "team_id": 21, "state": "executing", "label": "produce_A",
          "tied": true, "final": false,
          "depends": [{"kind": "out", "address": "0x70010000", "expr": "A[0]"}]
        },
        {
          "task_id": 11, "parent_task_id": 10, "omp_thread_num": 1, "team_id": 21, "state": "suspended", "label": "transform_AB",
          "untied": true, "final": false,
          "depends": [
            {"kind": "in", "address": "0x70010000", "expr": "A[0]", "satisfied": false},
            {"kind": "out", "address": "0x70020000", "expr": "B[0]", "satisfied": false}
          ]
        },
        {
          "task_id": 12, "parent_task_id": 10, "omp_thread_num": -1, "team_id": 21, "state": "queued", "label": "finalize_B",
          "tied": true, "final": true,
          "depends": [
            {"kind": "inout", "address": "0x70020000", "expr": "B[0]", "satisfied": false}
          ]
        },
        {
          "task_id": 13, "omp_thread_num": -1, "team_id": 21, "state": "queued", "label": "audit_A",
          "untied": true, "final": false,
          "depends": [
            {"kind": "in", "address": "0x70010000", "expr": "A[0]", "satisfied": true}
          ]
        }
      ]
    })JSON";

    gridlock::ui::OpenMpInspectorWidget ompUi;
    ompUi.resize(1024, 540);
    ompUi.show();
    ompUi.displaySnapshot(OmpdInspector::parseStructuredOmpdJson(depTaskJson, true));
    QApplication::processEvents();

    auto* taskWidget = ompUi.taskWidget();
    QVERIFY(taskWidget != nullptr);
    auto* taskTree = taskWidget->taskTreeWidget();
    auto* stateFilter = taskWidget->stateFilterCombo();
    auto* graphView = taskWidget->graphView();
    auto* graphToggle = taskWidget->graphToggleButton();
    auto* summaryLbl = taskWidget->summaryLabel();
    QVERIFY(taskTree && stateFilter && graphView && graphToggle && summaryLbl);

    // 1. Verify summary counts, parent-child hierarchy, flags, and unmet depend() blockers.
    const auto& gSum = taskWidget->graphSummary();
    QCOMPARE(gSum.activeCount, 1);
    QCOMPARE(gSum.suspendedCount, 1);
    QCOMPARE(gSum.queuedCount, 2);
    QCOMPARE(gSum.parentEdges.size(), 2);
    QCOMPARE(gSum.blockedTaskCount, 2);
    QCOMPARE(gSum.unmetBlockerEdgeCount, 2);
    QVERIFY2(summaryLbl->text().contains(QStringLiteral("1 active | 1 suspended | 2 queued | 2 unmet dep(s)")),
             qPrintable(summaryLbl->text()));

    // Parent task #10 has child tasks #11 and #12 nested underneath; sibling #13 is top-level.
    QCOMPARE(taskTree->topLevelItemCount(), 2);
    QTreeWidgetItem* t10 = taskTree->topLevelItem(0);
    QVERIFY2(t10->text(0).contains(QStringLiteral("Task #10")) && t10->text(0).contains(QStringLiteral("[tied]")),
             qPrintable(t10->text(0)));
    QCOMPARE(t10->childCount(), 2);
    QTreeWidgetItem* t11 = t10->child(0);
    QTreeWidgetItem* t12 = t10->child(1);
    QVERIFY2(t11->text(0).contains(QStringLiteral("[untied]")), qPrintable(t11->text(0)));
    QVERIFY2(t11->text(2).contains(QStringLiteral("BLOCKED by #10")), qPrintable(t11->text(2)));
    QVERIFY2(t12->text(0).contains(QStringLiteral("[tied, final]")), qPrintable(t12->text(0)));
    QVERIFY2(t12->text(2).contains(QStringLiteral("depend(inout:B[0])")) &&
                 t12->text(2).contains(QStringLiteral("BLOCKED by #11")),
             qPrintable(t12->text(2)));

    // 2. Verify state filter (`Blocked`, `Queued`, `All Tasks`) and compact DAG graph rendering/toggle.
    stateFilter->setCurrentIndex(stateFilter->findText(QStringLiteral("Blocked")));
    QApplication::processEvents();
    QCOMPARE(taskTree->topLevelItemCount(), 2);  // #11 and #12 promoted to top-level while #10 is filtered out

    stateFilter->setCurrentIndex(stateFilter->findText(QStringLiteral("All Tasks")));
    QApplication::processEvents();
    QCOMPARE(taskTree->topLevelItemCount(), 2);

    QVERIFY(!graphView->isHidden());
    const QPixmap dagPix = graphView->grab();
    QVERIFY(!dagPix.isNull() && graphView->renderedNodeCount() == 4);
    graphToggle->setChecked(false);
    QApplication::processEvents();
    QVERIFY(graphView->isHidden());
    graphToggle->setChecked(true);
    QApplication::processEvents();
    QVERIFY(!graphView->isHidden());

    // 3. Verify CPU / NUMA pinning column highlights pinned, oversubscribed, and cross-NUMA migrated threads.
    NumaTopology topo;
    topo.nodeCount = 2;
    topo.totalLogicalCpus = 8;
    for (int c = 0; c < 4; ++c) { topo.cpuToNode.insert(c, 0); topo.onlineCpus.append(c); }
    for (int c = 4; c < 8; ++c) { topo.cpuToNode.insert(c, 1); topo.onlineCpus.append(c); }

    auto mkSample = [](int dbgTid, qint64 osTid, int ompNum, int cpu, const QVector<int>& allowed) {
        ThreadAffinityInfo info;
        info.debuggerThreadId = dbgTid;
        info.osTid = osTid;
        info.ompThreadNum = ompNum;
        info.activeCpu = cpu;
        info.allowedCpus = allowed;
        return info;
    };
    QHash<qint64, int> prevCpu;
    prevCpu.insert(9104, 1);  // NUMA 0 -> NUMA 1 migration
    const AffinityReport affReport = ThreadAffinityProbe::analyzeAffinity(
        {
            mkSample(1, 9101, 0, 0, {0}),
            mkSample(2, 9102, 1, 2, {2}),
            mkSample(3, 9103, 2, 2, {2}),
            mkSample(4, 9104, 3, 5, {0, 1, 2, 3, 4, 5, 6, 7}),
        },
        topo, prevCpu);
    ompUi.setAffinityReport(affReport);
    QApplication::processEvents();

    QTreeWidget* regTree = ompUi.regionTreeWidget();
    QVERIFY(regTree && regTree->columnCount() == 5);
    QTreeWidgetItem* teamItem = regTree->topLevelItem(0)->child(0);
    QVERIFY2(teamItem->text(4).contains(QStringLiteral("2 OVERSUBSCRIBED")), qPrintable(teamItem->text(4)));
    QVERIFY2(teamItem->child(0)->text(4).contains(QStringLiteral("CPU 0 / NUMA 0 (pinned)")),
             qPrintable(teamItem->child(0)->text(4)));
    QVERIFY2(teamItem->child(1)->text(4).contains(QStringLiteral("OVERSUBSCRIBED x2")),
             qPrintable(teamItem->child(1)->text(4)));
    QVERIFY2(teamItem->child(3)->text(4).contains(QStringLiteral("CROSS-NUMA MIGRATED 1->5")),
             qPrintable(teamItem->child(3)->text(4)));

    ompUi.clearInspector();
    QCOMPARE(taskTree->topLevelItemCount(), 0);
    QVERIFY(graphView->isHidden());
    QVERIFY(!ompUi.affinityReport().hasAffinityData);
}

void TestMainWindowUI::testMpiRmaEpochsAndPersistentRequestAudit() {
    using namespace gridlock::core::mpi;
    using namespace gridlock::ui;

    MpiDiagnosticsWidget diag;
    diag.resize(920, 320);
    diag.show();
    QApplication::processEvents();

    auto* rmaBtn = diag.findChild<QPushButton*>(QStringLiteral("mpiModeRmaBtn"));
    QVERIFY(rmaBtn != nullptr);
    QVERIFY(rmaBtn->focusPolicy() != Qt::NoFocus);
    rmaBtn->click();
    QApplication::processEvents();
    QCOMPARE(diag.activeSubView(), MpiDiagnosticsWidget::DiagnosticsSubView::RmaAndRequests);

    MpiRmaTracker tracker;
    constexpr uint64_t kWin = 0x66001000ULL;
    tracker.recordWindowCreate(0, kWin, MpiWinCreateKind::Allocate, 4096, 8,
                               QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("win#halo"));
    tracker.recordWindowCreate(1, kWin, MpiWinCreateKind::Allocate, 4096, 8,
                               QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("win#halo"));
    tracker.recordWindowEpoch(0, kWin, MpiRmaEpochKind::Lock, true, 2, false);
    tracker.recordWindowEpoch(1, kWin, MpiRmaEpochKind::Lock, true, 2, false);
    tracker.recordRmaOp(0, kWin, MpiRmaOpKind::Put, 2, 0, 64, QStringLiteral("put_a"));
    tracker.recordRmaOp(1, kWin, MpiRmaOpKind::Put, 2, 16, 64, QStringLiteral("put_b"));

    constexpr uint64_t kPsend = 0x7fff9000ULL;
    tracker.recordPersistentInit(0, kPsend, MpiPersistentKind::PartitionedSend, 1, 77, 2048, 4);
    tracker.recordPersistentStart(0, kPsend);
    tracker.recordPersistentStart(0, kPsend);  // Double-start!

    const MpiRmaAuditReport report = tracker.buildReport();
    diag.updateRmaReport(report);
    QApplication::processEvents();

    MpiRmaAuditWidget* rmaUi = diag.rmaAuditWidget();
    QVERIFY(rmaUi != nullptr);
    QCOMPARE(rmaUi->windowRowCount(), 2);
    QCOMPARE(rmaUi->persistentRowCount(), 1);
    QVERIFY2(rmaUi->findingRowCount() >= 3,
             qPrintable(QStringLiteral("Expected MissingWinFlush + ConflictingConcurrentPut + PersistentDoubleStart, got %1")
                            .arg(rmaUi->findingRowCount())));

    int jumpedRank = -1;
    QObject::connect(&diag, &MpiDiagnosticsWidget::jumpToFrameRequested, &diag,
                     [&](int r) { jumpedRank = r; });
    emit rmaUi->findingsTable()->cellActivated(0, 0);
    QCOMPARE(jumpedRank, 0);

    // Filter narrows tables cleanly.
    rmaUi->setFilterText(QStringLiteral("Double-Start"));
    int visibleFindings = 0;
    for (int r = 0; r < rmaUi->findingsTable()->rowCount(); ++r) {
        if (!rmaUi->findingsTable()->isRowHidden(r)) ++visibleFindings;
    }
    QCOMPARE(visibleFindings, 1);

    diag.clear();
    QCOMPARE(rmaUi->windowRowCount(), 0);
    QCOMPARE(rmaUi->persistentRowCount(), 0);
    QCOMPARE(rmaUi->findingRowCount(), 0);
}

void TestMainWindowUI::testMpiDeterministicReplayControlsAndPersistence() {
    using namespace gridlock::core;
    using namespace gridlock::core::mpi;
    using namespace gridlock::ui;

    // 1. MpiDiagnosticsWidget replay mode selector updates and emits replayModeChanged.
    MpiDiagnosticsWidget diag;
    diag.resize(920, 320);
    diag.show();
    QApplication::processEvents();

    auto* diagCombo = diag.findChild<QComboBox*>(QStringLiteral("mpiReplayModeCombo"));
    QVERIFY(diagCombo != nullptr);
    QCOMPARE(diag.replayMode(), MpiReplayMode::Off);

    MpiReplayMode observed = MpiReplayMode::Off;
    QObject::connect(&diag, &MpiDiagnosticsWidget::replayModeChanged, &diag,
                     [&](MpiReplayMode m) { observed = m; });
    diagCombo->setCurrentIndex(1);  // Record
    QCOMPARE(diag.replayMode(), MpiReplayMode::Record);
    QCOMPARE(observed, MpiReplayMode::Record);
    diagCombo->setCurrentIndex(2);  // Replay
    QCOMPARE(diag.replayMode(), MpiReplayMode::Replay);
    QCOMPARE(observed, MpiReplayMode::Replay);

    // 2. LaunchConfigDialog wildcard replay selector auto-enables PMPI sidecar and persists.
    QTemporaryDir wsTmp;
    QVERIFY(wsTmp.isValid());
    {
        LaunchConfigDialog dlg(wsTmp.path());
        auto* replayCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigReplayModeCombo"));
        auto* pmpiCheck = dlg.findChild<QCheckBox*>(QStringLiteral("launchConfigPmpiSidecarCheck"));
        QVERIFY(replayCombo != nullptr && pmpiCheck != nullptr);
        replayCombo->setCurrentIndex(2);  // Deterministic Replay
        QApplication::processEvents();
        QVERIFY2(pmpiCheck->isChecked(), "Selecting Replay must auto-enable PMPI sidecar");
        dlg.accept();
    }
    const LaunchConfiguration persisted = LaunchConfigManager::instance().activeConfig(wsTmp.path());
    QCOMPARE(persisted.mpiReplayMode, QStringLiteral("replay"));
    QVERIFY(persisted.enablePmpiQueueSidecar);
}

void TestMainWindowUI::testHybridMpiOmpTeamDiffAndBreakpointFilters() {
    using namespace gridlock::core::analyzers;
    using namespace gridlock::core::execution;
    using namespace gridlock::ui;

    // 1. DifferentialGrid OpenMP Team Thread comparison mode (`R0 / T0..T3`).
    DifferentialGrid grid;
    grid.setOpenMpTeamThreadMode(2, 7, 4);
    QVERIFY(grid.isOpenMpTeamThreadMode());
    grid.updateOpenMpThreadVariable(0, QStringLiteral("local_sum"), QStringLiteral("10.0"));
    grid.updateOpenMpThreadVariable(1, QStringLiteral("local_sum"), QStringLiteral("10.0"));
    grid.updateOpenMpThreadVariable(2, QStringLiteral("local_sum"), QStringLiteral("99.5"));
    grid.updateOpenMpThreadVariable(3, QStringLiteral("local_sum"), QStringLiteral("10.0"));
    QCOMPARE(grid.item(1, 0)->text(), QStringLiteral("R2 / T0"));
    QCOMPARE(grid.item(3, 0)->text(), QStringLiteral("R2 / T2"));
    grid.clearOpenMpTeamThreadMode();
    QVERIFY(!grid.isOpenMpTeamThreadMode());

    // 2. Hybrid correlation badges & violation banner in OpenMpInspectorWidget / Variables / CallStack.
    OpenMpInspectorWidget ompUi;
    ompUi.setHybridMpiContext(1, MpiThreadLevel::Funneled);
    HybridRankCorrelation rc;
    rc.mpiRank = 1;
    rc.providedThreadLevel = MpiThreadLevel::Funneled;
    rc.threads = {{1, 7, 1, 2, 3, 4, 10, QStringLiteral("MPI_Send"), QStringLiteral("halo.cpp:42")}};
    const auto hybridRep = HybridMpiOmpAnalyzer::analyze({rc});
    QCOMPARE(hybridRep.violations.size(), 1);
    ompUi.setHybridViolations(hybridRep.violations);
    QCOMPARE(ompUi.hybridViolations().size(), 1);
    QVERIFY(ompUi.deadlockBannerLabel()->text().contains(QStringLiteral("MPI_THREAD_FUNNELED")));

    const QString badge = HybridMpiOmpAnalyzer::formatCorrelationBadge(1, 7, 2, 10);
    gridlock::VariablesDockWidget varsDock;
    varsDock.setHybridContextBadge(badge);
    QCOMPARE(varsDock.hybridContextBadge(), badge);
    gridlock::ui::CallStackDockWidget stackDock;
    stackDock.setHybridContextLabel(badge);
    QCOMPARE(stackDock.hybridContextLabel(), badge);

    // 3. ConditionalBreakpointDialog OpenMP thread predicate (`tid == K`).
    ConditionalBreakpointDialog bpDlg(QStringLiteral("iter > 5"));
    QCOMPARE(bpDlg.ompThreadFilter(), -1);
    bpDlg.setOmpThreadFilter(3);
    QCOMPARE(bpDlg.ompThreadFilter(), 3);
    QCOMPARE(bpDlg.effectiveCondition(), QStringLiteral("(iter > 5) && (omp_get_thread_num() == 3)"));

    // 4. EventPointEditorDialog OpenMP trigger options.
    EventPointEditorDialog epDlg;
    auto* kindCombo = epDlg.findChild<QComboBox*>(QStringLiteral("eventPointMpiKindCombo"));
    QVERIFY(kindCombo != nullptr);
    QVERIFY(kindCombo->findData(static_cast<int>(MpiEventKind::OpenMpParallelEnter)) >= 0);
    QVERIFY(kindCombo->findData(static_cast<int>(MpiEventKind::OpenMpParallelExit)) >= 0);
    QVERIFY(kindCombo->findData(static_cast<int>(MpiEventKind::OpenMpBarrierStall)) >= 0);
    QVERIFY(kindCombo->findData(static_cast<int>(MpiEventKind::OpenMpLockContention)) >= 0);

    // 5. Unified 256-rank single-host cap enforced across toolbar spinbox, LaunchConfigDialog, and ServerRackView.
    QCOMPARE(gridlock::core::mpi::kMaxMpiRanks, 256);
    QCOMPARE(static_cast<int>(GRIDLOCK_PMPI_MAX_WORLD_RANKS), 256);
    auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800);
    if (auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"))) {
        QCOMPARE(rankSpin->minimum(), 1);
        QCOMPARE(rankSpin->maximum(), 256);
    }
    QTemporaryDir wsCapTmp;
    QVERIFY(wsCapTmp.isValid());
    LaunchConfigDialog capDlg(wsCapTmp.path());
    auto* cfgRanksSpin = capDlg.findChild<QSpinBox*>(QStringLiteral("launchConfigRanksSpin"));
    QVERIFY(cfgRanksSpin != nullptr);
    QCOMPARE(cfgRanksSpin->minimum(), 1);
    QCOMPARE(cfgRanksSpin->maximum(), 256);

    ServerRackView rack;
    rack.setSessionIdle(999);
    QCOMPARE(rack.count(), 256);
}
