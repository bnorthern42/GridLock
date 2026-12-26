/// @file test_omp_task_affinity.cpp
/// @brief Unit tests for OpenMP task depend(in|out|inout) JSON parsing and single-host `/proc` & sysfs NUMA ThreadAffinityProbe.

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/hpc/openmp/OmpdInspector.hpp"
#include "../../src/core/hpc/openmp/ThreadAffinityProbe.hpp"

#ifdef __linux__
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace {

QByteArray makeProcStatLine(qint64 tid, const QString& comm, int processor) {
    // Fields 1..2: `<tid> (<comm>)`, followed by fields 3..39 (37 tokens: state at idx 0, processor at idx 36).
    QStringList tail;
    tail.reserve(40);
    tail.append(QStringLiteral("R"));  // field 3: state
    for (int f = 4; f <= 38; ++f) {
        tail.append(QString::number(f == 38 ? 17 : 0));
    }
    tail.append(QString::number(processor));  // field 39: processor
    tail.append(QStringLiteral("0"));         // field 40: rt_priority
    return QStringLiteral("%1 (%2) %3\n").arg(tid).arg(comm).arg(tail.join(QLatin1Char(' '))).toUtf8();
}

void writeTextFile(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    const bool opened = f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    QVERIFY2(opened, qPrintable(path));
    if (!opened) return;
    f.write(content);
}

}  // namespace

class TestOmpTaskAffinity : public QObject {
    Q_OBJECT

private slots:
    void testProcStatAndCpuListParsing() {
        using namespace gridlock::core::hpc;

        // Adversarial comm containing spaces and nested parentheses.
        const QByteArray weirdStat = makeProcStatLine(4201, QStringLiteral("omp worker (tile #2)"), 11);
        QCOMPARE(ThreadAffinityProbe::parseProcStatProcessor(weirdStat), 11);
        QCOMPARE(ThreadAffinityProbe::parseProcStatProcessor(QByteArray()), -1);
        QCOMPARE(ThreadAffinityProbe::parseProcStatProcessor(QByteArray("4201 (short) R 1 2 3")), -1);

        const QVector<int> cpus = ThreadAffinityProbe::parseCpuList(QStringLiteral("0-3, 8-10, 14, 2"));
        const QVector<int> expected = {0, 1, 2, 3, 8, 9, 10, 14};
        QCOMPARE(cpus, expected);
        QCOMPARE(ThreadAffinityProbe::formatCpuList(cpus), QStringLiteral("0-3,8-10,14"));

        const QByteArray statusBytes =
            "Name:\tomp_solver\n"
            "State:\tR (running)\n"
            "Cpus_allowed:\t000000f0\n"
            "Cpus_allowed_list:\t4-7\n";
        const QVector<int> allowed = ThreadAffinityProbe::parseProcStatusCpusAllowedList(statusBytes);
        const QVector<int> expectedAllowed = {4, 5, 6, 7};
        QCOMPARE(allowed, expectedAllowed);
    }

    void testSyntheticProcAndSysNumaProbing() {
        using namespace gridlock::core::hpc;

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString sysRoot = tmp.filePath(QStringLiteral("sys_node"));
        const QString procRoot = tmp.filePath(QStringLiteral("proc"));

        writeTextFile(sysRoot + QStringLiteral("/node0/cpulist"), QByteArray("0-3\n"));
        writeTextFile(sysRoot + QStringLiteral("/node1/cpulist"), QByteArray("4-7\n"));

        const qint64 pid = 9000;
        auto writeTask = [&](qint64 tid, int cpu, const QByteArray& allowedList) {
            const QString base = QStringLiteral("%1/%2/task/%3").arg(procRoot).arg(pid).arg(tid);
            writeTextFile(base + QStringLiteral("/stat"), makeProcStatLine(tid, QStringLiteral("solver"), cpu));
            writeTextFile(base + QStringLiteral("/status"),
                          QByteArray("Name:\tsolver\nCpus_allowed_list:\t") + allowedList + "\n");
        };

        // TID 9001: pinned cleanly to CPU 0 (NUMA 0).
        // TID 9002 & 9003: both scheduled on CPU 2 (NUMA 0) -> oversubscribed x2.
        // TID 9004: scheduled on CPU 5 (NUMA 1), allowed across 0-7 -> unbound across 2 NUMA nodes.
        writeTask(9001, 0, "0");
        writeTask(9002, 2, "2");
        writeTask(9003, 2, "2");
        writeTask(9004, 5, "0-7");

        auto mkTh = [](int dbgTid, qint64 osTid, int ompNum) {
            OmpThreadInfo t;
            t.debuggerThreadId = dbgTid;
            t.osTid = osTid;
            t.ompThreadNum = ompNum;
            return t;
        };
        const QVector<OmpThreadInfo> threads = {
            mkTh(1, 9001, 0), mkTh(2, 9002, 1), mkTh(3, 9003, 2), mkTh(4, 9004, 3)};

        const AffinityReport r1 =
            ThreadAffinityProbe::probeProcessThreads(pid, threads, {}, procRoot, sysRoot);
        QVERIFY(r1.hasAffinityData);
        QCOMPARE(r1.topology.nodeCount, 2);
        QCOMPARE(r1.topology.totalLogicalCpus, 8);
        QCOMPARE(r1.oversubscribedThreadCount, 2);
        QCOMPARE(r1.unboundOrMigratedCount, 1);

        const auto* a1 = r1.findByOsTid(9001);
        const auto* a2 = r1.findByOsTid(9002);
        const auto* a3 = r1.findByOsTid(9003);
        const auto* a4 = r1.findByOsTid(9004);
        QVERIFY(a1 && a2 && a3 && a4);
        QCOMPARE(a1->status, OmpAffinityStatus::Pinned);
        QCOMPARE(a1->activeCpu, 0);
        QCOMPARE(a1->activeNumaNode, 0);
        QCOMPARE(a2->status, OmpAffinityStatus::Oversubscribed);
        QCOMPARE(a3->status, OmpAffinityStatus::Oversubscribed);
        QCOMPARE(a2->sharingThreadCount, 2);
        QVERIFY(a2->summaryLabel.contains(QStringLiteral("OVERSUBSCRIBED x2")));
        QCOMPARE(a4->status, OmpAffinityStatus::UnboundMigration);
        QCOMPARE(a4->activeNumaNode, 1);
        QVERIFY(a4->summaryLabel.contains(QStringLiteral("UNBOUND")));

        // Second sample: TID 9004 migrated from CPU 1 (NUMA 0) to CPU 5 (NUMA 1).
        QHash<qint64, int> prevCpu;
        prevCpu.insert(9001, 0);
        prevCpu.insert(9004, 1);
        const AffinityReport r2 =
            ThreadAffinityProbe::probeProcessThreads(pid, threads, prevCpu, procRoot, sysRoot);
        const auto* a4Moved = r2.findByOsTid(9004);
        QVERIFY(a4Moved != nullptr);
        QVERIFY(a4Moved->migratedSinceLastSample);
        QVERIFY(a4Moved->crossNumaMigrated);
        QVERIFY2(a4Moved->summaryLabel.contains(QStringLiteral("CROSS-NUMA MIGRATED 1->5")),
                 qPrintable(a4Moved->summaryLabel));

        // Mid-scan thread exit / missing mask must not be misclassified as NodeBound.
        writeTextFile(QStringLiteral("%1/%2/task/9005/stat").arg(procRoot).arg(pid),
                      makeProcStatLine(9005, QStringLiteral("exiting"), 3));
        const AffinityReport r3 = ThreadAffinityProbe::probeProcessThreads(
            pid, {mkTh(5, 9005, 4), mkTh(6, 9999, 5)}, {}, procRoot, sysRoot);
        const auto* a5 = r3.findByOsTid(9005);
        const auto* a6 = r3.findByOsTid(9999);
        QVERIFY(a5 && a6);
        QCOMPARE(a5->status, OmpAffinityStatus::Unknown);
        QCOMPARE(a5->activeCpu, 3);
        QCOMPARE(a6->status, OmpAffinityStatus::Unknown);
        QCOMPARE(a6->activeCpu, -1);
    }

    void testLiveHostSelfThreadAffinityProbe() {
#ifdef __linux__
        using namespace gridlock::core::hpc;
        const qint64 selfPid = static_cast<qint64>(::getpid());
        const qint64 selfTid = static_cast<qint64>(::syscall(SYS_gettid));
        OmpThreadInfo selfTh;
        selfTh.debuggerThreadId = 1;
        selfTh.osTid = selfTid;
        selfTh.ompThreadNum = 0;

        const AffinityReport report = ThreadAffinityProbe::probeProcessThreads(selfPid, {selfTh});
        QVERIFY(report.hasAffinityData);
        QVERIFY(report.topology.totalLogicalCpus >= 1);
        const auto* info = report.findByOsTid(selfTid);
        QVERIFY(info != nullptr);
        QVERIFY(info->activeCpu >= 0);
        QVERIFY(!info->allowedCpus.isEmpty());
#endif
    }

    void testStructuredJsonTaskFlagsAndDependParsing() {
        using namespace gridlock::core::hpc;

        const QByteArray taskJson = R"JSON({
          "api_version": 201811,
          "tasks": [
            {
              "task_id": 100, "omp_thread_num": 0, "state": "executing", "label": "init_tile",
              "tied": true, "final": false,
              "depends": [
                {"kind": "out", "address": "0x70001000", "expr": "tile[0]"}
              ]
            },
            {
              "task_id": 101, "parent_task_id": 100, "omp_thread_num": -1, "state": "queued", "label": "solve_tile",
              "untied": true, "final": true,
              "depends": [
                {"kind": "in", "address": "0x70001000", "expr": "tile[0]", "blocker_task_id": 100, "satisfied": false},
                {"kind": "inout", "address": "0x70002000", "expr": "rhs[0]", "satisfied": true}
              ]
            }
          ]
        })JSON";

        const OmpdSnapshot snap = OmpdInspector::parseStructuredOmpdJson(taskJson, true);
        QCOMPARE(snap.tasks.size(), 2);
        QVERIFY(snap.tasks[0].isTied);
        QVERIFY(!snap.tasks[0].isFinal);
        QCOMPARE(snap.tasks[0].dependencies.size(), 1);
        QCOMPARE(snap.tasks[0].dependencies[0].kind, OmpTaskDependKind::Out);
        QCOMPARE(snap.tasks[0].dependencies[0].address, 0x70001000ULL);
        QCOMPARE(snap.tasks[0].dependencies[0].expression, QStringLiteral("tile[0]"));

        QVERIFY(!snap.tasks[1].isTied);
        QVERIFY(snap.tasks[1].isFinal);
        QCOMPARE(snap.tasks[1].dependencies.size(), 2);
        QCOMPARE(snap.tasks[1].dependencies[0].kind, OmpTaskDependKind::In);
        QCOMPARE(snap.tasks[1].dependencies[0].blockerTaskId, 100ULL);
        QVERIFY(!snap.tasks[1].dependencies[0].satisfied);
        QCOMPARE(snap.tasks[1].dependencies[1].kind, OmpTaskDependKind::InOut);
        QVERIFY(snap.tasks[1].dependencies[1].satisfied);

        // Non-object entries in locks/depends must be ignored cleanly (no false runtime flag or negative wrap).
        const QByteArray malformed = R"JSON({
          "locks": [null, 42, "bad"],
          "tasks": [{"task_id": 5, "depends": [null, {"kind": "in", "blocker_task_id": -7}]}]
        })JSON";
        const OmpdSnapshot badSnap = OmpdInspector::parseStructuredOmpdJson(malformed, true);
        QCOMPARE(badSnap.locks.size(), 0);
        QCOMPARE(badSnap.tasks.size(), 1);
        QCOMPARE(badSnap.tasks[0].dependencies.size(), 1);
        QCOMPARE(badSnap.tasks[0].dependencies[0].blockerTaskId, 0ULL);
    }

    void testGdbTargetIdLwpFlowsToOpenMpAffinityWithoutLogicalFallback() {
        using namespace gridlock::core::hpc;

        // 1. Live GDB/MI target-id LWP must flow into OmpdInspector and ThreadAffinityProbe
        //    even when GDB also reports a clean thread `name` without "(LWP ...)".
        gridlock::GdbRankCoordinator coord;
        coord.initializeMockSession(1);
        QVector<ThreadEntry> parsedThreads;
        QObject::connect(&coord, &gridlock::GdbRankCoordinator::threadsUpdated, &coord,
                         [&](int, const QVector<ThreadEntry>& threads) { parsedThreads = threads; });

#ifdef __linux__
        const qint64 livePid = static_cast<qint64>(::getpid());
        const qint64 liveTid = static_cast<qint64>(::syscall(SYS_gettid));
#else
        const qint64 livePid = 4242;
        const qint64 liveTid = 1094746;
#endif
        coord.processGdbOutput(
            0,
            QStringLiteral("203^done,threads=["
                           "{id=\"2\",target-id=\"Thread 0x7ffff7d2c6c0 (LWP %1)\",name=\"hpc_c_omp_paral\","
                           "frame={level=\"0\",addr=\"0x0000000000401200\",func=\"work._omp_fn.0\","
                           "file=\"omp_parallel.c\",line=\"24\"},state=\"stopped\"}],current-thread-id=\"2\"\n")
                .arg(liveTid));
        QCOMPARE(parsedThreads.size(), 1);
        QCOMPARE(parsedThreads[0].threadId, 2);
        QCOMPARE(parsedThreads[0].name, QStringLiteral("hpc_c_omp_paral"));
        QCOMPARE(parsedThreads[0].targetId, QStringLiteral("Thread 0x7ffff7d2c6c0 (LWP %1)").arg(liveTid));
        QCOMPARE(parsedThreads[0].osTid, static_cast<int64_t>(liveTid));

        StackFrameEntry f0;
        f0.level = 0;
        f0.function = QStringLiteral("work._omp_fn.0");
        f0.file = QStringLiteral("omp_parallel.c");
        f0.line = 24;
        f0.address = 0x401200ULL;
        QHash<int, QVector<StackFrameEntry>> stacks;
        stacks.insert(2, {f0});

        OmpdInspector inspector;
        const OmpdSnapshot snap = inspector.inspectFromDebuggerThreads(parsedThreads, stacks, true);
        QCOMPARE(snap.regions.size(), 1);
        QCOMPARE(snap.regions[0].teams.size(), 1);
        QCOMPARE(snap.regions[0].teams[0].threads.size(), 1);
        QCOMPARE(snap.regions[0].teams[0].threads[0].debuggerThreadId, 2);
        QCOMPARE(snap.regions[0].teams[0].threads[0].osTid, liveTid);

#ifdef __linux__
        const AffinityReport report = ThreadAffinityProbe::probeSnapshot(livePid, snap);
        QVERIFY(report.hasAffinityData);
        const auto* aff = report.findByOsTid(liveTid);
        QVERIFY(aff != nullptr);
        QVERIFY(aff->activeCpu >= 0);
        QVERIFY(!aff->allowedCpus.isEmpty());
        QVERIFY(aff->status != OmpAffinityStatus::Unknown);
#else
        Q_UNUSED(livePid);
#endif

        // 2. A thread with only a clean name and no targetId/osTid must yield osTid == 0 (never logical threadId).
        ThreadEntry cleanOnly;
        cleanOnly.threadId = 2;
        cleanOnly.name = QStringLiteral("hpc_c_omp_paral");
        cleanOnly.state = QStringLiteral("stopped");
        const OmpdSnapshot cleanSnap = inspector.inspectFromDebuggerThreads({cleanOnly}, stacks, true);
        QCOMPARE(cleanSnap.regions.size(), 1);
        QCOMPARE(cleanSnap.regions[0].teams.size(), 1);
        QCOMPARE(cleanSnap.regions[0].teams[0].threads.size(), 1);
        QCOMPARE(cleanSnap.regions[0].teams[0].threads[0].osTid, 0);
    }
};

int run_omp_task_affinity(int argc, char** argv) {
    TestOmpTaskAffinity tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_omp_task_affinity.moc"
