/// @file test_mpi_datatype_and_collectives.cpp
/// @brief Unit and live-PMPI tests for `MpiDatatypeRegistry`, payload preview decoding,
///        P2P datatype mismatch detection, and `MpiCollectiveValidator` semantic/skew validation.

#include "../../src/core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "../../src/core/hpc/pmpi/GridlockPmpiShm.h"
#include "../../src/core/mpi/MpiCollectiveValidator.hpp"
#include "../../src/core/mpi/MpiDatatypeRegistry.hpp"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <array>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

class TestMpiDatatypeAndCollectives : public QObject {
    Q_OBJECT

private slots:
    void testDerivedDatatypesAndPayloadDecoding() {
        using namespace gridlock::core::mpi;

        MpiDatatypeRegistry reg;
        reg.registerContiguous(0, 0x101, 4, QStringLiteral("f64"), MpiPrimitiveScalar::F64, 8);
        reg.registerVector(0, 0x102, 2, 2, 4, QStringLiteral("f64"), MpiPrimitiveScalar::F64, 8);
        reg.registerIndexed(0, 0x103, {2, 1}, {0, 3}, QStringLiteral("i32"), MpiPrimitiveScalar::I32, 4);
        reg.registerStruct(0, 0x104, {
            MpiTypeField{0, MpiPrimitiveScalar::I32, 1},
            MpiTypeField{8, MpiPrimitiveScalar::F64, 1},
        });
        reg.registerSubarray(0, 0x105, {4, 4}, {2, 2}, {1, 1}, QStringLiteral("f32"), MpiPrimitiveScalar::F32, 4);

        QVERIFY(reg.commitDatatype(0, 0x101, 32, 32));
        QVERIFY(reg.commitDatatype(0, 0x102, 32, 48));
        QVERIFY(reg.commitDatatype(0, 0x104, 12, 16));
        QVERIFY(reg.lookup(0, 0x104).has_value());
        QVERIFY(reg.lookup(0, 0x104)->committed);
        QCOMPARE(reg.lookup(0, 0x104)->signature, QStringLiteral("struct{i32,f64}"));
        QCOMPARE(reg.activeDatatypes(0).size(), 5);

        QVERIFY(reg.freeDatatype(0, 0x105));
        QCOMPARE(reg.activeDatatypes(0).size(), 4);

        // Decode strided vector(2, 2, 4, f64): reads indices [0, 1] and [4, 5], skips [2, 3].
        const std::array<double, 6> vecBuf = {1.5, 2.25, 999.0, 999.0, 3.75, 4.0};
        const QString vecDecoded = reg.decodeLeadingElements(
            0, 0x102, QStringLiteral("vector(2,2,4,f64)"), 1,
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(vecBuf.data()), sizeof(vecBuf)));
        QCOMPARE(vecDecoded, QStringLiteral("[1.5, 2.25, 3.75, 4]"));

        // Decode struct{i32,f64} with 4-byte padding between i32 at offset 0 and f64 at offset 8.
        struct SampleParticle {
            int32_t id = 42;
            int32_t pad = 0;
            double energy = 3.125;
        };
        const SampleParticle particle{42, 0, 3.125};
        const QString structDecoded = reg.decodeLeadingElements(
            0, 0x104, QStringLiteral("struct{i32,f64}"), 1,
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&particle), sizeof(particle)));
        QCOMPARE(structDecoded, QStringLiteral("[{i32=42, f64=3.125}]"));

        // Compatibility checks across flattened primitive sequences.
        QString reason;
        QVERIFY(MpiDatatypeRegistry::signaturesCompatible(
            QStringLiteral("vector(2,2,4,f64)"), 1, QStringLiteral("f64"), 4, true, &reason));
        QVERIFY(MpiDatatypeRegistry::signaturesCompatible(
            QStringLiteral("contiguous(4,f64)"), 1, QStringLiteral("vector(2,2,4,f64)"), 1, true, &reason));
        QVERIFY(!MpiDatatypeRegistry::signaturesCompatible(
            QStringLiteral("struct{i32,f64}"), 1, QStringLiteral("f64"), 2, false, &reason));
        QVERIFY(reason.contains(QStringLiteral("mismatch"), Qt::CaseInsensitive));
        QVERIFY(!MpiDatatypeRegistry::signaturesCompatible(
            QStringLiteral("f64"), 8, QStringLiteral("f64"), 4, false, &reason));

        // Hardening: reject overflowing nested signatures & survive malformed UINT64_MAX offsets.
        QVERIFY(!MpiDatatypeRegistry::signaturesCompatible(
            QStringLiteral("vector(2000000000,2000000000,1,vector(2000000000,2000000000,1,f64))"), 1,
            QStringLiteral("f64"), 1, false, &reason));
        QVERIFY(reason.contains(QStringLiteral("overflow"), Qt::CaseInsensitive));

        MpiDatatypeInfo malformed;
        malformed.kind = MpiDatatypeKind::Struct;
        malformed.signature = QStringLiteral("struct{f64}");
        malformed.fields.append(MpiTypeField{UINT64_MAX - 3ULL, MpiPrimitiveScalar::F64, 1});
        const std::array<uint8_t, 16> rawBytes = {};
        const QString safeOut = MpiDatatypeRegistry::decodeLeadingElements(
            malformed, 1, std::span<const uint8_t>(rawBytes.data(), rawBytes.size()));
        // Must not crash or invoke UB; falls back cleanly to packed f64 decoding.
        QVERIFY(!safeOut.isEmpty());
    }

    void testQueueDatatypeMismatchDetection() {
        using namespace gridlock::core;

        MpiQueueAnalyzer analyzer;
        MpiQueueEntry send = MpiQueueEntry::makeActiveSend(0, 1, 7, 16, QStringLiteral("MPI_COMM_WORLD"), 0xAA01,
                                                           QStringLiteral("halo.cpp"), 42);
        send.datatypeSignature = QStringLiteral("struct{i32,f64}");
        send.elementCount = 1;
        send.payloadPreview = QStringLiteral("[{i32=7, f64=2.5}]");

        MpiQueueEntry recv = MpiQueueEntry::makePostedReceive(1, 0, 7, 16, QStringLiteral("MPI_COMM_WORLD"), 0xBB01,
                                                              QStringLiteral("halo.cpp"), 55);
        recv.datatypeSignature = QStringLiteral("f64");
        recv.elementCount = 2;

        analyzer.setRankQueueEntries(0, {}, {}, {send});
        analyzer.setRankQueueEntries(1, {recv}, {}, {});

        const MpiQueueSnapshot snap = analyzer.snapshot();
        bool foundDtypeDiag = false;
        for (const auto& d : snap.diagnostics) {
            if (d.kind == MpiQueueDiagnosticKind::DatatypeMismatch) foundDtypeDiag = true;
        }
        QVERIFY(foundDtypeDiag);
        QCOMPARE(snap.activeSends.size(), 1);
        QVERIFY(snap.activeSends.first().hasIssue);
        QCOMPARE(snap.activeSends.first().status, QStringLiteral("DATATYPE MISMATCH"));
        QCOMPARE(snap.postedReceives.size(), 1);
        QVERIFY(snap.postedReceives.first().hasIssue);

        // Now verify compatible derived vector vs predefined double produces zero mismatch diagnostics.
        send.datatypeSignature = QStringLiteral("vector(2,2,4,f64)");
        send.elementCount = 1;
        recv.datatypeSignature = QStringLiteral("f64");
        recv.elementCount = 4;
        analyzer.setRankQueueEntries(0, {}, {}, {send});
        analyzer.setRankQueueEntries(1, {recv}, {}, {});
        const MpiQueueSnapshot cleanSnap = analyzer.snapshot();
        for (const auto& d : cleanSnap.diagnostics) {
            QVERIFY(d.kind != MpiQueueDiagnosticKind::DatatypeMismatch);
        }
    }

    void testCollectiveSemanticValidationAndSkew() {
        using namespace gridlock::core;
        using namespace gridlock::core::mpi;

        QVector<MpiCollectiveCallRecord> calls;

        // Epoch 0: MPI_Op mismatch (MPI_SUM vs MPI_MAX) + arrival skew (+42.5 ms on Rank 1).
        MpiCollectiveCallRecord r0e0;
        r0e0.rank = 0;
        r0e0.primitive = QStringLiteral("MPI_Allreduce");
        r0e0.opName = QStringLiteral("MPI_SUM");
        r0e0.datatypeSignature = QStringLiteral("f64");
        r0e0.elementCount = 4;
        r0e0.seqOrder = 0;
        r0e0.enterNs = 1'000'000'000ULL;
        calls.append(r0e0);

        MpiCollectiveCallRecord r1e0 = r0e0;
        r1e0.rank = 1;
        r1e0.opName = QStringLiteral("MPI_MAX");
        r1e0.enterNs = 1'042'500'000ULL;
        r1e0.callsiteFile = QStringLiteral("solver.cpp");
        r1e0.callsiteLine = 118;
        calls.append(r1e0);

        // Epoch 1: Root mismatch + count mismatch in MPI_Bcast.
        MpiCollectiveCallRecord r0e1;
        r0e1.rank = 0;
        r0e1.primitive = QStringLiteral("MPI_Bcast");
        r0e1.datatypeSignature = QStringLiteral("f64");
        r0e1.elementCount = 4;
        r0e1.root = 0;
        r0e1.seqOrder = 1;
        calls.append(r0e1);

        MpiCollectiveCallRecord r1e1 = r0e1;
        r1e1.rank = 1;
        r1e1.elementCount = 8;
        r1e1.root = 1;
        calls.append(r1e1);

        // Epoch 2: Datatype mismatch + buffer aliasing flag in MPI_Reduce.
        MpiCollectiveCallRecord r0e2;
        r0e2.rank = 0;
        r0e2.primitive = QStringLiteral("MPI_Reduce");
        r0e2.opName = QStringLiteral("MPI_SUM");
        r0e2.datatypeSignature = QStringLiteral("i32");
        r0e2.elementCount = 4;
        r0e2.root = 0;
        r0e2.seqOrder = 2;
        r0e2.inPlaceFlags = kMpiCollFlagBufferAliasing;
        calls.append(r0e2);

        MpiCollectiveCallRecord r1e2 = r0e2;
        r1e2.rank = 1;
        r1e2.datatypeSignature = QStringLiteral("f64");
        r1e2.inPlaceFlags = kMpiCollFlagInvalidInPlace;
        calls.append(r1e2);

        // Epoch 3: Non-blocking collective ordering mismatch (MPI_Ibcast vs MPI_Iallreduce).
        MpiCollectiveCallRecord r0e3;
        r0e3.rank = 0;
        r0e3.primitive = QStringLiteral("MPI_Ibcast");
        r0e3.datatypeSignature = QStringLiteral("f64");
        r0e3.elementCount = 2;
        r0e3.root = 0;
        r0e3.isNonBlocking = true;
        r0e3.seqOrder = 3;
        calls.append(r0e3);

        MpiCollectiveCallRecord r1e3;
        r1e3.rank = 1;
        r1e3.primitive = QStringLiteral("MPI_Iallreduce");
        r1e3.opName = QStringLiteral("MPI_SUM");
        r1e3.datatypeSignature = QStringLiteral("f64");
        r1e3.elementCount = 2;
        r1e3.isNonBlocking = true;
        r1e3.seqOrder = 3;
        calls.append(r1e3);

        MpiQueueAnalyzer analyzer;
        for (const auto& c : calls) analyzer.recordCollectiveCall(c);
        const MpiQueueSnapshot snap = analyzer.snapshot();

        auto hasKind = [&](MpiCollectiveIssueKind k) {
            for (const auto& f : snap.collectiveFindings) {
                if (f.kind == k) return true;
            }
            return false;
        };
        QVERIFY(hasKind(MpiCollectiveIssueKind::OpMismatch));
        QVERIFY(hasKind(MpiCollectiveIssueKind::RootMismatch));
        QVERIFY(hasKind(MpiCollectiveIssueKind::CountMismatch));
        QVERIFY(hasKind(MpiCollectiveIssueKind::DatatypeMismatch));
        QVERIFY(hasKind(MpiCollectiveIssueKind::InPlaceAliasing));
        QVERIFY(hasKind(MpiCollectiveIssueKind::NonBlockingOrderMismatch));
        QVERIFY(hasKind(MpiCollectiveIssueKind::ArrivalSkew));
        QVERIFY(snap.lateRank.has_value());
        QCOMPARE(snap.lateRank->rank, 1);
        QVERIFY(snap.lateRank->skewMs >= 40.0);
        QCOMPARE(snap.lateRank->callsiteFile, QStringLiteral("solver.cpp"));
        QCOMPARE(snap.lateRank->callsiteLine, 118);
    }

    void testLivePmpiDatatypesPayloadAndCollectives() {
        using namespace gridlock::core;
        using namespace gridlock::core::mpi;

        const QString pmpiSo = MpiQueueAnalyzer::resolvePmpiLibraryPath();
        const QString mpicc = QStandardPaths::findExecutable(QStringLiteral("mpicc"));
        const QString mpirun = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
        if (pmpiSo.isEmpty() || mpicc.isEmpty() || mpirun.isEmpty()) {
            QSKIP("libgridlock_pmpi.so, mpicc, or mpirun unavailable in this environment");
        }

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString srcPath = tmp.filePath(QStringLiteral("dtype_coll_probe.c"));
        const QString binPath = tmp.filePath(QStringLiteral("dtype_coll_probe"));

        const QByteArray code = R"C(
#include <mpi.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

struct Packet {
  int32_t tag_id;
  double value;
};

int main(int argc, char** argv) {
  MPI_Init(&argc, &argv);
  int rank = 0;
  MPI_Comm_rank(MPI_COMM_WORLD, &rank);

  MPI_Datatype contig_t, vec_t, idx_t, struct_t, sub_t;
  MPI_Type_contiguous(2, MPI_DOUBLE, &contig_t);
  MPI_Type_commit(&contig_t);
  MPI_Type_vector(2, 2, 4, MPI_DOUBLE, &vec_t);
  MPI_Type_commit(&vec_t);
  int blks[2] = {1, 2};
  int disps[2] = {0, 2};
  MPI_Type_indexed(2, blks, disps, MPI_INT, &idx_t);
  MPI_Type_commit(&idx_t);

  int sblks[2] = {1, 1};
  MPI_Aint sdisps[2] = {offsetof(struct Packet, tag_id), offsetof(struct Packet, value)};
  MPI_Datatype stypes[2] = {MPI_INT32_T, MPI_DOUBLE};
  MPI_Type_create_struct(2, sblks, sdisps, stypes, &struct_t);
  MPI_Type_commit(&struct_t);

  int sizes[2] = {4, 4};
  int subsizes[2] = {2, 2};
  int starts[2] = {0, 0};
  MPI_Type_create_subarray(2, sizes, subsizes, starts, MPI_ORDER_C, MPI_FLOAT, &sub_t);
  MPI_Type_commit(&sub_t);
  MPI_Type_free(&contig_t);

  // Induce measurable arrival skew on rank 1 before non-blocking collectives.
  if (rank == 1) usleep(25000);
  double bcast_val = (rank == 0) ? 7.5 : 0.0;
  MPI_Request req_bcast = MPI_REQUEST_NULL;
  MPI_Ibcast(&bcast_val, 1, MPI_DOUBLE, 0, MPI_COMM_WORLD, &req_bcast);
  MPI_Wait(&req_bcast, MPI_STATUS_IGNORE);

  double in_sum = (double)(rank + 1);
  double out_sum = 0.0;
  MPI_Request req_allred = MPI_REQUEST_NULL;
  MPI_Iallreduce(&in_sum, &out_sum, 1, MPI_DOUBLE, MPI_SUM, MPI_COMM_WORLD, &req_allred);
  MPI_Wait(&req_allred, MPI_STATUS_IGNORE);

  // Leave one active Isend (struct) + Irecv (mismatched double[2]) open at finalize for SHM inspection.
  struct Packet pkt = {42, 3.25};
  double recv_buf[2] = {0.0, 0.0};
  MPI_Request orphan_req = MPI_REQUEST_NULL;
  if (rank == 0) {
    MPI_Isend(&pkt, 1, struct_t, 1, 99, MPI_COMM_WORLD, &orphan_req);
  } else {
    MPI_Irecv(recv_buf, 2, MPI_DOUBLE, 0, 99, MPI_COMM_WORLD, &orphan_req);
  }

  MPI_Barrier(MPI_COMM_WORLD);
  MPI_Finalize();
  return 0;
}
)C";
        QFile f(srcPath);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            QFAIL("Failed to open temporary MPI datatype probe source file");
        }
        f.write(code);
        f.close();

        QProcess cc;
        cc.start(mpicc, {QStringLiteral("-g"), QStringLiteral("-O0"), srcPath, QStringLiteral("-o"), binPath});
        QVERIFY2(cc.waitForFinished(15000) && cc.exitCode() == 0, cc.readAllStandardError().constData());

        const QString prefix = QStringLiteral("/gridlock_pmpi_dtype_test_%1").arg(::getpid());
        MpiQueueAnalyzer::cleanupSharedMemorySession(prefix);
        auto shmCleanup = qScopeGuard([&]() { MpiQueueAnalyzer::cleanupSharedMemorySession(prefix); });

        QProcess run;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT"), QStringLiteral("1"));
        env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT_CONFIRM"), QStringLiteral("1"));
        run.setProcessEnvironment(env);
        const QString shCmd = QStringLiteral(
            "GRIDLOCK_PMPI_HOST_MANAGED=1 GRIDLOCK_PMPI_SHM_PREFIX=\"%1\" LD_PRELOAD=\"%2\" exec \"%3\"")
                                  .arg(prefix, pmpiSo, binPath);
        run.start(mpirun, {QStringLiteral("--oversubscribe"), QStringLiteral("-np"), QStringLiteral("2"),
                           QStringLiteral("/bin/sh"), QStringLiteral("-c"), shCmd});
        QVERIFY2(run.waitForFinished(20000) && run.exitCode() == 0, run.readAllStandardError().constData());

        MpiQueueAnalyzer analyzer;
        QVERIFY(analyzer.ingestSharedMemorySession(prefix, 2));

        // 4 derived types remain active per rank (contig_t was freed).
        const auto r0Types = analyzer.datatypeRegistry().activeDatatypes(0);
        QCOMPARE(r0Types.size(), 4);
        bool sawStruct = false;
        bool sawVector = false;
        bool sawSubarray = false;
        for (const auto& t : r0Types) {
            if (t.kind == MpiDatatypeKind::Struct && t.committed) sawStruct = true;
            if (t.kind == MpiDatatypeKind::Vector && t.committed) sawVector = true;
            if (t.kind == MpiDatatypeKind::Subarray && t.committed) sawSubarray = true;
        }
        QVERIFY(sawStruct);
        QVERIFY(sawVector);
        QVERIFY(sawSubarray);

        const MpiQueueSnapshot snap = analyzer.snapshot();
        // Verify collectives (MPI_Ibcast, MPI_Iallreduce, MPI_Barrier) were captured for both ranks.
        bool sawIbcast = false;
        bool sawIallreduce = false;
        for (const auto& c : snap.collectiveCalls) {
            if (c.primitive == QStringLiteral("MPI_Ibcast")) sawIbcast = true;
            if (c.primitive == QStringLiteral("MPI_Iallreduce")) sawIallreduce = true;
        }
        QVERIFY(sawIbcast);
        QVERIFY(sawIallreduce);
        QVERIFY(snap.lateRank.has_value());
        QCOMPARE(snap.lateRank->rank, 1);
    }

    void testShmActivePayloadDecodingAndMismatch() {
        using namespace gridlock::core;

        const QString prefix = QStringLiteral("/gridlock_pmpi_active_decode_%1").arg(::getpid());
        MpiQueueAnalyzer::cleanupSharedMemorySession(prefix);
        auto shmCleanup = qScopeGuard([&]() { MpiQueueAnalyzer::cleanupSharedMemorySession(prefix); });

        auto writeRank = [&](int r) {
            const QByteArray seg = QStringLiteral("%1_r%2").arg(prefix).arg(r).toUtf8();
            const int fd = ::shm_open(seg.constData(), O_CREAT | O_RDWR, 0600);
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
            shm->world_size = 2;
            shm->seq = 2u;
            shm->slot_count = 1u;

            if (r == 0) {
                shm->dtype_count = 1u;
                auto& dt = shm->dtypes[0];
                dt.active = 1u;
                dt.kind = GRIDLOCK_PMPI_DTYPE_STRUCT;
                dt.committed = 1u;
                dt.dtype_handle = 0x5501ULL;
                dt.type_size = 12;
                dt.extent = 16;
                dt.elem_count = 2;
                dt.field_count = 2;
                dt.field_offsets[0] = 0;
                dt.field_scalars[0] = GRIDLOCK_PMPI_SCALAR_I32;
                dt.field_counts[0] = 1;
                dt.field_offsets[1] = 8;
                dt.field_scalars[1] = GRIDLOCK_PMPI_SCALAR_F64;
                dt.field_counts[1] = 1;
                std::strncpy(dt.sig_utf8, "struct{i32,f64}", sizeof(dt.sig_utf8) - 1);

                struct Pkt { int32_t id; int32_t pad; double val; } pkt{99, 0, 6.5};
                auto& s = shm->entries[0];
                s.state = GRIDLOCK_PMPI_SLOT_ACTIVE;
                s.op_kind = GRIDLOCK_PMPI_OP_ISEND;
                s.rank = 0;
                s.peer = 1;
                s.tag = 12;
                s.bytes = 16;
                s.request_ptr = 0x9001ULL;
                s.datatype_handle = 0x5501ULL;
                s.elem_count = 1;
                s.preview_len = sizeof(pkt);
                std::strncpy(s.comm_utf8, "MPI_COMM_WORLD", sizeof(s.comm_utf8) - 1);
                std::strncpy(s.datatype_sig_utf8, "struct{i32,f64}", sizeof(s.datatype_sig_utf8) - 1);
                std::memcpy(s.preview_bytes, &pkt, sizeof(pkt));
            } else {
                auto& s = shm->entries[0];
                s.state = GRIDLOCK_PMPI_SLOT_ACTIVE;
                s.op_kind = GRIDLOCK_PMPI_OP_IRECV;
                s.rank = 1;
                s.peer = 0;
                s.tag = 12;
                s.bytes = 16;
                s.request_ptr = 0x9002ULL;
                s.elem_count = 2;
                std::strncpy(s.comm_utf8, "MPI_COMM_WORLD", sizeof(s.comm_utf8) - 1);
                std::strncpy(s.datatype_sig_utf8, "f64", sizeof(s.datatype_sig_utf8) - 1);
            }
            ::munmap(mapped, sizeof(gridlock_pmpi_rank_shm_t));
        };

        writeRank(0);
        writeRank(1);

        MpiQueueAnalyzer analyzer;
        QVERIFY(analyzer.ingestSharedMemorySession(prefix, 2));
        const MpiQueueSnapshot snap = analyzer.snapshot();
        QCOMPARE(snap.activeSends.size(), 1);
        QCOMPARE(snap.activeSends.first().payloadPreview, QStringLiteral("[{i32=99, f64=6.5}]"));
        QVERIFY(snap.activeSends.first().hasIssue);
        QCOMPARE(snap.activeSends.first().status, QStringLiteral("DATATYPE MISMATCH"));

        MpiQueueAnalyzer::cleanupSharedMemorySession(prefix);
    }
};

int run_mpi_datatype_and_collectives(int argc, char** argv) {
    TestMpiDatatypeAndCollectives tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_mpi_datatype_and_collectives.moc"
