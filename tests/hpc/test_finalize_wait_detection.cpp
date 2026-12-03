/**
 * @file test_finalize_wait_detection.cpp
 * @brief Headless QTest suite for MPI_Finalize wait-state detection and collective mismatch discrimination.
 */

#include <QSignalSpy>
#include <QtTest/QtTest>

#include "../../src/RankState.hpp"
#include "../../src/core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"

using gridlock::RankExecutionState;
using gridlock::RankState;
using gridlock::core::DeadlockAnalyzer;
using gridlock::core::DeadlockInfo;

class TestFinalizeWaitDetection : public QObject {
    Q_OBJECT

private slots:
    void testRankExecutionStateFinalizingConversions() {
        QVERIFY(gridlock::tryParseRankExecutionState(u"finalizing") == RankExecutionState::Finalizing);
        QVERIFY(gridlock::tryParseRankExecutionState(u"FINALIZING") == RankExecutionState::Finalizing);
        QCOMPARE(gridlock::toString(RankExecutionState::Finalizing), QStringLiteral("finalizing"));
        QCOMPARE(gridlock::toDisplayName(RankExecutionState::Finalizing), QStringLiteral("FINALIZING"));

        RankState st;
        st.setExecutionState(RankExecutionState::Finalizing);
        QVERIFY(st.executionState() == RankExecutionState::Finalizing);
        QVERIFY(st.isFinalizing());
        QVERIFY(!st.isExited());
        QVERIFY(!st.isStopped());
    }

    void testFinalizeFrameRecognitionAndNoFalseDeadlock() {
        QVERIFY(DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("MPI_Finalize")));
        QVERIFY(DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("PMPI_Finalize")));
        QVERIFY(DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("ompi_mpi_finalize")));
        QVERIFY(DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("MPIR_Finalize")));
        QVERIFY(DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("PMPI_Finalize()")));
        QVERIFY(!DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("MPI_Barrier")));
        QVERIFY(!DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("MPI_Init")));
        QVERIFY(!DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("computeStep")));

        DeadlockAnalyzer analyzer(static_cast<::IBackendCoordinator*>(nullptr));
        QSignalSpy deadlockSpy(&analyzer, &DeadlockAnalyzer::deadlockDetected);
        QSignalSpy divSpy(&analyzer, &DeadlockAnalyzer::collectiveDivergenceDetected);
        QSignalSpy finSpy(&analyzer, &DeadlockAnalyzer::rankFinalizingDetected);

        auto makeFrame = [](int level, const QString& fn, const QString& file, int line) {
            StackFrameEntry f;
            f.level = level;
            f.function = fn;
            f.file = file;
            f.line = line;
            return f;
        };

        // Rank 2 is paused at a user conditional breakpoint (Suspend: Rank).
        analyzer.updateRankBacktrace(2, {
            makeFrame(0, QStringLiteral("computeStep"), QStringLiteral("solver.cpp"), 42),
            makeFrame(1, QStringLiteral("main"), QStringLiteral("solver.cpp"), 90),
        });

        // Ranks 0, 1, 3, 4 continued into MPI_Finalize (different MPI runtime wrapper symbols,
        // including an internal barrier inside ompi_mpi_finalize).
        analyzer.updateRankBacktrace(0, {
            makeFrame(0, QStringLiteral("poll"), QString(), 0),
            makeFrame(1, QStringLiteral("MPI_Finalize"), QString(), 0),
            makeFrame(2, QStringLiteral("main"), QStringLiteral("solver.cpp"), 95),
        });
        analyzer.updateRankBacktrace(1, {
            makeFrame(0, QStringLiteral("PMPI_Barrier"), QString(), 0),
            makeFrame(1, QStringLiteral("PMPI_Finalize"), QString(), 0),
            makeFrame(2, QStringLiteral("main"), QStringLiteral("solver.cpp"), 95),
        });
        analyzer.updateRankBacktrace(3, {
            makeFrame(0, QStringLiteral("epoll_wait"), QString(), 0),
            makeFrame(1, QStringLiteral("ompi_mpi_finalize"), QString(), 0),
            makeFrame(2, QStringLiteral("main"), QStringLiteral("solver.cpp"), 95),
        });
        analyzer.updateRankBacktrace(4, {
            makeFrame(0, QStringLiteral("MPIR_Finalize"), QString(), 0),
            makeFrame(1, QStringLiteral("main"), QStringLiteral("solver.cpp"), 95),
        });

        QVERIFY(analyzer.isRankFinalizing(0));
        QVERIFY(analyzer.isRankFinalizing(1));
        QVERIFY(!analyzer.isRankFinalizing(2));
        QVERIFY(analyzer.isRankFinalizing(3));
        QVERIFY(analyzer.isRankFinalizing(4));
        QCOMPARE(finSpy.count(), 4);
        QCOMPARE(finSpy.at(0).at(1).toString(), QStringLiteral("MPI_Finalize"));
        QCOMPARE(finSpy.at(0).at(2).toString(), QStringLiteral("solver.cpp"));
        QCOMPARE(finSpy.at(0).at(3).toInt(), 95);

        // Must NOT trigger false-positive deadlock or collective divergence alarms.
        QCOMPARE(deadlockSpy.count(), 0);
        QCOMPARE(divSpy.count(), 0);
        QVERIFY2(analyzer.lastDiagnosticAlert().isEmpty(),
                 qPrintable(QStringLiteral("Unexpected deadlock alert: %1").arg(analyzer.lastDiagnosticAlert())));

        // When Rank 0 exits (=thread-group-exited), its Finalizing state clears.
        gridlock::GdbRankCoordinator coord;
        DeadlockAnalyzer coordAnalyzer(&coord);
        coordAnalyzer.updateRankBacktrace(0, {
            makeFrame(0, QStringLiteral("ompi_mpi_finalize"), QString(), 0),
            makeFrame(1, QStringLiteral("main"), QStringLiteral("solver.cpp"), 95),
        });
        QVERIFY(coordAnalyzer.isRankFinalizing(0));
        RankState exitedState;
        exitedState.rankId = 0;
        exitedState.setExecutionState(RankExecutionState::Exited);
        emit coord.rankStateChanged(0, exitedState);
        QVERIFY(!coordAnalyzer.isRankFinalizing(0));
    }

    void testFinalizeVsNonFinalizeCollectiveMismatchDetected() {
        DeadlockAnalyzer analyzer(static_cast<::IBackendCoordinator*>(nullptr));
        QSignalSpy deadlockSpy(&analyzer, &DeadlockAnalyzer::deadlockDetected);
        QSignalSpy divSpy(&analyzer, &DeadlockAnalyzer::collectiveDivergenceDetected);

        auto makeFrame = [](int level, const QString& fn, const QString& file, int line) {
            StackFrameEntry f;
            f.level = level;
            f.function = fn;
            f.file = file;
            f.line = line;
            return f;
        };

        // Rank 0 skipped MPI_Bcast and reached MPI_Finalize while Rank 1 is stuck in MPI_Bcast.
        analyzer.updateRankBacktrace(0, {
            makeFrame(0, QStringLiteral("ompi_mpi_finalize"), QString(), 0),
            makeFrame(1, QStringLiteral("main"), QStringLiteral("mismatch.cpp"), 48),
        });
        QCOMPARE(deadlockSpy.count(), 0);
        QCOMPARE(divSpy.count(), 0);

        analyzer.updateRankBacktrace(1, {
            makeFrame(0, QStringLiteral("PMPI_Bcast"), QString(), 0),
            makeFrame(1, QStringLiteral("main"), QStringLiteral("mismatch.cpp"), 31),
        });

        QVERIFY2(divSpy.count() >= 1, "Rank in MPI_Finalize vs peer in MPI_Bcast must emit collective divergence");
        QVERIFY2(deadlockSpy.count() >= 1, "Collective mismatch must notify deadlockDetected with isCollectiveMismatch=true");
        bool sawMismatch = false;
        for (int i = 0; i < deadlockSpy.count(); ++i) {
            const auto info = deadlockSpy.at(i).at(0).value<DeadlockInfo>();
            if (info.isCollectiveMismatch) {
                sawMismatch = true;
                break;
            }
        }
        QVERIFY(sawMismatch);
        QVERIFY(analyzer.lastDiagnosticAlert().contains(QStringLiteral("MPI_Finalize")));
        QVERIFY(analyzer.lastDiagnosticAlert().contains(QStringLiteral("Bcast")));
    }

    void testDeepStackFinalizeUnwindingAndSiblingProbe() {
        // Case-insensitive & Fortran finalize symbol variants.
        QVERIFY(DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("mpi_finalize_")));
        QVERIFY(DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("PMPI_FINALIZE_")));
        QVERIFY(DeadlockAnalyzer::isFinalizeFrame(QStringLiteral("MPI_Finalized")));

        auto makeFrame = [](int level, const QString& fn, const QString& file, int line, quint64 addr) {
            StackFrameEntry f;
            f.level = level;
            f.function = fn;
            f.file = file;
            f.line = line;
            f.address = addr;
            return f;
        };

        // 8-rank session: Rank 1 stopped at inspection_demo.cpp:24; Ranks 0, 2..7 deep in libc/libmpi finalize.
        DeadlockAnalyzer analyzer(static_cast<::IBackendCoordinator*>(nullptr));
        analyzer.updateRankBacktrace(1, {
            makeFrame(0, QStringLiteral("main"), QStringLiteral("/ws/inspection_demo.cpp"), 24, 0x00401290ULL),
        });

        QVector<StackFrameEntry> deepFinalizeStack = {
            makeFrame(0, QStringLiteral("__poll"), QStringLiteral("/lib64/libc.so.6"), 0, 0x7ffff7b01234ULL),
            makeFrame(1, QStringLiteral("opal_progress"), QStringLiteral("/usr/lib64/openmpi/lib/libopen-pal.so"), 112, 0x7ffff7904500ULL),
            makeFrame(2, QStringLiteral("ompi_mpi_finalize"), QStringLiteral("/usr/lib64/openmpi/lib/libmpi.so"), 240, 0x7ffff7c08800ULL),
            makeFrame(3, QStringLiteral("PMPI_Finalize"), QStringLiteral("/usr/lib64/openmpi/lib/libmpi.so"), 65, 0x7ffff7c08900ULL),
            makeFrame(4, QStringLiteral("main"), QStringLiteral("/ws/inspection_demo.cpp"), 25, 0x004012a8ULL),
        };

        for (int r = 0; r < 8; ++r) {
            if (r == 1) continue;
            analyzer.updateRankBacktrace(r, deepFinalizeStack);
            QVERIFY2(analyzer.isRankFinalizing(r), qPrintable(QStringLiteral("Rank %1 must be Finalizing").arg(r)));
            const auto anchor = analyzer.finalizingAnchorFrame(r);
            QVERIFY(anchor.has_value());
            QCOMPARE(anchor->function, QStringLiteral("main"));
            QCOMPARE(anchor->file, QStringLiteral("/ws/inspection_demo.cpp"));
            QCOMPARE(anchor->line, 25);
            QCOMPARE(anchor->address, static_cast<quint64>(0x004012a8ULL));
        }
        QVERIFY(!analyzer.isRankFinalizing(1));

        // Verify GdbRankCoordinator::probeRunningSiblingRanks sends non-blocking stack probe to running peers.
        gridlock::GdbRankCoordinator coord;
        coord.initializeMockSession(4);
        coord.processGdbOutput(1, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401290\",func=\"main\",fullname=\"/ws/inspection_demo.cpp\",line=\"24\",args=[]}\n"));
        QSet<int> probedRanks;
        QObject::connect(&coord, &gridlock::GdbRankCoordinator::commandSentToGdb,
                         [&](int rankId, const QString& cmd) {
                             if (cmd.contains(QStringLiteral("-stack-list-frames"))) probedRanks.insert(rankId);
                         });
        coord.probeRunningSiblingRanks(1);
        QVERIFY(probedRanks.contains(0));
        QVERIFY(!probedRanks.contains(1));
        QVERIFY(probedRanks.contains(2));
        QVERIFY(probedRanks.contains(3));
    }
};

QTEST_MAIN(TestFinalizeWaitDetection)
#include "test_finalize_wait_detection.moc"
