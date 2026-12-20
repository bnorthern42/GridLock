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
#include <unistd.h>

#include "../../src/RankState.hpp"
#include "../../src/core/hpc/gdb/GdbMiTranscriptRecorder.hpp"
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

    void testPartialRankCrashDuringMultiRankStepKeepsSurvivorsResponsive() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        // Surviving ranks reply *running -> *stopped at incremented line on every -exec-next.
        const QString healthyGdb = tmpDir.filePath(QStringLiteral("healthy_gdb.sh"));
        {
            QFile f(healthyGdb);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(
                "#!/bin/sh\n"
                "echo '=thread-group-added,id=\"i1\"'\n"
                "echo '(gdb) '\n"
                "line_num=20\n"
                "while IFS= read -r line; do\n"
                "  case \"$line\" in\n"
                "    *-exec-next*)\n"
                "      line_num=$((line_num + 1))\n"
                "      echo '*running,thread-id=\"all\"'\n"
                "      echo \"*stopped,reason=\\\"end-stepping-range\\\",frame={addr=\\\"0x401200\\\",func=\\\"step_fn\\\",fullname=\\\"/tmp/step.cpp\\\",line=\\\"${line_num}\\\",args=[]}\"\n"
                "      echo '(gdb) '\n"
                "      ;;\n"
                "    *-gdb-exit*) exit 0 ;;\n"
                "  esac\n"
                "done\n");
            QVERIFY(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        }

        // Rank 1's GDB crashes abruptly via SIGKILL as soon as it receives -exec-next mid-step.
        const QString crashingGdb = tmpDir.filePath(QStringLiteral("crashing_gdb.sh"));
        {
            QFile f(crashingGdb);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(
                "#!/bin/sh\n"
                "echo '=thread-group-added,id=\"i1\"'\n"
                "echo '(gdb) '\n"
                "while IFS= read -r line; do\n"
                "  case \"$line\" in\n"
                "    *-exec-next*) kill -9 $$ ;;\n"
                "    *-gdb-exit*) exit 0 ;;\n"
                "  esac\n"
                "done\n");
            QVERIFY(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        }

        GdbRankCoordinator coord;
        QList<gridlock::RemoteTargetSpec> targets;
        for (int r = 0; r < 4; ++r) {
            gridlock::RemoteTargetSpec spec;
            spec.endpoint = QStringLiteral("localhost:%1").arg(22100 + r);
            spec.gdbBinary = (r == 1) ? crashingGdb : healthyGdb;
            targets.append(spec);
        }
        QVERIFY(coord.attachToRemoteTargets(targets));
        for (int r = 0; r < 4; ++r) {
            coord.processGdbOutput(
                r, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401100\",func=\"step_fn\",fullname=\"/tmp/step.cpp\",line=\"20\",args=[]}\n"));
        }

        QSignalSpy crashSpy(&coord, &GdbRankCoordinator::rankProcessCrashed);
        coord.stepAll();

        // Rank 1 crashes mid-step while surviving Ranks 0, 2, and 3 advance cleanly to line 21.
        QTRY_VERIFY_WITH_TIMEOUT(crashSpy.count() >= 1, 3000);
        QCOMPARE(crashSpy.first().at(0).toInt(), 1);
        QCOMPARE(coord.getRankState(1).executionState(), RankExecutionState::Exited);
        QVERIFY(!coord.isRankActiveForCoordination(1));

        for (int survivor : {0, 2, 3}) {
            QTRY_COMPARE_WITH_TIMEOUT(coord.getRankState(survivor).currentLine, 21, 3000);
            QVERIFY(coord.isRankActiveForCoordination(survivor));
        }

        // Subsequent stepAll() advances only surviving ranks to line 22 without touching dead Rank 1.
        coord.stepAll();
        for (int survivor : {0, 2, 3}) {
            QTRY_COMPARE_WITH_TIMEOUT(coord.getRankState(survivor).currentLine, 22, 3000);
        }
        QCOMPARE(coord.getRankState(1).executionState(), RankExecutionState::Exited);

        coord.terminateAllSessions();
    }

    void testGdbMiTranscriptRecorderRotationTruncationAndWriteFailures() {
        using gridlock::core::GdbMiTranscriptRecorder;

        // 1. Line-count rotation retains only the latest maxLines entries.
        GdbMiTranscriptRecorder rec(4u, 64u * 1024u);
        rec.setGridLockVersion(QStringLiteral("0.17.5"));
        rec.setMpiLauncherMode(QStringLiteral("openmpi"));
        rec.record(0, false, QStringLiteral("~\"GNU gdb (GDB) 15.1\\n\""));
        for (int i = 0; i < 8; ++i) {
            rec.record(i % 2, (i % 2) == 0, QStringLiteral("10%1-exec-next").arg(i));
        }
        QCOMPARE(rec.entryCount(), size_t{4u});
        const QString lineRotated = rec.exportSanitizedTranscript();
        QVERIFY(lineRotated.contains(QStringLiteral("# Recorded Entries: 4")));
        QVERIFY(lineRotated.contains(QStringLiteral("GNU gdb (GDB) 15.1")));
        QVERIFY(!lineRotated.contains(QStringLiteral("100-exec-next")));
        QVERIFY(lineRotated.contains(QStringLiteral("107-exec-next")));

        // 2. Byte-budget rotation + oversized single-line truncation + dynamic setMaxLimits eviction.
        GdbMiTranscriptRecorder byteRec(100u, 220u);
        byteRec.record(0, true, QStringLiteral("-gdb-set environment API_KEY=super_secret_token_999"));
        byteRec.record(0, false, QString(512, QLatin1Char('A')));
        QVERIFY(byteRec.totalBytes() <= 220u);
        QCOMPARE(byteRec.entryCount(), size_t{1u});
        const QString truncOut = byteRec.exportSanitizedTranscript();
        QVERIFY(truncOut.contains(QStringLiteral("...[truncated]")));

        GdbMiTranscriptRecorder::SanitizeContext ctx;
        ctx.homeDir = QStringLiteral("/home/alice");
        ctx.userName = QStringLiteral("alice");
        ctx.hostName = QStringLiteral("frontier-login01");
        const QString redactedEnv = GdbMiTranscriptRecorder::sanitizeLine(
            QStringLiteral("42-gdb-set environment AWS_SECRET_ACCESS_KEY=hunter2"), ctx);
        QCOMPARE(redactedEnv, QStringLiteral("42-gdb-set environment AWS_SECRET_ACCESS_KEY=<REDACTED>"));
        const QString redactedPath = GdbMiTranscriptRecorder::sanitizeLine(
            QStringLiteral("alice@frontier-login01:/home/alice/project/app.cpp"), ctx);
        QVERIFY(!redactedPath.contains(QStringLiteral("alice")));
        QVERIFY(!redactedPath.contains(QStringLiteral("frontier-login01")));
        QVERIFY(redactedPath.contains(QStringLiteral("<USER>@<HOST>")));

        byteRec.setMaxLimits(1u, 100u);
        QVERIFY(byteRec.totalBytes() <= 100u);

        // 3. exportToFile success + write-failure handling (missing parent dir, directory target, read-only dir).
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        QString err;
        const QString goodFile = tmpDir.filePath(QStringLiteral("trace.log"));
        QVERIFY2(rec.exportToFile(goodFile, &err, ctx), qPrintable(err));
        QVERIFY(QFileInfo::exists(goodFile));

        err.clear();
        QVERIFY(!rec.exportToFile(tmpDir.filePath(QStringLiteral("no_such_subdir/trace.log")), &err, ctx));
        QVERIFY(!err.isEmpty());

        err.clear();
        QVERIFY(!rec.exportToFile(tmpDir.path(), &err, ctx));
        QVERIFY(!err.isEmpty());

        if (::geteuid() != 0) {
            const QString roDir = tmpDir.filePath(QStringLiteral("readonly_dir"));
            QVERIFY(QDir().mkpath(roDir));
            QVERIFY(QFile::setPermissions(roDir, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
            auto restorePerm = qScopeGuard([&roDir]() {
                QFile::setPermissions(roDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
            });
            err.clear();
            QVERIFY(!rec.exportToFile(QDir(roDir).filePath(QStringLiteral("blocked.log")), &err, ctx));
            QVERIFY(!err.isEmpty());
            QVERIFY(!QFileInfo::exists(QDir(roDir).filePath(QStringLiteral("blocked.log"))));
        }
    }
};

QTEST_MAIN(TestGdbCrashResilience)
#include "test_gdb_crash_resilience.moc"
