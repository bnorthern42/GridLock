/**
 * @file test_gdb_crash_resilience.cpp
 * @brief Headless QTest suite for mid-run GDB worker crash unwinding, pending MI rejection, and barrier recovery.
 */

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <csignal>

#include "../../src/RankState.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/hpc/system/HpcIpcCleaner.hpp"

using gridlock::GdbRankCoordinator;
using gridlock::RankExecutionState;
using gridlock::RankState;

class TestGdbCrashResilience : public QObject {
    Q_OBJECT

private slots:
    void testMidRunGdbCrashRejectsPendingCallbacksAndUnblocksPeers() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        // Minimal fake GDB script that stays alive reading stdin until killed with SIGKILL.
        const QString fakeGdb = tmpDir.filePath(QStringLiteral("fake_gdb.sh"));
        {
            QFile f(fakeGdb);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(
                "#!/bin/sh\n"
                "echo '=thread-group-added,id=\"i1\"'\n"
                "echo '(gdb) '\n"
                "while IFS= read -r line; do\n"
                "  case \"$line\" in\n"
                "    *-gdb-exit*) exit 0 ;;\n"
                "  esac\n"
                "done\n");
            f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        }

        // Launch 4 real fake-GDB worker processes via attachToRemoteTargets (one QProcess per rank).
        GdbRankCoordinator coord;
        QList<gridlock::RemoteTargetSpec> targets;
        for (int r = 0; r < 4; ++r) {
            gridlock::RemoteTargetSpec spec;
            spec.endpoint = QStringLiteral("localhost:%1").arg(22000 + r);
            spec.gdbBinary = fakeGdb;
            targets.append(spec);
        }
        QVERIFY2(coord.attachToRemoteTargets(targets), "Must spawn 4 fake GDB workers");
        QCOMPARE(coord.processCount(), 4);

        // Transition all 4 ranks into stopped state so inspection/memory/step MI commands are accepted.
        for (int r = 0; r < 4; ++r) {
            coord.processGdbOutput(
                r, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",func=\"main\",fullname=\"/tmp/app.cpp\",line=\"12\",args=[]}\n"));
        }

        // Queue in-flight MI requests on Rank 2 (plugin memory read + write + pending breakpoint barrier).
        QSignalSpy memReadSpy(&coord, &GdbRankCoordinator::pluginMemoryChunkReady);
        QSignalSpy memWriteSpy(&coord, &GdbRankCoordinator::pluginMemoryWriteDone);
        QSignalSpy crashSpy(&coord, &GdbRankCoordinator::rankProcessCrashed);
        QSignalSpy consoleSpy(&coord, &IBackendCoordinator::debuggerConsoleOutput);

        coord.sendPluginMemoryRead(2, 7001, 0x404000ULL, 16);
        coord.sendPluginMemoryWrite(2, 7002, 0x404000ULL, QByteArray::fromHex("deadbeef"));

        // Kill Rank 2's GDB worker process abnormally with SIGKILL and measure unwinding latency.
        const qint64 rank2GdbPid = coord.gdbWorkerPidForRank(2);
        QVERIFY2(rank2GdbPid > 0, "Rank 2 must report a live GDB worker PID");

        QElapsedTimer timer;
        timer.start();
        QCOMPARE(::kill(static_cast<pid_t>(rank2GdbPid), SIGKILL), 0);

        QTRY_VERIFY_WITH_TIMEOUT(crashSpy.count() >= 1, 500);
        const qint64 elapsedMs = timer.elapsed();
        QVERIFY2(elapsedMs < 500, qPrintable(QStringLiteral("Crash unwinding took %1ms (>= 500ms)").arg(elapsedMs)));

        // 1. Rank 2's in-flight MI callbacks must have been rejected with an error instead of hanging.
        QCOMPARE(crashSpy.first().at(0).toInt(), 2);
        QVERIFY(crashSpy.first().at(1).toString().contains(QStringLiteral("terminated unexpectedly"), Qt::CaseInsensitive));
        QCOMPARE(memReadSpy.count(), 1);
        QCOMPARE(memReadSpy.first().at(0).toInt(), 2);
        QCOMPARE(memReadSpy.first().at(1).toInt(), 7001);
        QVERIFY(!memReadSpy.first().at(3).toString().isEmpty());
        QCOMPARE(memWriteSpy.count(), 1);
        QCOMPARE(memWriteSpy.first().at(0).toInt(), 2);
        QCOMPARE(memWriteSpy.first().at(1).toInt(), 7002);
        QVERIFY(!memWriteSpy.first().at(2).toString().isEmpty());

        // 2. Rank 2 transitions cleanly to Exited (non-participating) with console diagnostic.
        QVERIFY(coord.getRankState(2).executionState() == RankExecutionState::Exited);
        QVERIFY(!coord.isRankActiveForCoordination(2));
        bool sawCrashConsole = false;
        for (int i = 0; i < consoleSpy.count(); ++i) {
            if (consoleSpy.at(i).at(0).toInt() == 2 &&
                consoleSpy.at(i).at(1).toString().contains(QStringLiteral("terminated unexpectedly"), Qt::CaseInsensitive)) {
                sawCrashConsole = true;
                break;
            }
        }
        QVERIFY2(sawCrashConsole, "GDB crash must log a clear diagnostic to debuggerConsoleOutput");

        // 3. Surviving Ranks 0, 1, 3 remain active and stepAll() dispatches only to live ranks (never dead Rank 2).
        QVERIFY(coord.isRankActiveForCoordination(0));
        QVERIFY(coord.isRankActiveForCoordination(1));
        QVERIFY(coord.isRankActiveForCoordination(3));
        QSet<int> steppedRanks;
        connect(&coord, &GdbRankCoordinator::commandSentToGdb, this, [&](int r, const QString& cmd) {
            if (cmd.contains(QStringLiteral("-exec-next"))) steppedRanks.insert(r);
        });
        coord.stepAll();
        QVERIFY(steppedRanks.contains(0));
        QVERIFY(steppedRanks.contains(1));
        QVERIFY(!steppedRanks.contains(2));
        QVERIFY(steppedRanks.contains(3));

        // 4. Shared-memory cleanup runs safely on an isolated shm directory without errors.
        const QString fakeShm = tmpDir.filePath(QStringLiteral("fake_shm"));
        QVERIFY(QDir().mkpath(fakeShm));
        {
            QFile sf(QDir(fakeShm).filePath(QStringLiteral("vader_segment.test.999999")));
            QVERIFY(sf.open(QIODevice::WriteOnly));
            sf.write("x");
        }
        const auto shmRes = gridlock::core::HpcIpcCleaner::cleanHpcFabricRemnants(fakeShm);
        QVERIFY(shmRes.errors.isEmpty());

        coord.terminateAllSessions();
    }
};

QTEST_MAIN(TestGdbCrashResilience)
#include "test_gdb_crash_resilience.moc"
