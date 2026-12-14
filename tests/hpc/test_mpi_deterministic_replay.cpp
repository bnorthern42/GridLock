/// @file test_mpi_deterministic_replay.cpp
/// @brief Unit tests for `MpiDeterministicReplay` binary trace format, workspace discovery,
///        corrupt-file validation, and PMPI environment variable generation.

#include "core/mpi/MpiDeterministicReplay.hpp"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace gridlock::core::mpi;

class TestMpiDeterministicReplay : public QObject {
    Q_OBJECT

private slots:
    void testTraceRoundTripAndWorkspaceDiscovery() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString wsRoot = tmp.path();

        MpiReplayTrace t0;
        t0.rank = 0;
        t0.worldSize = 4;
        t0.events = {
            {0u, MpiReplayOpKind::Recv, 2, 100, -1, 1, true, true, false},
            {1u, MpiReplayOpKind::Test, -1, -1, 0, 1, false, false, false},
            {2u, MpiReplayOpKind::Test, 3, 101, 1, 1, false, false, true},
            {3u, MpiReplayOpKind::Waitany, 1, 55, 2, 1, true, false, false},
            {4u, MpiReplayOpKind::Waitsome, 2, 77, 0, 2, false, false, false},
            {5u, MpiReplayOpKind::Waitsome, 3, 78, 1, 2, false, false, false},
        };

        const QString p0 = MpiDeterministicReplay::traceFilePath(wsRoot, 0);
        QVERIFY(p0.endsWith(QStringLiteral(".gridlock/mpi_replay_rank_0.bin")));
        QString err;
        QVERIFY2(MpiDeterministicReplay::saveTrace(p0, t0, &err), qPrintable(err));
        QVERIFY(MpiDeterministicReplay::hasRecordedTraces(wsRoot, 8));

        const auto loaded = MpiDeterministicReplay::loadTrace(p0, &err);
        QVERIFY2(loaded.has_value(), qPrintable(err));
        QCOMPARE(loaded->rank, 0);
        QCOMPARE(loaded->worldSize, 4);
        QCOMPARE(loaded->events.size(), 6);
        QCOMPARE(loaded->events[0].opKind, MpiReplayOpKind::Recv);
        QCOMPARE(loaded->events[0].sourceRank, 2);
        QCOMPARE(loaded->events[0].tag, 100);
        QVERIFY(loaded->events[0].wasAnySource && loaded->events[0].wasAnyTag);
        QCOMPARE(loaded->events[1].opKind, MpiReplayOpKind::Test);
        QCOMPARE(loaded->events[1].completedIndex, 0);
        QVERIFY(!loaded->events[1].testCompleted);
        QCOMPARE(loaded->events[2].completedIndex, 1);
        QVERIFY(loaded->events[2].testCompleted);
        QCOMPARE(loaded->events[3].opKind, MpiReplayOpKind::Waitany);
        QCOMPARE(loaded->events[3].completedIndex, 2);
        QCOMPARE(loaded->events[4].opKind, MpiReplayOpKind::Waitsome);
        QCOMPARE(loaded->events[4].batchCount, 2);
        QCOMPARE(loaded->events[5].completedIndex, 1);

        const auto all = MpiDeterministicReplay::loadWorkspaceTraces(wsRoot, 8);
        QCOMPARE(all.size(), 1);
        QVERIFY(MpiDeterministicReplay::clearWorkspaceTraces(wsRoot, 8));
        QVERIFY(!MpiDeterministicReplay::hasRecordedTraces(wsRoot, 8));
    }

    void testCorruptAndTruncatedTraceRejected() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString badPath = tmp.filePath(QStringLiteral("bad_trace.bin"));
        {
            QFile f(badPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("NOT_A_VALID_REPLAY_TRACE");
        }
        QString err;
        QVERIFY(!MpiDeterministicReplay::loadTrace(badPath, &err).has_value());
        QVERIFY(!err.isEmpty());

        // Valid header claiming 4 events, but truncated payload (0 events on disk) -> rejected.
        const QString truncPath = tmp.filePath(QStringLiteral("trunc_trace.bin"));
        {
            QFile f(truncPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            gridlock_mpi_replay_header_t hdr{};
            hdr.magic = GRIDLOCK_MPI_REPLAY_MAGIC;
            hdr.version = GRIDLOCK_MPI_REPLAY_VERSION;
            hdr.rank = 0;
            hdr.world_size = 2;
            hdr.event_count = 4u;
            f.write(reinterpret_cast<const char*>(&hdr), static_cast<qint64>(sizeof(hdr)));
        }
        err.clear();
        QVERIFY(!MpiDeterministicReplay::loadTrace(truncPath, &err).has_value());
        QVERIFY(err.contains(QStringLiteral("size mismatch")));
    }

    void testModeParsingAndPmpiEnvironment() {
        QCOMPARE(MpiDeterministicReplay::modeFromString(u"off"), MpiReplayMode::Off);
        QCOMPARE(MpiDeterministicReplay::modeFromString(u"record"), MpiReplayMode::Record);
        QCOMPARE(MpiDeterministicReplay::modeFromString(u"REPLAY"), MpiReplayMode::Replay);
        QCOMPARE(MpiDeterministicReplay::modeToString(MpiReplayMode::Record), QStringLiteral("record"));

        const QString ws = QStringLiteral("/tmp/gridlock_replay_ws");
        QVERIFY(MpiDeterministicReplay::buildPmpiEnvironment(MpiReplayMode::Off, ws).isEmpty());
        const auto recEnv = MpiDeterministicReplay::buildPmpiEnvironment(MpiReplayMode::Record, ws);
        QCOMPARE(recEnv.value(QStringLiteral("GRIDLOCK_MPI_REPLAY_MODE")), QStringLiteral("record"));
        QCOMPARE(recEnv.value(QStringLiteral("GRIDLOCK_MPI_REPLAY_DIR")),
                 QStringLiteral("/tmp/gridlock_replay_ws/.gridlock"));

        // Single-host rank clamping (0..255).
        QVERIFY(MpiDeterministicReplay::traceFilePath(ws, 999).endsWith(QStringLiteral("mpi_replay_rank_255.bin")));
        QVERIFY(MpiDeterministicReplay::traceFilePath(ws, -5).endsWith(QStringLiteral("mpi_replay_rank_0.bin")));
    }
};

int run_mpi_deterministic_replay(int argc, char** argv) {
    TestMpiDeterministicReplay tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_mpi_deterministic_replay.moc"
