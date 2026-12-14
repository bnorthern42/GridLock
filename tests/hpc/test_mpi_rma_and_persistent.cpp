/// @file test_mpi_rma_and_persistent.cpp
/// @brief Unit & SHM wire-format tests for MPI-3/4 One-Sided RMA epoch audits
///        and persistent / MPI-4 partitioned request tracking (`MpiRmaTracker`).

#include "core/hpc/pmpi/GridlockPmpiShm.h"
#include "core/mpi/MpiRmaTracker.hpp"

#include <QtTest/QtTest>

#include <cstring>
#include <memory>

using namespace gridlock::core::mpi;

class TestMpiRmaAndPersistent : public QObject {
    Q_OBJECT

private slots:
    void testOutOfEpochAndValidFencePscwEpochs() {
        MpiRmaTracker tracker;
        constexpr uint64_t kWin = 0x55001000ULL;

        tracker.recordWindowCreate(0, kWin, MpiWinCreateKind::Allocate, 4096, 8,
                                   QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("win#1(MPI_COMM_WORLD)"));

        // 1. Out-of-epoch MPI_Put before any Fence/Start/Lock must be flagged.
        tracker.recordRmaOp(0, kWin, MpiRmaOpKind::Put, 1, 0, 64, QStringLiteral("halo_update"));
        auto rep = tracker.buildReport();
        QCOMPARE(rep.windows.size(), 1);
        QCOMPARE(rep.findings.size(), 1);
        QCOMPARE(rep.findings[0].kind, MpiRmaAuditKind::OutOfEpochRma);

        // 2. Valid Fence epoch + Get + closing Fence (NOSUCCEED) -> no new findings.
        tracker.clear();
        tracker.recordWindowCreate(0, kWin, MpiWinCreateKind::Create, 4096, 8,
                                   QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("win#1"));
        tracker.recordWindowEpoch(0, kWin, MpiRmaEpochKind::Fence, true);
        tracker.recordRmaOp(0, kWin, MpiRmaOpKind::Get, 1, 16, 32, QStringLiteral("stencil"));
        tracker.recordWindowEpoch(0, kWin, MpiRmaEpochKind::Fence, false);
        tracker.recordWindowFree(0, kWin);
        rep = tracker.buildReport();
        QCOMPARE(rep.findings.size(), 0);

        // 3. Valid PSCW Start/Complete + Post/Wait -> zero findings.
        tracker.clear();
        tracker.recordWindowCreate(0, kWin, MpiWinCreateKind::AllocateShared, 1024, 4,
                                   QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("win#pscw"));
        tracker.recordWindowCreate(1, kWin, MpiWinCreateKind::AllocateShared, 1024, 4,
                                   QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("win#pscw"));
        tracker.recordWindowEpoch(1, kWin, MpiRmaEpochKind::PscwExposure, true);
        tracker.recordWindowEpoch(0, kWin, MpiRmaEpochKind::PscwAccess, true);
        tracker.recordRmaOp(0, kWin, MpiRmaOpKind::Accumulate, 1, 0, 16, QStringLiteral("accum"));
        tracker.recordWindowEpoch(0, kWin, MpiRmaEpochKind::PscwAccess, false);
        tracker.recordWindowEpoch(1, kWin, MpiRmaEpochKind::PscwExposure, false);
        tracker.recordWindowFree(0, kWin);
        tracker.recordWindowFree(1, kWin);
        rep = tracker.buildReport();
        QCOMPARE(rep.findings.size(), 0);
    }

    void testPassiveLockMissingFlushAndWrongLockTarget() {
        MpiRmaTracker tracker;
        constexpr uint64_t kWin = 0x55002000ULL;

        tracker.recordWindowCreate(0, kWin, MpiWinCreateKind::Allocate, 2048, 8,
                                   QStringLiteral("MPI_COMM_WORLD"), QStringLiteral("win#lock"));
        tracker.recordWindowEpoch(0, kWin, MpiRmaEpochKind::Lock, true, /*lockTargetRank=*/1, /*exclusive=*/true);
        tracker.recordRmaOp(0, kWin, MpiRmaOpKind::Put, 1, 0, 64, QStringLiteral("put_r1"));
        // Targeting Rank 2 while only holding Lock on Rank 1 -> out-of-epoch!
        tracker.recordRmaOp(0, kWin, MpiRmaOpKind::CompareAndSwap, 2, 0, 8, QStringLiteral("cas_r2"));

        auto rep = tracker.buildReport();
        bool sawMissingFlush = false;
        bool sawOutOfEpoch = false;
        for (const auto& f : rep.findings) {
            if (f.kind == MpiRmaAuditKind::MissingWinFlush) sawMissingFlush = true;
            if (f.kind == MpiRmaAuditKind::OutOfEpochRma) sawOutOfEpoch = true;
        }
        QVERIFY2(sawMissingFlush, "Expected MissingWinFlush for unflushed passive-target Put");
        QVERIFY2(sawOutOfEpoch, "Expected OutOfEpochRma when CAS targets rank 2 under Lock(rank=1)");

        // Flushing target 1 clears MissingWinFlush.
        tracker.recordWindowFlush(0, kWin, 1);
        rep = tracker.buildReport();
        sawMissingFlush = false;
        for (const auto& f : rep.findings) {
            if (f.kind == MpiRmaAuditKind::MissingWinFlush) sawMissingFlush = true;
        }
        QVERIFY(!sawMissingFlush);
    }

    void testConflictingConcurrentPutsDetectedAndNonOverlappingClean() {
        MpiRmaTracker tracker;
        constexpr uint64_t kWin = 0x55003000ULL;
        const QString winName = QStringLiteral("win#shared");

        tracker.recordWindowCreate(0, kWin, MpiWinCreateKind::Allocate, 4096, 8,
                                   QStringLiteral("MPI_COMM_WORLD"), winName);
        tracker.recordWindowCreate(1, kWin, MpiWinCreateKind::Allocate, 4096, 8,
                                   QStringLiteral("MPI_COMM_WORLD"), winName);
        tracker.recordWindowEpoch(0, kWin, MpiRmaEpochKind::Fence, true);
        tracker.recordWindowEpoch(1, kWin, MpiRmaEpochKind::Fence, true);

        // Non-overlapping Puts from Rank 0 [0..64) and Rank 1 [64..128) to Rank 2 -> clean!
        tracker.recordRmaOp(0, kWin, MpiRmaOpKind::Put, 2, 0, 64);
        tracker.recordRmaOp(1, kWin, MpiRmaOpKind::Put, 2, 64, 64);
        auto rep = tracker.buildReport();
        QCOMPARE(rep.findings.size(), 0);

        // Overlapping Put from Rank 1 [32..96) conflicts with Rank 0 [0..64) on target Rank 2!
        tracker.recordRmaOp(1, kWin, MpiRmaOpKind::Put, 2, 32, 64);
        rep = tracker.buildReport();
        QCOMPARE(rep.findings.size(), 1);
        QCOMPARE(rep.findings[0].kind, MpiRmaAuditKind::ConflictingConcurrentPut);
        QVERIFY(rep.findings[0].involvedRanks.contains(0));
        QVERIFY(rep.findings[0].involvedRanks.contains(1));
        QVERIFY(rep.findings[0].involvedRanks.contains(2));
        QVERIFY(rep.findings[0].summary.contains(QStringLiteral("[32..64)")));
    }

    void testPersistentDoubleStartAndUnfreedAtFinalize() {
        MpiRmaTracker tracker;
        constexpr uint64_t kReqSend = 0x7fff1000ULL;
        constexpr uint64_t kReqRecv = 0x7fff1008ULL;

        tracker.recordPersistentInit(0, kReqSend, MpiPersistentKind::Send, 1, 42, 1024);
        tracker.recordPersistentInit(0, kReqRecv, MpiPersistentKind::Recv, 1, 43, 1024);

        // Normal cycle: Start -> Complete -> Start -> Complete -> Free (clean).
        tracker.recordPersistentStart(0, kReqRecv);
        tracker.recordPersistentComplete(0, kReqRecv);
        tracker.recordPersistentStart(0, kReqRecv);
        tracker.recordPersistentComplete(0, kReqRecv);
        tracker.recordPersistentFree(0, kReqRecv);

        // Buggy cycle on kReqSend: Start twice without Wait/Test, then Finalize without Request_free.
        tracker.recordPersistentStart(0, kReqSend);
        tracker.recordPersistentStart(0, kReqSend);
        tracker.recordRankFinalize(0);

        const auto rep = tracker.buildReport();
        bool sawDoubleStart = false;
        bool sawUnfreed = false;
        for (const auto& f : rep.findings) {
            if (f.kind == MpiRmaAuditKind::PersistentDoubleStart) sawDoubleStart = true;
            if (f.kind == MpiRmaAuditKind::UnfreedPersistentRequest) sawUnfreed = true;
        }
        QVERIFY(sawDoubleStart);
        QVERIFY(sawUnfreed);
    }

    void testPartitionedRequestsAndInvalidPready() {
        MpiRmaTracker tracker;
        constexpr uint64_t kPsend = 0x7fff2000ULL;
        constexpr uint64_t kPrecv = 0x7fff2008ULL;

        tracker.recordPersistentInit(0, kPsend, MpiPersistentKind::PartitionedSend, 1, 99, 4096, /*partitions=*/4);
        tracker.recordPersistentInit(1, kPrecv, MpiPersistentKind::PartitionedRecv, 0, 99, 4096, /*partitions=*/4);
        tracker.recordPersistentStart(0, kPsend);
        tracker.recordPersistentStart(1, kPrecv);

        tracker.recordPartitionReady(0, kPsend, 0);
        tracker.recordPartitionReady(0, kPsend, 1);
        tracker.recordPartitionArrived(1, kPrecv, 0, true);
        QCOMPARE(tracker.buildReport().findings.size(), 0);

        // Duplicate Pready on partition 1 -> flagged.
        tracker.recordPartitionReady(0, kPsend, 1);
        const auto rep = tracker.buildReport();
        QCOMPARE(rep.findings.size(), 1);
        QCOMPARE(rep.findings[0].kind, MpiRmaAuditKind::PartitionedInvalidReady);
        QCOMPARE(rep.persistentRequests.size(), 2);
        QCOMPARE(rep.persistentRequests[0].partitions, 4);
        QCOMPARE(rep.persistentRequests[1].parrivedCount, 1);
    }

    void testShmWireFormatIngestionRoundTrip() {
        auto shm = std::make_unique<gridlock_pmpi_rank_shm_t>();
        std::memset(shm.get(), 0, sizeof(*shm));
        shm->magic = GRIDLOCK_PMPI_SHM_MAGIC;
        shm->version = GRIDLOCK_PMPI_SHM_VERSION;
        shm->rank = 0;
        shm->world_size = 2;

        shm->win_count = 1;
        shm->windows[0].active = 1;
        shm->windows[0].create_kind = GRIDLOCK_PMPI_WIN_ALLOCATE;
        shm->windows[0].epoch_kind = GRIDLOCK_PMPI_RMA_EPOCH_LOCK_ALL;
        shm->windows[0].flags = GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH | GRIDLOCK_PMPI_WIN_FLAG_UNFLUSHED_OPS;
        shm->windows[0].epoch_seq = 1;
        shm->windows[0].lock_target_rank = -1;
        shm->windows[0].win_handle = 0xdeadbeefULL;
        shm->windows[0].size_bytes = 8192;
        shm->windows[0].disp_unit = 8;
        shm->windows[0].unflushed_count = 2;
        std::strcpy(shm->windows[0].comm_utf8, "MPI_COMM_WORLD");
        std::strcpy(shm->windows[0].label_utf8, "win#1(MPI_COMM_WORLD)");

        shm->persist_req_count = 1;
        shm->persist_reqs[0].state = GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE;
        shm->persist_reqs[0].kind = GRIDLOCK_PMPI_PERSIST_PSEND;
        shm->persist_reqs[0].flags = GRIDLOCK_PMPI_PERSIST_FLAG_DOUBLE_START;
        shm->persist_reqs[0].start_count = 2;
        shm->persist_reqs[0].rank = 0;
        shm->persist_reqs[0].peer = 1;
        shm->persist_reqs[0].tag = 7;
        shm->persist_reqs[0].partitions = 8;
        shm->persist_reqs[0].pready_count = 3;
        shm->persist_reqs[0].request_ptr = 0x7fff3333ULL;
        std::strcpy(shm->persist_reqs[0].comm_utf8, "MPI_COMM_WORLD");

        MpiRmaTracker tracker;
        tracker.ingestRankShm(0, *shm);
        const auto rep = tracker.buildReport();
        QCOMPARE(rep.windows.size(), 1);
        QCOMPARE(rep.windows[0].epochKind, MpiRmaEpochKind::LockAll);
        QCOMPARE(rep.windows[0].unflushedCount, 2);
        QCOMPARE(rep.persistentRequests.size(), 1);
        QCOMPARE(rep.persistentRequests[0].partitions, 8);
        QCOMPARE(rep.findings.size(), 2);  // MissingWinFlush + PersistentDoubleStart
    }
};

int run_mpi_rma_and_persistent(int argc, char** argv) {
    TestMpiRmaAndPersistent tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_mpi_rma_and_persistent.moc"
