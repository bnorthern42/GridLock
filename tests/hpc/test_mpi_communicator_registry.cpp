/// @file test_mpi_communicator_registry.cpp
/// @brief Unit and live-PMPI tests for `MpiCommunicatorRegistry`, sub-comm world-rank mapping, and 2D/3D Cartesian topologies.

#include "../../src/core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../src/core/hpc/pmpi/GridlockPmpiShm.h"
#include "../../src/core/mpi/MpiCommunicatorRegistry.hpp"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cstring>
#include <memory>

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

class TestMpiCommunicatorRegistry : public QObject {
    Q_OBJECT

private slots:
    void testRegistrySplitDupCreateAndCartMapping() {
        using namespace gridlock::core::mpi;

        MpiCommunicatorRegistry reg;
        QSignalSpy spy(&reg, &MpiCommunicatorRegistry::communicatorsChanged);
        reg.reset(8);
        QCOMPARE(reg.worldSize(), 8);
        QCOMPARE(reg.communicators().size(), 1);
        QCOMPARE(reg.mapToWorldRank(QStringLiteral("MPI_COMM_WORLD"), 5), 5);

        // Register a split communicator with reordered keys: sub-ranks [0,1,2] -> world ranks [6,4,2].
        MpiCommunicatorInfo splitInfo;
        splitInfo.op = MpiCommCreationOp::Split;
        splitInfo.color = 1;
        splitInfo.worldRanks = {6, 4, 2};
        splitInfo.handleByWorldRank.insert(6, 0x1001ULL);
        splitInfo.handleByWorldRank.insert(4, 0x2001ULL);
        splitInfo.handleByWorldRank.insert(2, 0x3001ULL);
        const QString splitId = reg.registerCommunicator(splitInfo);
        QVERIFY(!splitId.isEmpty());
        QCOMPARE(reg.mapToWorldRank(splitId, 0), 6);
        QCOMPARE(reg.mapToWorldRank(splitId, 1), 4);
        QCOMPARE(reg.mapToWorldRank(splitId, 2), 2);
        QCOMPARE(reg.mapToSubRank(splitId, 4), 1);
        QCOMPARE(reg.mapToSubRank(splitId, 7), -1);

        // Register a 3D 2x2x2 Cartesian communicator (periodic along X and Z).
        MpiCommunicatorInfo cartInfo;
        cartInfo.op = MpiCommCreationOp::CartCreate;
        cartInfo.worldRanks = {0, 1, 2, 3, 4, 5, 6, 7};
        cartInfo.cart.ndims = 3;
        cartInfo.cart.dims = {2, 2, 2};
        cartInfo.cart.periods = {true, false, true};
        const QString cartId = reg.registerCommunicator(cartInfo);
        const auto cartOpt = reg.communicatorById(cartId);
        QVERIFY(cartOpt.has_value());
        QVERIFY(cartOpt->cart.isValid());
        QCOMPARE(cartOpt->cart.summaryText(), QStringLiteral("2x2x2 (periodic X,Z)"));
        // Row-major default synthesis: (1, 0, 1) -> 1*4 + 0*2 + 1 = 5.
        QCOMPARE(cartOpt->cart.worldRankAt(1, 0, 1), 5);
        QCOMPARE(cartOpt->cart.worldRankAt(0, 1, 0), 2);

        // Free split communicator across all member ranks -> removed once last member frees.
        QVERIFY(reg.unregisterCommunicatorByHandle(6, 0x1001ULL));
        QVERIFY(reg.communicatorById(splitId).has_value());
        QVERIFY(reg.unregisterCommunicatorByHandle(4, 0x2001ULL));
        QVERIFY(reg.unregisterCommunicatorByHandle(2, 0x3001ULL));
        QVERIFY(!reg.communicatorById(splitId).has_value());
        QVERIFY(spy.size() >= 4);
    }

    void testStructuredJsonAndShmSeqlockIngestion() {
        using namespace gridlock::core::mpi;

        // 1. JSON ingestion + single-host 256-rank clamping.
        const QByteArray json = R"JSON({
          "world_size": 4,
          "communicators": [
            {"id": "split_even", "label": "Even Ranks (2)", "op": "split", "color": 0, "world_ranks": [0, 2, 999]},
            {"id": "cart_2x2", "label": "Cart 2x2 (4)", "op": "cart_create", "world_ranks": [0, 1, 2, 3],
             "cart": {"dims": [2, 2], "periods": [true, false]}}
          ]
        })JSON";
        MpiCommunicatorRegistry jsonReg;
        QVERIFY(jsonReg.ingestStructuredJson(json));
        QCOMPARE(jsonReg.communicators().size(), 3);
        QCOMPARE(jsonReg.worldRanksForCommunicator(QStringLiteral("split_even")), (QSet<int>{0, 2}));
        const auto c2 = jsonReg.communicatorById(QStringLiteral("cart_2x2"));
        QVERIFY(c2.has_value() && c2->cart.isValid());
        QCOMPARE(c2->cart.worldRankAt(1, 1), 3);

        // 2. Direct POSIX SHM seqlock ingestion across 4 ranks, then simulated MPI_Comm_free.
        const QString prefix = QStringLiteral("/gridlock_comm_test_%1").arg(static_cast<qint64>(::getpid()));
        QVector<QByteArray> createdSegs;
        auto cleanup = qScopeGuard([&]() {
            for (const QByteArray& name : std::as_const(createdSegs)) {
                ::shm_unlink(name.constData());
            }
        });

        auto writeRankShm = [&](int r, bool splitActive) {
            const QByteArray segName = QStringLiteral("%1_r%2").arg(prefix).arg(r).toUtf8();
            if (!createdSegs.contains(segName)) createdSegs.append(segName);
            const int fd = ::shm_open(segName.constData(), O_CREAT | O_RDWR, 0600);
            QVERIFY(fd >= 0);
            auto fdClose = qScopeGuard([fd]() { ::close(fd); });
            QCOMPARE(::ftruncate(fd, static_cast<off_t>(sizeof(gridlock_pmpi_rank_shm_t))), 0);
            void* mapped = ::mmap(nullptr, sizeof(gridlock_pmpi_rank_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            QVERIFY(mapped != MAP_FAILED);

            auto* shm = static_cast<gridlock_pmpi_rank_shm_t*>(mapped);
            std::memset(shm, 0, sizeof(*shm));
            shm->magic = GRIDLOCK_PMPI_SHM_MAGIC;
            shm->version = GRIDLOCK_PMPI_SHM_VERSION;
            shm->host_pid = static_cast<int32_t>(::getpid());
            shm->rank_pid = static_cast<int32_t>(::getpid());
            shm->rank = r;
            shm->world_size = 4;
            shm->seq = 2u;
            shm->comm_count = 3u;

            // Slot 0: MPI_COMM_WORLD
            auto& c0 = shm->comms[0];
            c0.active = 1u;
            c0.op_kind = GRIDLOCK_PMPI_COMM_WORLD;
            c0.comm_handle = 0x100ULL;
            c0.local_rank = r;
            c0.comm_size = 4;
            for (int k = 0; k < 4; ++k) c0.world_ranks[k] = k;
            std::strncpy(c0.label_utf8, "MPI_COMM_WORLD", sizeof(c0.label_utf8) - 1);

            // Slot 1: Split[c = r / 2]
            auto& c1 = shm->comms[1];
            c1.active = splitActive ? 1u : 0u;
            c1.op_kind = GRIDLOCK_PMPI_COMM_SPLIT;
            c1.comm_handle = 0x200ULL + static_cast<uint64_t>(r);
            c1.local_rank = r % 2;
            c1.comm_size = 2;
            c1.color = r / 2;
            c1.world_ranks[0] = (r / 2) * 2;
            c1.world_ranks[1] = (r / 2) * 2 + 1;
            std::snprintf(c1.label_utf8, sizeof(c1.label_utf8), "Split[c=%d]", r / 2);

            // Slot 2: Cart 2x2
            auto& c2e = shm->comms[2];
            c2e.active = 1u;
            c2e.op_kind = GRIDLOCK_PMPI_COMM_CART;
            c2e.comm_handle = 0x300ULL + static_cast<uint64_t>(r);
            c2e.local_rank = r;
            c2e.comm_size = 4;
            c2e.cart_ndims = 2;
            c2e.cart_dims[0] = 2;
            c2e.cart_dims[1] = 2;
            c2e.cart_periods[0] = 1;
            c2e.cart_periods[1] = 0;
            c2e.cart_coords[0] = r / 2;
            c2e.cart_coords[1] = r % 2;
            for (int k = 0; k < 4; ++k) c2e.world_ranks[k] = k;
            std::strncpy(c2e.label_utf8, "Cart 2x2", sizeof(c2e.label_utf8) - 1);

            ::munmap(mapped, sizeof(gridlock_pmpi_rank_shm_t));
        };

        for (int r = 0; r < 4; ++r) writeRankShm(r, true);

        MpiCommunicatorRegistry shmReg;
        QVERIFY(shmReg.ingestSharedMemorySession(prefix, 4));
        // MPI_COMM_WORLD + Split[c=0] + Split[c=1] + Cart 2x2 = 4 coalesced communicators.
        QCOMPARE(shmReg.communicators().size(), 4);

        // Simulate MPI_Comm_free on the split communicators and re-ingest.
        for (int r = 0; r < 4; ++r) writeRankShm(r, false);
        QVERIFY(shmReg.ingestSharedMemorySession(prefix, 4));
        QCOMPARE(shmReg.communicators().size(), 2);
    }

    void testLivePmpiInterposerCommunicators() {
        using namespace gridlock::core::mpi;
        const QString pmpiSo = gridlock::core::MpiQueueAnalyzer::resolvePmpiLibraryPath();
        const QString mpicc = QStandardPaths::findExecutable(QStringLiteral("mpicc"));
        const QString mpirun = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
        if (pmpiSo.isEmpty() || mpicc.isEmpty() || mpirun.isEmpty()) {
            QSKIP("libgridlock_pmpi.so, mpicc, or mpirun unavailable in this environment");
        }

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString srcPath = tmp.filePath(QStringLiteral("comm_probe.c"));
        const QString binPath = tmp.filePath(QStringLiteral("comm_probe"));
        {
            QFile f(srcPath);
            const bool opened = f.open(QIODevice::WriteOnly | QIODevice::Truncate);
            QVERIFY(opened);
            if (!opened) return;
            f.write(R"C(
#include <mpi.h>
int main(int argc, char** argv) {
    MPI_Init(&argc, &argv);
    int rank = 0, size = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);

    MPI_Comm split_comm = MPI_COMM_NULL;
    MPI_Comm_split(MPI_COMM_WORLD, rank / 2, size - rank, &split_comm);

    MPI_Comm shm_comm = MPI_COMM_NULL;
    MPI_Comm_split_type(MPI_COMM_WORLD, MPI_COMM_TYPE_SHARED, rank, MPI_INFO_NULL, &shm_comm);

    MPI_Group world_grp = MPI_GROUP_NULL, sub_grp = MPI_GROUP_NULL;
    MPI_Comm_group(MPI_COMM_WORLD, &world_grp);
    int incl[2] = {0, 2};
    MPI_Group_incl(world_grp, 2, incl, &sub_grp);

    MPI_Comm create_comm = MPI_COMM_NULL;
    MPI_Comm_create(MPI_COMM_WORLD, sub_grp, &create_comm);

    MPI_Comm grp_comm = MPI_COMM_NULL;
    if (rank == 0 || rank == 2) {
        MPI_Comm_create_group(MPI_COMM_WORLD, sub_grp, 7, &grp_comm);
    }

    MPI_Comm dup_comm = MPI_COMM_NULL;
    MPI_Comm_dup(MPI_COMM_WORLD, &dup_comm);

    int dims[2] = {2, 2};
    int periods[2] = {1, 0};
    MPI_Comm cart_comm = MPI_COMM_NULL;
    MPI_Cart_create(MPI_COMM_WORLD, 2, dims, periods, 0, &cart_comm);

    /* Free dup_comm before finalize to verify MPI_Comm_free interception */
    MPI_Comm_free(&dup_comm);
    MPI_Group_free(&sub_grp);
    MPI_Group_free(&world_grp);
    MPI_Finalize();
    return 0;
}
)C");
        }

        QProcess cc;
        cc.start(mpicc, {QStringLiteral("-g"), QStringLiteral("-O0"), srcPath, QStringLiteral("-o"), binPath});
        QVERIFY2(cc.waitForFinished(15000) && cc.exitCode() == 0, cc.readAllStandardError().constData());

        const QString prefix = QStringLiteral("/gridlock_live_comm_%1").arg(static_cast<qint64>(::getpid()));
        auto cleanup = qScopeGuard([&]() { gridlock::core::MpiQueueAnalyzer::cleanupSharedMemorySession(prefix); });

        QProcess run;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT"), QStringLiteral("1"));
        env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT_CONFIRM"), QStringLiteral("1"));
        run.setProcessEnvironment(env);
        const QString shCmd = QStringLiteral(
            "GRIDLOCK_PMPI_HOST_MANAGED=1 GRIDLOCK_PMPI_SHM_PREFIX=\"%1\" LD_PRELOAD=\"%2\" exec \"%3\"")
                                  .arg(prefix)
                                  .arg(pmpiSo)
                                  .arg(binPath);
        run.start(mpirun, {QStringLiteral("--oversubscribe"), QStringLiteral("-np"), QStringLiteral("4"),
                           QStringLiteral("/bin/sh"), QStringLiteral("-c"), shCmd});
        QVERIFY2(run.waitForFinished(20000) && run.exitCode() == 0, run.readAllStandardError().constData());

        MpiCommunicatorRegistry liveReg;
        QVERIFY(liveReg.ingestSharedMemorySession(prefix, 4));
        QCOMPARE(liveReg.worldSize(), 4);

        const auto comms = liveReg.communicators();
        bool foundSplit0 = false;
        bool foundSplit1 = false;
        bool foundSplitType = false;
        bool foundCreate = false;
        bool foundCreateGrp = false;
        bool foundCart = false;
        bool foundFreedDup = false;
        for (const auto& c : comms) {
            if (c.op == MpiCommCreationOp::Split && c.color == 0) {
                foundSplit0 = true;
                // Key was `size - rank`, so rank 1 precedes rank 0 in split color 0!
                QCOMPARE(c.worldRanks, (QVector<int>{1, 0}));
            } else if (c.op == MpiCommCreationOp::Split && c.color == 1) {
                foundSplit1 = true;
                QCOMPARE(c.worldRanks, (QVector<int>{3, 2}));
            } else if (c.op == MpiCommCreationOp::SplitType) {
                foundSplitType = true;
            } else if (c.op == MpiCommCreationOp::Create) {
                foundCreate = true;
                QCOMPARE(c.worldRanks, (QVector<int>{0, 2}));
            } else if (c.op == MpiCommCreationOp::CreateGroup) {
                foundCreateGrp = true;
                QCOMPARE(c.worldRanks, (QVector<int>{0, 2}));
            } else if (c.op == MpiCommCreationOp::CartCreate) {
                foundCart = true;
                QVERIFY(c.cart.isValid());
                QCOMPARE(c.cart.dims, (QVector<int>{2, 2}));
                QCOMPARE(c.cart.periods, (QVector<bool>{true, false}));
                QCOMPARE(c.cart.worldRankAt(1, 0), 2);
            } else if (c.op == MpiCommCreationOp::Dup) {
                foundFreedDup = true;
            }
        }
        QVERIFY(foundSplit0 && foundSplit1 && foundSplitType && foundCreate && foundCreateGrp && foundCart);
        QVERIFY2(!foundFreedDup, "MPI_Comm_free must deactivate freed MPI_Comm_dup entries");
    }
};

int run_mpi_communicator_registry(int argc, char** argv) {
    TestMpiCommunicatorRegistry tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_mpi_communicator_registry.moc"
