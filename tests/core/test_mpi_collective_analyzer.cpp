/**
 * @file test_mpi_collective_analyzer.cpp
 * @brief Unit, offscreen UI, and Lua binding tests for `MpiCollectiveAnalyzer`,
 *        `[MPI WAIT]` progress-spin unwinding, the Collective Alignment Matrix,
 *        the single-rank collective resume guard, and `gl.mpi.collectives()`.
 */

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#include "RankState.hpp"
#include "core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/mpi/ServerRackView.hpp"
#include "ui/widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "ui/widgets/mpi/MpiDiagnosticsWidget.hpp"

#ifndef GRIDLOCK_LUA_PLUGIN_SO
#define GRIDLOCK_LUA_PLUGIN_SO ""
#endif

namespace {

StackFrameEntry makeFrame(int level,
                          quint64 addr,
                          const QString& func,
                          const QString& file,
                          int line) {
  StackFrameEntry f;
  f.level = level;
  f.frameId = level;
  f.address = addr;
  f.function = func;
  f.file = file;
  f.line = line;
  return f;
}

bool writeTextFile(const QString& path, const QByteArray& content) {
  const QFileInfo fi(path);
  QDir().mkpath(fi.absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

/**
 * @brief Lightweight `GdbRankCoordinator` subclass recording `continueExecution` calls for offscreen UI tests.
 */
class MockCollectiveCoordinator : public gridlock::GdbRankCoordinator {
  Q_OBJECT

 public:
  explicit MockCollectiveCoordinator(int ranks, QObject* parent = nullptr)
      : gridlock::GdbRankCoordinator(parent), m_ranks(ranks) {}

  void continueExecution(int threadId) override {
    const QVariant scoped = property("gl_scoped_continue_rank");
    const int resolved = (threadId > 0) ? (threadId - 1) : (scoped.isValid() ? scoped.toInt() : -1);
    recordedContinueCalls.append(resolved);
  }

  int processCount() const override { return m_ranks; }

  QVector<int> recordedContinueCalls;

 private:
  int m_ranks = 4;
};

}  // namespace

class TestMpiCollectiveAnalyzer : public QObject {
  Q_OBJECT

 private slots:
  void testProgressSpinAndRuntimeFrameClassification() {
    // Case 1: UCX + OpenMPI PAL progress spin inside PMPI_Allreduce called from solver::cgStep
    const QVector<StackFrameEntry> ucxSpinStack = {
        makeFrame(0, 0x7ffff7100120ULL, QStringLiteral("ucp_worker_progress"),
                  QStringLiteral("/usr/lib64/libucp.so.0"), 0),
        makeFrame(1, 0x7ffff7200340ULL, QStringLiteral("mca_pml_ucx_progress"),
                  QStringLiteral("/usr/lib64/openmpi/mca_pml_ucx.so"), 0),
        makeFrame(2, 0x7ffff7300560ULL, QStringLiteral("opal_progress"),
                  QStringLiteral("/usr/lib64/libopen-pal.so.80"), 0),
        makeFrame(3, 0x7ffff7400780ULL, QStringLiteral("ompi_coll_base_allreduce_intra_recursivedoubling"),
                  QStringLiteral("/usr/lib64/libmpi.so.40"), 0),
        makeFrame(4, 0x7ffff7410900ULL, QStringLiteral("PMPI_Allreduce"),
                  QStringLiteral("/usr/lib64/libmpi.so.40"), 0),
        makeFrame(5, 0x0000004024a0ULL, QStringLiteral("solver::cgStep(int, double*)"),
                  QStringLiteral("/workspace/src/cg_solver.cpp"), 142),
        makeFrame(6, 0x000000401180ULL, QStringLiteral("main"),
                  QStringLiteral("/workspace/src/main.cpp"), 58),
    };

    const auto s0 = gridlock::core::MpiCollectiveAnalyzer::classifyFrames(0, ucxSpinStack);
    QVERIFY(s0.inMpiWait);
    QVERIFY(s0.isCollective);
    QCOMPARE(s0.collective, QStringLiteral("MPI_Allreduce"));
    QCOMPARE(s0.callerFile, QStringLiteral("/workspace/src/cg_solver.cpp"));
    QCOMPARE(s0.callerLine, 142);
    QCOMPARE(s0.callerFunc, QStringLiteral("solver::cgStep(int, double*)"));
    QCOMPARE(s0.statusBadge, QStringLiteral("[MPI WAIT] (MPI_Allreduce)"));

    // Case 2: OpenMPI BTL + Libfabric progress spin inside MPI_Bcast
    const QVector<StackFrameEntry> ofiBcastStack = {
        makeFrame(0, 0x7ffff6a00110ULL, QStringLiteral("fi_cq_read"),
                  QStringLiteral("/usr/lib64/libfabric.so.1"), 0),
        makeFrame(1, 0x7ffff6b00220ULL, QStringLiteral("mca_btl_ofi_progress"),
                  QStringLiteral("/usr/lib64/libopen-pal.so.80"), 0),
        makeFrame(2, 0x7ffff7420100ULL, QStringLiteral("MPI_Bcast"),
                  QStringLiteral("/usr/lib64/libmpi.so.40"), 0),
        makeFrame(3, 0x000000403100ULL, QStringLiteral("distributeMeshHeader(Mesh&)"),
                  QStringLiteral("/workspace/src/mesh_io.cpp"), 87),
    };
    const auto s1 = gridlock::core::MpiCollectiveAnalyzer::classifyFrames(1, ofiBcastStack);
    QVERIFY(s1.inMpiWait);
    QVERIFY(s1.isCollective);
    QCOMPARE(s1.collective, QStringLiteral("MPI_Bcast"));
    QCOMPARE(s1.callerFile, QStringLiteral("/workspace/src/mesh_io.cpp"));
    QCOMPARE(s1.callerLine, 87);
    QCOMPARE(s1.callerFunc, QStringLiteral("distributeMeshHeader(Mesh&)"));
    QCOMPARE(s1.statusBadge, QStringLiteral("[MPI WAIT] (MPI_Bcast)"));

    // Case 3: Pure user-code stop (not in MPI runtime)
    const QVector<StackFrameEntry> userStack = {
        makeFrame(0, 0x000000402310ULL, QStringLiteral("assembleLocalStiffness()"),
                  QStringLiteral("/workspace/src/fem.cpp"), 64),
    };
    const auto s2 = gridlock::core::MpiCollectiveAnalyzer::classifyFrames(2, userStack);
    QVERIFY(!s2.inMpiWait);
    QVERIFY(!s2.isCollective);
    QVERIFY(s2.collective.isEmpty());
    QCOMPARE(s2.callerFile, QStringLiteral("/workspace/src/fem.cpp"));
    QCOMPARE(s2.callerLine, 64);
  }

  void testCollectiveAlignmentMatrixAndMismatchDetection() {
    gridlock::core::MpiCollectiveAnalyzer analyzer;
    analyzer.reset(4);

    const QVector<StackFrameEntry> allreduceAt142 = {
        makeFrame(0, 0x7ffff7100120ULL, QStringLiteral("opal_progress"), QStringLiteral("/lib64/libopen-pal.so"), 0),
        makeFrame(1, 0x7ffff7410900ULL, QStringLiteral("MPI_Allreduce"), QStringLiteral("/lib64/libmpi.so"), 0),
        makeFrame(2, 0x0000004024a0ULL, QStringLiteral("cgStep"), QStringLiteral("/ws/cg.cpp"), 142),
    };
    const QVector<StackFrameEntry> barrierAt210 = {
        makeFrame(0, 0x7ffff7100120ULL, QStringLiteral("ucp_worker_progress"), QStringLiteral("/lib64/libucp.so"), 0),
        makeFrame(1, 0x7ffff7450000ULL, QStringLiteral("MPI_Barrier"), QStringLiteral("/lib64/libmpi.so"), 0),
        makeFrame(2, 0x000000402900ULL, QStringLiteral("checkpointStep"), QStringLiteral("/ws/cg.cpp"), 210),
    };
    const QVector<StackFrameEntry> userLineAt99 = {
        makeFrame(0, 0x000000402100ULL, QStringLiteral("precondition"), QStringLiteral("/ws/cg.cpp"), 99),
    };

    // 1. All 4 ranks aligned in MPI_Allreduce at cg.cpp:142 -> 1 group, no mismatch
    for (int r = 0; r < 4; ++r) analyzer.updateRankBacktrace(r, allreduceAt142);
    QVERIFY(!analyzer.hasCollectiveMismatch());
    QCOMPARE(analyzer.alignmentGroups().size(), 1);
    QCOMPARE(analyzer.alignmentGroups().first().collective, QStringLiteral("MPI_Allreduce"));
    QCOMPARE(analyzer.alignmentGroups().first().callerLocation, QStringLiteral("cg.cpp:142"));
    QVERIFY(!analyzer.alignmentGroups().first().isMismatch);

    // 2. Rank 3 diverges into MPI_Barrier at cg.cpp:210 -> split collective mismatch!
    analyzer.updateRankBacktrace(3, barrierAt210);
    QVERIFY(analyzer.hasCollectiveMismatch());
    QCOMPARE(analyzer.alignmentGroups().size(), 2);
    for (const auto& g : analyzer.alignmentGroups()) QVERIFY(g.isMismatch);
    for (const auto& rs : analyzer.rankStates()) QVERIFY(rs.mismatch);

    // 3. Rank 3 paused at non-collective user line cg.cpp:99 while Ranks 0..2 wait in MPI_Allreduce -> mismatch!
    analyzer.updateRankBacktrace(3, userLineAt99);
    QVERIFY(analyzer.hasCollectiveMismatch());
    QCOMPARE(analyzer.alignmentGroups().size(), 2);

    // Verify CollectiveAlignmentWidget populates rows and highlights mismatch rows
    gridlock::ui::CollectiveAlignmentWidget matrixWidget;
    matrixWidget.updateGroups(analyzer.alignmentGroups(), analyzer.hasCollectiveMismatch());
    QCOMPARE(matrixWidget.groupRowCount(), 2);
    QVERIFY(matrixWidget.summaryLabel()->text().contains(QStringLiteral("MISMATCH")));
    QVERIFY(matrixWidget.tableWidget()->item(0, 3)->background().style() != Qt::NoBrush);
  }

  void testSingleRankCollectiveResumeGuardOffersContinueAll() {
    MockCollectiveCoordinator mockCoord(4);
    gridlock::ui::MainWindow mw;
    mw.setCoordinator(&mockCoord);

    // Simulate active 4-rank session where Ranks 0..3 are stopped inside MPI_Allreduce
    const QVector<StackFrameEntry> allreduceStack = {
        makeFrame(0, 0x7ffff7100120ULL, QStringLiteral("opal_progress"), QStringLiteral("/lib64/libopen-pal.so"), 0),
        makeFrame(1, 0x7ffff7410900ULL, QStringLiteral("MPI_Allreduce"), QStringLiteral("/lib64/libmpi.so"), 0),
        makeFrame(2, 0x0000004024a0ULL, QStringLiteral("cgStep"), QStringLiteral("/ws/cg.cpp"), 142),
    };
    for (int r = 0; r < 4; ++r) {
      gridlock::RankState st;
      st.rankId = r;
      st.currentState = gridlock::RankExecutionState::Stopped;
      st.currentFunction = QStringLiteral("opal_progress");
      st.registers[16] = QStringLiteral("0x7ffff7100120");
      emit mockCoord.stackTraceUpdated(r, allreduceStack);
      if (mw.serverRackView()) mw.serverRackView()->updateRankState(r, st);
    }

    // Verify ServerRackView badge displays [MPI WAIT] (MPI_Allreduce)
    QVERIFY(mw.serverRackView() != nullptr);
    QCOMPARE(mw.serverRackView()->effectiveBadgeTextForRank(0),
             QStringLiteral("[MPI WAIT] (MPI_Allreduce)"));

    // Switch execution scope to single FocusedRank (Rank 0) and trigger Continue
    mw.setFocusedRank(0);
    mw.setExecutionScopeAllRanks(false);
    QVERIFY(!mw.isAllRanksExecutionScope());

    bool sawGuardPromptWithContinueAll = false;
    QTimer::singleShot(0, &mw, [&]() {
      for (QWidget* w : QApplication::topLevelWidgets()) {
        if (auto* box = qobject_cast<QMessageBox*>(w); box && box->isVisible()) {
          for (QAbstractButton* btn : box->buttons()) {
            if (btn->text().contains(QStringLiteral("Continue All Ranks in Communicator"))) {
              sawGuardPromptWithContinueAll = true;
              btn->click();
              return;
            }
          }
        }
      }
    });

    // Enable active session flag via startTarget or direct continue trigger
    QAction* contAct = mw.findChild<QAction*>(QStringLiteral("debug.continue"));
    QVERIFY(contAct != nullptr);
    contAct->setEnabled(true);
    contAct->trigger();

    QVERIFY2(sawGuardPromptWithContinueAll,
             "Single-rank Continue while inside an MPI collective must prompt with 'Continue All Ranks in Communicator'");
    QVERIFY2(mockCoord.recordedContinueCalls.contains(-1),
             "Accepting 'Continue All Ranks in Communicator' must resume all ranks (-1)");
  }

  void testLuaGlMpiCollectivesBinding() {
    if (QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty()) {
      QSKIP("Lua plugin host not enabled in this build");
    }
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto clearEnv = qScopeGuard([hadPrevCfg, prevCfg]() {
      if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    });

    const QByteArray initLua =
        "gl.keymap.register_command('test.dump_coll', 'Dump Collectives', function()\n"
        "  local items = gl.mpi.collectives()\n"
        "  gl.api.log('info', 'COLL_COUNT:' .. tostring(#items))\n"
        "  for _, it in ipairs(items) do\n"
        "    gl.api.log('info', string.format('COLL_ROW:%d:%s:%s:%s:%d:%s:%s',\n"
        "      it.rank, tostring(it.in_mpi_wait), it.collective, it.caller_file,\n"
        "      it.caller_line, it.caller_func, tostring(it.mismatch)))\n"
        "  end\n"
        "end)\n";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QStringList logs;
    QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                     &coord, [&](const QString&, int, const QString& msg) { logs.append(msg); });

    QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));

    const QVector<StackFrameEntry> r0Frames = {
        makeFrame(0, 0x7ffff7100120ULL, QStringLiteral("ucp_worker_progress"), QStringLiteral("/lib64/libucp.so"), 0),
        makeFrame(1, 0x7ffff7410900ULL, QStringLiteral("MPI_Allreduce"), QStringLiteral("/lib64/libmpi.so"), 0),
        makeFrame(2, 0x0000004024a0ULL, QStringLiteral("solveStep"), QStringLiteral("/ws/solver.cpp"), 142),
    };
    const QVector<StackFrameEntry> r1Frames = {
        makeFrame(0, 0x000000402100ULL, QStringLiteral("localPrep"), QStringLiteral("/ws/solver.cpp"), 88),
    };
    emit coord.stackTraceUpdated(0, r0Frames);
    emit coord.stackTraceUpdated(1, r1Frames);

    GridLockCommandSpec spec{};
    QCOMPARE(mgr.hostBridge()->invokeCommandAction(QStringLiteral("test.dump_coll"), spec), GRIDLOCK_OK);

    QVERIFY(logs.contains(QStringLiteral("COLL_COUNT:2")));
    QVERIFY(logs.contains(QStringLiteral("COLL_ROW:0:true:MPI_Allreduce:/ws/solver.cpp:142:solveStep:true")));
    QVERIFY(logs.contains(QStringLiteral("COLL_ROW:1:false::/ws/solver.cpp:88:localPrep:true")));
  }
};

QTEST_MAIN(TestMpiCollectiveAnalyzer)
#include "test_mpi_collective_analyzer.moc"
