/**
 * @file test_omp_concurrency.cpp
 * @brief Unit tests for OpenMP barrier straggler detection, `omp_lock_t`/`omp_nest_lock_t`/`#pragma omp critical`
 *        AB-BA cycle detection, and barrier-inside-critical stall diagnostics in `OmpConcurrencyAnalyzer` & `DeadlockAnalyzer`.
 */

#include "../../src/core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../src/core/hpc/openmp/OmpConcurrencyAnalyzer.hpp"
#include "../../src/core/hpc/openmp/OmpdInspector.hpp"

#include <QSignalSpy>
#include <QtTest/QtTest>

using namespace gridlock::core::hpc;

namespace {

StackFrameEntry makeFrame(int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
    StackFrameEntry f;
    f.level = lvl;
    f.function = fn;
    f.file = file;
    f.line = line;
    f.address = addr;
    return f;
}

}  // namespace

class TestOmpConcurrency : public QObject {
    Q_OBJECT

private slots:
    void testBarrierStragglerDetection() {
        OmpdInspector inspector(QStringLiteral("/nonexistent/libompd.so"));

        ThreadEntry t1; t1.threadId = 1; t1.name = QStringLiteral("Thread 1 (LWP 3101)");
        ThreadEntry t2; t2.threadId = 2; t2.name = QStringLiteral("Thread 2 (LWP 3102)");
        ThreadEntry t3; t3.threadId = 3; t3.name = QStringLiteral("Thread 3 (LWP 3103)");
        ThreadEntry t4; t4.threadId = 4; t4.name = QStringLiteral("Thread 4 (LWP 3104)");

        QHash<int, QVector<StackFrameEntry>> stacks;
        stacks[1] = {
            makeFrame(0, QStringLiteral("GOMP_barrier"), QStringLiteral("barrier.c"), 41, 0x7f1000ULL),
            makeFrame(1, QStringLiteral("stencil._omp_fn.0"), QStringLiteral("/src/stencil.cpp"), 64, 0x401200ULL),
        };
        stacks[2] = {
            makeFrame(0, QStringLiteral("__kmpc_barrier"), QStringLiteral("kmp_barrier.cpp"), 120, 0x7f1040ULL),
            makeFrame(1, QStringLiteral("stencil._omp_fn.0"), QStringLiteral("/src/stencil.cpp"), 64, 0x401200ULL),
        };
        stacks[3] = {
            makeFrame(0, QStringLiteral("compute_heavy_tile"), QStringLiteral("/src/stencil.cpp"), 112, 0x401580ULL),
            makeFrame(1, QStringLiteral("stencil._omp_fn.0"), QStringLiteral("/src/stencil.cpp"), 58, 0x401180ULL),
        };
        stacks[4] = {
            makeFrame(0, QStringLiteral("gomp_team_barrier_wait_end"), QStringLiteral("bar.c"), 95, 0x7f1080ULL),
            makeFrame(1, QStringLiteral("stencil._omp_fn.0"), QStringLiteral("/src/stencil.cpp"), 64, 0x401200ULL),
        };

        const OmpdSnapshot snap = inspector.inspectFromDebuggerThreads({t1, t2, t3, t4}, stacks, true);
        const OmpConcurrencyReport report = OmpConcurrencyAnalyzer::analyze(snap, {}, stacks);

        QVERIFY(report.hasStragglers());
        QVERIFY(!report.hasDeadlocks());
        QCOMPARE(report.stragglers.size(), 1);
        const OmpBarrierStraggler& s = report.stragglers.first();
        QCOMPARE(s.debuggerThreadId, 3);
        QCOMPARE(s.ompThreadNum, 2);
        QCOMPARE(s.waitingPeerCount, 3);
        QCOMPARE(s.teamSize, 4);
        QCOMPARE(s.activeFunction, QStringLiteral("compute_heavy_tile"));
        QCOMPARE(s.sourceLine, 112);
        QCOMPARE(s.pcAddress, 0x401580ULL);

        // When all threads reach the barrier, zero stragglers are reported.
        stacks[3] = stacks[1];
        const OmpdSnapshot allWaitingSnap = inspector.inspectFromDebuggerThreads({t1, t2, t3, t4}, stacks, true);
        const OmpConcurrencyReport allWaitingReport = OmpConcurrencyAnalyzer::analyze(allWaitingSnap, {}, stacks);
        QVERIFY(!allWaitingReport.hasStragglers());
    }

    void testAbBaLockCycleAndNestLockSemantics() {
        const QByteArray json = R"({
          "api_version": 201811,
          "regions": [{
            "id": 1, "name": "update_graph._omp_fn.0", "location": "graph.cpp:40",
            "teams": [{
              "team_id": 5, "parallel_level": 1,
              "threads": [
                {"debugger_tid": 1, "os_tid": 4101, "omp_thread_num": 0, "is_master": true, "function": "update_edge", "file": "/src/graph.cpp", "line": 52, "address": "0x402100"},
                {"debugger_tid": 2, "os_tid": 4102, "omp_thread_num": 1, "is_master": false, "function": "update_edge", "file": "/src/graph.cpp", "line": 68, "address": "0x402180"}
              ]
            }]
          }],
          "locks": [
            {"id": "0x604000", "name": "omp_lock_t lockA", "kind": "lock", "address": "0x604000", "owner_tid": 1, "waiting_tids": [2], "file": "/src/graph.cpp", "line": 68},
            {"id": "0x604040", "name": "omp_nest_lock_t lockB", "kind": "nest_lock", "address": "0x604040", "owner_tid": 2, "nesting_count": 2, "waiting_tids": [1], "file": "/src/graph.cpp", "line": 52}
          ]
        })";

        const OmpdSnapshot snap = OmpdInspector::parseStructuredOmpdJson(json, true);
        QCOMPARE(snap.locks.size(), 2);

        gridlock::core::DeadlockAnalyzer analyzer(static_cast<::IBackendCoordinator*>(nullptr));
        QSignalSpy dlSpy(&analyzer, &gridlock::core::DeadlockAnalyzer::openMpDeadlockDetected);

        const OmpConcurrencyReport rep = analyzer.analyzeOpenMpConcurrency(snap);
        QVERIFY(rep.hasDeadlocks());
        QCOMPARE(rep.deadlocks.size(), 1);
        QCOMPARE(rep.deadlocks[0].kind, OmpDeadlockKind::AbBaLockCycle);
        QCOMPARE(rep.deadlocks[0].involvedThreadIds, (QVector<int>{1, 2}));
        QCOMPARE(rep.deadlocks[0].primaryThreadId, 1);
        QVERIFY(rep.deadlocks[0].summary.contains(QStringLiteral("lockA")));
        QVERIFY(rep.deadlocks[0].summary.contains(QStringLiteral("lockB")));
        QCOMPARE(dlSpy.size(), 1);
        QVERIFY(analyzer.lastDiagnosticAlert().contains(QStringLiteral("AB-BA")));

        // Repeat analysis deduplicates alert emission; reset() clears deduplication.
        (void)analyzer.analyzeOpenMpConcurrency(snap);
        QCOMPARE(dlSpy.size(), 1);
        analyzer.reset();
        (void)analyzer.analyzeOpenMpConcurrency(snap);
        QCOMPARE(dlSpy.size(), 2);

        // Re-entrant omp_nest_lock_t self-acquisition must NOT false-positive, while non-recursive omp_lock_t does.
        OmpdSnapshot selfNestSnap = snap;
        selfNestSnap.locks.clear();
        OmpLockRecord nestRec;
        nestRec.lockId = QStringLiteral("0x604080");
        nestRec.kind = OmpLockKind::NestLock;
        nestRec.ownerThreadId = 1;
        nestRec.nestingCount = 2;
        nestRec.waitingThreadIds = {1};
        selfNestSnap.locks.append(nestRec);
        QVERIFY(!OmpConcurrencyAnalyzer::analyze(selfNestSnap).hasDeadlocks());

        nestRec.kind = OmpLockKind::Lock;
        selfNestSnap.locks = {nestRec};
        QVERIFY(OmpConcurrencyAnalyzer::analyze(selfNestSnap).hasDeadlocks());
    }

    void testBarrierInsideCriticalStallDetection() {
        // 1. Explicit critical section ownership while owner hits an explicit barrier and peer waits on critical.
        const QByteArray critJson = R"JSON({
          "api_version": 201811,
          "regions": [{
            "id": 1, "name": "reduce_step._omp_fn.0", "location": "reduce.cpp:20",
            "teams": [{
              "team_id": 9, "parallel_level": 1,
              "threads": [
                {"debugger_tid": 1, "os_tid": 5101, "omp_thread_num": 0, "is_master": true, "barrier": "explicit barrier", "function": "reduce_step._omp_fn.0", "file": "/src/reduce.cpp", "line": 31, "address": "0x403100"},
                {"debugger_tid": 2, "os_tid": 5102, "omp_thread_num": 1, "is_master": false, "barrier": "", "function": "reduce_step._omp_fn.0", "file": "/src/reduce.cpp", "line": 27, "address": "0x4030c0"}
              ]
            }]
          }],
          "locks": [
            {"id": "critical:accum", "name": "#pragma omp critical(accum)", "kind": "critical", "owner_tid": 1, "waiting_tids": [2], "file": "/src/reduce.cpp", "line": 27}
          ]
        })JSON";

        const OmpdSnapshot snap = OmpdInspector::parseStructuredOmpdJson(critJson, true);
        const OmpConcurrencyReport rep = OmpConcurrencyAnalyzer::analyze(snap);
        QVERIFY(rep.hasDeadlocks());
        QCOMPARE(rep.deadlocks.size(), 1);
        QCOMPARE(rep.deadlocks[0].kind, OmpDeadlockKind::BarrierInsideCritical);
        QCOMPARE(rep.deadlocks[0].primaryThreadId, 1);
        QVERIFY(rep.deadlocks[0].summary.contains(QStringLiteral("critical(accum)")));
        QVERIFY(rep.deadlocks[0].summary.contains(QStringLiteral("1 peer thread(s)")));

        // 2. Combined explicit critical lock + barrier-above-critical stack must emit exactly 1
        // BarrierInsideCritical finding (no false AbBaLockCycle self-deadlock and no duplicate).
        QHash<int, QVector<StackFrameEntry>> stacks;
        stacks[1] = {
            makeFrame(0, QStringLiteral("GOMP_barrier"), QStringLiteral("barrier.c"), 41, 0x7f2000ULL),
            makeFrame(1, QStringLiteral("GOMP_critical_name_start"), QStringLiteral("critical.c"), 80, 0x7f2100ULL),
            makeFrame(2, QStringLiteral("reduce_step._omp_fn.0"), QStringLiteral("/src/reduce.cpp"), 31, 0x403100ULL),
        };
        const OmpConcurrencyReport combinedRep = OmpConcurrencyAnalyzer::analyze(snap, {}, stacks);
        QCOMPARE(combinedRep.deadlocks.size(), 1);
        QCOMPARE(combinedRep.deadlocks.first().kind, OmpDeadlockKind::BarrierInsideCritical);

        // 3. Stack-frame-only heuristic when explicit lock records are absent.
        OmpdSnapshot stackOnlySnap = snap;
        stackOnlySnap.locks.clear();
        const OmpConcurrencyReport stackRep = OmpConcurrencyAnalyzer::analyze(stackOnlySnap, {}, stacks);
        QVERIFY(stackRep.hasDeadlocks());
        QCOMPARE(stackRep.deadlocks.size(), 1);
        QCOMPARE(stackRep.deadlocks.first().kind, OmpDeadlockKind::BarrierInsideCritical);
        QCOMPARE(stackRep.deadlocks.first().primaryThreadId, 1);
    }
};

int run_omp_concurrency(int argc, char** argv) {
    TestOmpConcurrency tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_omp_concurrency.moc"
