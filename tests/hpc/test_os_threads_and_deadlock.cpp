/**
 * @file test_os_threads_and_deadlock.cpp
 * @brief Unit and offscreen UI tests for DeadlockDetector, OsThreadTracker, libgridlock_pthread.so,
 *        and OsThreadsView.
 */

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/hpc/threads/DeadlockDetector.hpp"
#include "../../src/core/hpc/threads/GridlockPthreadTrace.h"
#include "../../src/core/hpc/threads/OsThreadTracker.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/views/threads/OsThreadsView.hpp"

#include <QApplication>
#include <QFrame>
#include <QProcess>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace gridlock::core::hpc::threads;

class TestOsThreadsAndDeadlock final : public QObject {
  Q_OBJECT

 private slots:
  void testDeadlockDetectorNoCycleTwoThreadThreeThreadAndInversion() {
    // 1. No cycle: T1 holds M1, T2 waits on M1, T1 is running.
    {
      OsThreadRecord t1;
      t1.rank = 0; t1.osTid = 101; t1.state = OsThreadState::Running; t1.heldMutexes = {0x1000};
      OsThreadRecord t2;
      t2.rank = 0; t2.osTid = 102; t2.state = OsThreadState::BlockedOnMutex; t2.waitingOnMutex = 0x1000;
      MutexContentionRecord m1;
      m1.rank = 0; m1.mutexAddr = 0x1000; m1.ownerTid = 101; m1.waiters = {102};
      QVERIFY(DeadlockDetector::detectCycles({t1, t2}, {m1}, 5000).isEmpty());
    }

    // 2. 2-thread AB-BA deadlock cycle: T2 -> M1 -> T3 -> M2 -> T2.
    {
      OsThreadRecord t2;
      t2.rank = 0; t2.osTid = 2; t2.state = OsThreadState::BlockedOnMutex;
      t2.heldMutexes = {0x2000}; t2.waitingOnMutex = 0x1000; t2.waitStartNs = 1000;
      OsThreadRecord t3;
      t3.rank = 0; t3.osTid = 3; t3.state = OsThreadState::BlockedOnMutex;
      t3.heldMutexes = {0x1000}; t3.waitingOnMutex = 0x2000; t3.waitStartNs = 1500;
      MutexContentionRecord m1; m1.rank = 0; m1.mutexAddr = 0x1000; m1.name = QStringLiteral("M1"); m1.ownerTid = 3;
      MutexContentionRecord m2; m2.rank = 0; m2.mutexAddr = 0x2000; m2.name = QStringLiteral("M2"); m2.ownerTid = 2;
      const auto cycles = DeadlockDetector::detectCycles({t2, t3}, {m1, m2}, 6000);
      QCOMPARE(cycles.size(), 1);
      QCOMPARE(cycles[0].threadTids, (QVector<int64_t>{2, 3}));
      QCOMPARE(cycles[0].mutexAddrs, (QVector<uint64_t>{0x1000, 0x2000}));
      QCOMPARE(cycles[0].maxWaitNs, 5000ULL);
      QCOMPARE(cycles[0].summary, QStringLiteral("T2 -> M1 -> T3 -> M2 -> T2"));
    }

    // 3. 3-thread cycle: T10 -> M1 -> T20 -> M2 -> T30 -> M3 -> T10.
    {
      OsThreadRecord t10, t20, t30;
      t10.osTid = 10; t10.state = OsThreadState::BlockedOnMutex; t10.waitingOnMutex = 0x1;
      t20.osTid = 20; t20.state = OsThreadState::BlockedOnMutex; t20.waitingOnMutex = 0x2;
      t30.osTid = 30; t30.state = OsThreadState::BlockedOnMutex; t30.waitingOnMutex = 0x3;
      MutexContentionRecord m1, m2, m3;
      m1.mutexAddr = 0x1; m1.ownerTid = 20;
      m2.mutexAddr = 0x2; m2.ownerTid = 30;
      m3.mutexAddr = 0x3; m3.ownerTid = 10;
      const auto cycles = DeadlockDetector::detectCycles({t10, t20, t30}, {m1, m2, m3}, 9000);
      QCOMPARE(cycles.size(), 1);
      QCOMPARE(cycles[0].threadTids, (QVector<int64_t>{10, 20, 30}));
    }

    // 4. Non-deadlocking lock-order inversion warning (AB-BA across time).
    {
      DeadlockDetector det;
      det.recordLockAcquisition(0, 10, {0xAA}, 0xBB);
      QVERIFY(det.inversions().isEmpty());
      det.recordLockAcquisition(0, 11, {0xBB}, 0xAA);
      QCOMPARE(det.inversions().size(), 1);
      QCOMPARE(det.inversions()[0].mutexA, 0xAAULL);
      QCOMPARE(det.inversions()[0].mutexB, 0xBBULL);
      QCOMPARE(det.inversions()[0].firstObservedTid, 10);
      QCOMPARE(det.inversions()[0].invertedTid, 11);
    }
  }

  void testOsThreadTrackerLifecycleContentionAndDebuggerMerge() {
    OsThreadTracker tracker;
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 1000 0 500 2 7f01 400 0 0 0 worker_a")));
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 2000 0 501 2 7f02 400 0 0 0 worker_b")));

    // T500 acquires mutex 0xdead, then T501 contends on 0xdead and waits 500us.
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 3000 0 500 10 7f01 0 dead 0 0 worker_a")));
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 3100 0 500 11 7f01 0 dead 100 0 worker_a")));
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 3200 0 501 10 7f02 0 dead 0 0 worker_b")));

    // Verify BlockedOnMutex state while contending.
    auto threads = tracker.threads();
    QCOMPARE(threads.size(), 2);
    QCOMPARE(threads[1].osTid, 501);
    QCOMPARE(threads[1].state, OsThreadState::BlockedOnMutex);
    QCOMPARE(threads[1].waitingOnMutex, 0xdeadULL);

    // T500 unlocks, T501 acquires with 500000ns wait, then waits on condvar 0xcafe and exits.
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 3500 0 500 13 7f01 0 dead 0 0 worker_a")));
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 3700 0 501 11 7f02 0 dead 500000 0 worker_b")));
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 4000 0 501 20 7f02 0 cafe 57005 0 worker_b")));
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 4100 0 500 22 7f01 0 cafe 0 0 worker_a")));
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 4600 0 501 21 7f02 0 cafe 600000 0 worker_b")));
    QVERIFY(tracker.ingestTraceLine(QStringLiteral("E 5000 0 501 3 7f02 0 0 0 0 worker_b")));

    const auto mutexes = tracker.mutexes();
    QCOMPARE(mutexes.size(), 1);
    QCOMPARE(mutexes[0].lockCount, 2ULL);
    QCOMPARE(mutexes[0].contentionCount, 1ULL);
    QCOMPARE(mutexes[0].maxWaitNs, 500000ULL);

    const auto condvars = tracker.condvars();
    QCOMPARE(condvars.size(), 1);
    QCOMPARE(condvars[0].waitCount, 1ULL);
    QCOMPARE(condvars[0].signalCount, 1ULL);
    QCOMPARE(condvars[0].totalWaitNs, 600000ULL);

    // Merge debugger -thread-info snapshot with LWP descriptor.
    ThreadEntry dbgEntry;
    dbgEntry.threadId = 2;
    dbgEntry.name = QStringLiteral("Thread 0x7f01 (LWP 500)");
    dbgEntry.state = QStringLiteral("stopped");
    dbgEntry.topFrameSummary = QStringLiteral("solve_step @ solver.cpp:42");
    tracker.ingestDebuggerThreads(0, {dbgEntry});

    threads = tracker.threads();
    QCOMPARE(threads[0].osTid, 500);
    QCOMPARE(threads[0].debuggerThreadId, 2);
    QCOMPARE(threads[0].frameFunction, QStringLiteral("solve_step"));
    QCOMPARE(threads[0].frameFile, QStringLiteral("solver.cpp"));
    QCOMPARE(threads[0].frameLine, 42);
    QCOMPARE(threads[1].state, OsThreadState::Exited);
  }

  void testLdPreloadPthreadSmokeCapture() {
#if defined(__linux__) && defined(GRIDLOCK_PTHREAD_SMOKE_BIN)
    const QString preloadSo = OsThreadTracker::resolvePthreadLibraryPath();
    const QString smokeBin = QStringLiteral(GRIDLOCK_PTHREAD_SMOKE_BIN);
    if (preloadSo.isEmpty() || !QFileInfo::exists(smokeBin)) {
      QSKIP("libgridlock_pthread.so or pthread_contention_smoke binary unavailable");
    }

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString traceFile = tmpDir.filePath(QStringLiteral("pthread_smoke.trace"));

    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LD_PRELOAD"), preloadSo);
    env.insert(QStringLiteral(GRIDLOCK_PTHREAD_TRACE_FILE_ENV), traceFile);
    env.insert(QStringLiteral(GRIDLOCK_PTHREAD_RANK_ENV), QStringLiteral("0"));
    proc.setProcessEnvironment(env);
    proc.start(smokeBin, {});
    QVERIFY2(proc.waitForFinished(10000), "pthread_contention_smoke timed out under LD_PRELOAD");
    QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
    QCOMPARE(proc.exitCode(), 0);

    OsThreadTracker tracker;
    qint64 offset = 0;
    const int ingested = tracker.pollTraceFile(traceFile, &offset);
    QVERIFY2(ingested >= 6, qPrintable(QStringLiteral("Expected >= 6 trace events, got %1").arg(ingested)));
    QVERIFY2(tracker.threads().size() >= 2, "Expected at least 2 tracked OS threads");
    QVERIFY2(!tracker.mutexes().isEmpty(), "Expected captured mutex events");
    QVERIFY2(!tracker.condvars().isEmpty(), "Expected captured condvar events");
#else
    QSKIP("Linux LD_PRELOAD smoke test only enabled on Linux builds");
#endif
  }

  void testOsThreadsViewEmptyStateThemeAndDeadlockAlert() {
    gridlock::ui::OsThreadsView view;
    view.resize(780, 420);
    view.show();
    QApplication::processEvents();

    QVERIFY(view.threadsTable() != nullptr);
    QVERIFY(view.locksTable() != nullptr);
    QVERIFY(view.alertBanner() != nullptr);
    QCOMPARE(view.threadsTable()->rowCount(), 0);
    QVERIFY(!view.alertBanner()->isVisible());

    // Switch dark/light theme cleanly.
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    tm.setTheme(QStringLiteral("solarized_light"));
    QApplication::processEvents();
    tm.setTheme(QStringLiteral("nord_dark"));
    QApplication::processEvents();
    if (!origTheme.isEmpty()) tm.setTheme(origTheme);

    // Feed a 2-thread AB-BA deadlock and verify alert banner + focus chip signal.
    QVERIFY(view.ingestTraceLine(QStringLiteral("E 100 0 201 2 7a01 200 0 0 0 worker_1")));
    QVERIFY(view.ingestTraceLine(QStringLiteral("E 110 0 202 2 7a02 200 0 0 0 worker_2")));
    QVERIFY(view.ingestTraceLine(QStringLiteral("E 200 0 201 11 7a01 0 aaa1 0 0 worker_1")));
    QVERIFY(view.ingestTraceLine(QStringLiteral("E 210 0 202 11 7a02 0 bbb2 0 0 worker_2")));
    QVERIFY(view.ingestTraceLine(QStringLiteral("E 300 0 201 10 7a01 0 bbb2 0 0 worker_1")));
    QVERIFY(view.ingestTraceLine(QStringLiteral("E 310 0 202 10 7a02 0 aaa1 0 0 worker_2")));
    QApplication::processEvents();

    QCOMPARE(view.threadsTable()->rowCount(), 2);
    QCOMPARE(view.locksTable()->rowCount(), 2);
    QVERIFY2(view.alertBanner()->isVisible(), "Deadlock banner must be visible on 2-thread cycle");

    QSignalSpy focusSpy(&view, &gridlock::ui::OsThreadsView::focusThreadRequested);
    QPushButton* chip = nullptr;
    for (QPushButton* b : view.alertBanner()->findChildren<QPushButton*>()) {
      if (b->property("gl_thread_chip").toBool()) {
        chip = b;
        break;
      }
    }
    QVERIFY(chip != nullptr);
    chip->click();
    QCOMPARE(focusSpy.count(), 1);
  }

  void testGdbTargetIdLwpDeduplicatesWithLdPreloadKernelTid() {
    OsThreadTracker tracker;
    // LD_PRELOAD trace record arrives first for real kernel TID 1124780.
    QVERIFY(tracker.ingestTraceLine(
        QStringLiteral("E 1000 0 1124780 2 7ffff7d2c6c0 1124780 0 0 0 hpc_c_omp_paral")));
    QCOMPARE(tracker.threads().size(), 1);

    // GDB -thread-info arrives with logical id="1", real LWP 1124780 in target-id, and clean name.
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(1);
    QVector<ThreadEntry> gdbThreads;
    QObject::connect(&coord, &gridlock::GdbRankCoordinator::threadsUpdated, &coord,
                     [&](int, const QVector<ThreadEntry>& threads) { gdbThreads = threads; });
    coord.processGdbOutput(
        0,
        QStringLiteral("203^done,threads=["
                       "{id=\"1\",target-id=\"Thread 0x7ffff7d2c6c0 (LWP 1124780)\",name=\"hpc_c_omp_paral\","
                       "frame={level=\"0\",addr=\"0x0000000000401100\",func=\"main\","
                       "file=\"omp_parallel.c\",line=\"10\"},state=\"stopped\"}],current-thread-id=\"1\"\n"));
    QCOMPARE(gdbThreads.size(), 1);

    tracker.ingestDebuggerThreads(0, gdbThreads);

    const auto rows = tracker.threads();
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows[0].osTid, 1124780);
    QCOMPARE(rows[0].debuggerThreadId, 1);
    QCOMPARE(rows[0].pthreadId, 0x7ffff7d2c6c0ULL);
    QCOMPARE(rows[0].frameFunction, QStringLiteral("main"));

    // Reverse arrival order: GDB -thread-info arrives first, LD_PRELOAD arrives second.
    OsThreadTracker reverseTracker;
    reverseTracker.ingestDebuggerThreads(0, gdbThreads);
    QVERIFY(reverseTracker.ingestTraceLine(
        QStringLiteral("E 1000 0 1124780 2 7ffff7d2c6c0 1124780 0 0 0 hpc_c_omp_paral")));
    const auto revRows = reverseTracker.threads();
    QCOMPARE(revRows.size(), 1);
    QCOMPARE(revRows[0].osTid, 1124780);
    QCOMPARE(revRows[0].debuggerThreadId, 1);
    QCOMPARE(revRows[0].pthreadId, 0x7ffff7d2c6c0ULL);
  }
};

QTEST_MAIN(TestOsThreadsAndDeadlock)
#include "test_os_threads_and_deadlock.moc"
