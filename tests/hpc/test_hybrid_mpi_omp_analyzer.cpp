/// @file test_hybrid_mpi_omp_analyzer.cpp
/// @brief Unit tests for `HybridMpiOmpAnalyzer` (`MPI_Init_thread` concurrency linter &
///        `MPI Rank -> OpenMP Team -> Thread/Task` correlation helpers).

#include "core/analyzers/HybridMpiOmpAnalyzer.hpp"

#include <QtTest/QtTest>

using namespace gridlock::core::analyzers;

class TestHybridMpiOmpAnalyzer : public QObject {
    Q_OBJECT

private slots:
    void testThreadSingleFunneledSerializedMultipleRules() {
        // 1. MPI_THREAD_SINGLE with 4-thread team calling MPI_Send -> flagged.
        HybridRankCorrelation r0;
        r0.mpiRank = 0;
        r0.providedThreadLevel = MpiThreadLevel::Single;
        r0.threads = {
            {0, 7, 1, 0, 1, 4, 0, QStringLiteral("MPI_Send"), QStringLiteral("stencil.cpp:42")},
            {0, 7, 1, 1, 2, 4, 0, QString(), QStringLiteral("stencil.cpp:50")},
        };
        auto rep = HybridMpiOmpAnalyzer::analyze({r0});
        QCOMPARE(rep.violations.size(), 1);
        QCOMPARE(rep.violations[0].kind, HybridViolationKind::SingleLevelMultiThreadMpi);

        // 2. MPI_THREAD_FUNNELED: tid 0 calling MPI_Allreduce is clean; tid 2 calling MPI_Isend is flagged.
        HybridRankCorrelation r1;
        r1.mpiRank = 1;
        r1.providedThreadLevel = MpiThreadLevel::Funneled;
        r1.threads = {
            {1, 8, 1, 0, 1, 4, 0, QStringLiteral("MPI_Allreduce"), QStringLiteral("main.cpp:60")},
            {1, 8, 1, 2, 3, 4, 0, QStringLiteral("MPI_Isend"), QStringLiteral("main.cpp:74")},
        };
        rep = HybridMpiOmpAnalyzer::analyze({r1});
        QCOMPARE(rep.violations.size(), 1);
        QCOMPARE(rep.violations[0].kind, HybridViolationKind::FunneledNonMasterMpi);
        QCOMPARE(rep.violations[0].ompThreadNums, QVector<int>{2});

        // 3. MPI_THREAD_SERIALIZED: single caller clean; 2 concurrent callers flagged.
        HybridRankCorrelation r2;
        r2.mpiRank = 2;
        r2.providedThreadLevel = MpiThreadLevel::Serialized;
        r2.threads = {
            {2, 9, 1, 1, 2, 4, 0, QStringLiteral("MPI_Send"), QStringLiteral("halo.cpp:18")},
        };
        QCOMPARE(HybridMpiOmpAnalyzer::analyze({r2}).violations.size(), 0);

        r2.threads.push_back({2, 9, 1, 3, 4, 4, 0, QStringLiteral("MPI_Recv"), QStringLiteral("halo.cpp:22")});
        rep = HybridMpiOmpAnalyzer::analyze({r2});
        QCOMPARE(rep.violations.size(), 1);
        QCOMPARE(rep.violations[0].kind, HybridViolationKind::SerializedConcurrentMpi);
        QCOMPARE(rep.violations[0].ompThreadNums, (QVector<int>{1, 3}));

        // 4. MPI_THREAD_MULTIPLE: concurrent MPI calls on multiple threads are permitted.
        r2.providedThreadLevel = MpiThreadLevel::Multiple;
        QCOMPARE(HybridMpiOmpAnalyzer::analyze({r2}).violations.size(), 0);
    }

    void testCorrelationBadgeAndLevelParsing() {
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"MPI_THREAD_FUNNELED"), MpiThreadLevel::Funneled);
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"2"), MpiThreadLevel::Serialized);
        QVERIFY(HybridMpiOmpAnalyzer::isMpiCallName(u"MPI_Send"));
        QVERIFY(!HybridMpiOmpAnalyzer::isMpiCallName(u"MPI_Init_thread"));
        QCOMPARE(HybridMpiOmpAnalyzer::formatCorrelationBadge(2, 7, 3, 12),
                 QStringLiteral("Rank 2 -> Team #7 -> OMP #3 (Task #12)"));
        QCOMPARE(HybridMpiOmpAnalyzer::formatCorrelationBadge(0, 1, 0, 0),
                 QStringLiteral("Rank 0 -> Team #1 -> OMP #0"));

        // Exhaustive level parsing, labels, and MPI exempt-call filtering.
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"0"), MpiThreadLevel::Single);
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"  single "), MpiThreadLevel::Single);
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"1"), MpiThreadLevel::Funneled);
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"serialized"), MpiThreadLevel::Serialized);
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"3"), MpiThreadLevel::Multiple);
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"MPI_THREAD_MULTIPLE"), MpiThreadLevel::Multiple);
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u""), MpiThreadLevel::Unknown);
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"4"), MpiThreadLevel::Unknown);
        QCOMPARE(HybridMpiOmpAnalyzer::parseThreadLevel(u"-1"), MpiThreadLevel::Unknown);

        QCOMPARE(HybridMpiOmpAnalyzer::threadLevelLabel(MpiThreadLevel::Single), QStringLiteral("MPI_THREAD_SINGLE"));
        QCOMPARE(HybridMpiOmpAnalyzer::threadLevelLabel(MpiThreadLevel::Funneled), QStringLiteral("MPI_THREAD_FUNNELED"));
        QCOMPARE(HybridMpiOmpAnalyzer::threadLevelLabel(MpiThreadLevel::Serialized), QStringLiteral("MPI_THREAD_SERIALIZED"));
        QCOMPARE(HybridMpiOmpAnalyzer::threadLevelLabel(MpiThreadLevel::Multiple), QStringLiteral("MPI_THREAD_MULTIPLE"));
        QCOMPARE(HybridMpiOmpAnalyzer::threadLevelLabel(MpiThreadLevel::Unknown), QStringLiteral("MPI_THREAD_UNKNOWN"));

        QVERIFY(HybridMpiOmpAnalyzer::violationKindLabel(HybridViolationKind::SingleLevelMultiThreadMpi).contains(QStringLiteral("SINGLE")));
        QVERIFY(HybridMpiOmpAnalyzer::violationKindLabel(HybridViolationKind::FunneledNonMasterMpi).contains(QStringLiteral("FUNNELED")));
        QVERIFY(HybridMpiOmpAnalyzer::violationKindLabel(HybridViolationKind::SerializedConcurrentMpi).contains(QStringLiteral("SERIALIZED")));

        QVERIFY(HybridMpiOmpAnalyzer::isMpiCallName(u"PMPI_Allreduce"));
        QVERIFY(HybridMpiOmpAnalyzer::isMpiCallName(u"  MPI_Barrier  "));
        QVERIFY(!HybridMpiOmpAnalyzer::isMpiCallName(u"MPI_Init"));
        QVERIFY(!HybridMpiOmpAnalyzer::isMpiCallName(u"PMPI_Init"));
        QVERIFY(!HybridMpiOmpAnalyzer::isMpiCallName(u"PMPI_Init_thread"));
        QVERIFY(!HybridMpiOmpAnalyzer::isMpiCallName(u"MPI_Initialized"));
        QVERIFY(!HybridMpiOmpAnalyzer::isMpiCallName(u"MPI_Query_thread"));
        QVERIFY(!HybridMpiOmpAnalyzer::isMpiCallName(u"PMPI_Is_thread_main"));
        QVERIFY(!HybridMpiOmpAnalyzer::isMpiCallName(u"mpi_send"));
        QVERIFY(!HybridMpiOmpAnalyzer::isMpiCallName(u"omp_get_thread_num"));
    }

    void testEmptySingleRankAndRankBoundaryInputs() {
        // Empty input produces empty report with no violations.
        const auto emptyRep = HybridMpiOmpAnalyzer::analyze({});
        QVERIFY(emptyRep.correlations.isEmpty());
        QVERIFY(emptyRep.violations.isEmpty());
        QVERIFY(!emptyRep.hasViolations());

        // Single rank with empty thread list is retained in correlations with zero violations.
        HybridRankCorrelation emptyThreads;
        emptyThreads.mpiRank = 0;
        emptyThreads.providedThreadLevel = MpiThreadLevel::Single;
        const auto noThreadRep = HybridMpiOmpAnalyzer::analyze({emptyThreads});
        QCOMPARE(noThreadRep.correlations.size(), 1);
        QVERIFY(!noThreadRep.hasViolations());

        // Single rank under MPI_THREAD_SINGLE with 1-thread team calling MPI_Send is clean.
        HybridRankCorrelation singleClean;
        singleClean.mpiRank = 0;
        singleClean.providedThreadLevel = MpiThreadLevel::Single;
        singleClean.threads = {
            {0, 1, 1, 0, 1, 1, 0, QStringLiteral("MPI_Send"), QStringLiteral("a.cpp:10")},
        };
        QVERIFY(!HybridMpiOmpAnalyzer::analyze({singleClean}).hasViolations());

        // Single rank under MPI_THREAD_SINGLE with 1 observed thread but activeTeamThreads == 4 is flagged.
        HybridRankCorrelation singleActiveTeam = singleClean;
        singleActiveTeam.threads[0].activeTeamThreads = 4;
        const auto activeTeamRep = HybridMpiOmpAnalyzer::analyze({singleActiveTeam});
        QCOMPARE(activeTeamRep.violations.size(), 1);
        QCOMPARE(activeTeamRep.violations[0].kind, HybridViolationKind::SingleLevelMultiThreadMpi);

        // Exempt MPI query call inside a 4-thread team under MPI_THREAD_SINGLE is NOT flagged.
        HybridRankCorrelation singleExempt = singleActiveTeam;
        singleExempt.threads[0].activeMpiPrimitive = QStringLiteral("MPI_Query_thread");
        QVERIFY(!HybridMpiOmpAnalyzer::analyze({singleExempt}).hasViolations());

        // Out-of-range ranks (< 0 or >= kMaxHybridSingleHostRanks) are ignored; valid boundary max-1 is kept.
        HybridRankCorrelation negRank;
        negRank.mpiRank = -1;
        negRank.providedThreadLevel = MpiThreadLevel::Funneled;
        negRank.threads = {{-1, 1, 1, 2, 3, 4, 0, QStringLiteral("MPI_Send"), QString()}};

        HybridRankCorrelation tooHighRank = negRank;
        tooHighRank.mpiRank = kMaxHybridSingleHostRanks;
        tooHighRank.threads[0].mpiRank = kMaxHybridSingleHostRanks;

        HybridRankCorrelation maxValidRank = negRank;
        maxValidRank.mpiRank = kMaxHybridSingleHostRanks - 1;
        maxValidRank.threads[0].mpiRank = kMaxHybridSingleHostRanks - 1;

        const auto boundRep = HybridMpiOmpAnalyzer::analyze({negRank, tooHighRank, maxValidRank});
        QCOMPARE(boundRep.correlations.size(), 1);
        QCOMPARE(boundRep.correlations[0].mpiRank, kMaxHybridSingleHostRanks - 1);
        QCOMPARE(boundRep.violations.size(), 1);
        QCOMPARE(boundRep.violations[0].mpiRank, kMaxHybridSingleHostRanks - 1);
    }

    void testMultiRankMixedThreadLevelsAndMultipleNegativeCases() {
        // Multi-rank job where ranks negotiated mismatched MPI_Init_thread levels simultaneously.
        HybridRankCorrelation rank0;
        rank0.mpiRank = 0;
        rank0.providedThreadLevel = MpiThreadLevel::Single;
        rank0.threads = {
            {0, 10, 1, 0, 1, 4, 0, QStringLiteral("PMPI_Send"), QStringLiteral("step.cpp:20")},
            {0, 10, 1, 1, 2, 4, 0, QString(), QStringLiteral("step.cpp:25")},
        };

        HybridRankCorrelation rank1;
        rank1.mpiRank = 1;
        rank1.providedThreadLevel = MpiThreadLevel::Funneled;
        rank1.threads = {
            {1, 11, 1, 0, 1, 4, 0, QStringLiteral("MPI_Barrier"), QStringLiteral("step.cpp:30")},
            {1, 11, 1, 1, 2, 4, 0, QStringLiteral("MPI_Isend"), QStringLiteral("step.cpp:35")},
            {1, 11, 1, 3, 4, 4, 0, QStringLiteral("MPI_Irecv"), QStringLiteral("step.cpp:40")},
        };

        HybridRankCorrelation rank2;
        rank2.mpiRank = 2;
        rank2.providedThreadLevel = MpiThreadLevel::Serialized;
        rank2.threads = {
            {2, 12, 1, 0, 1, 4, 0, QStringLiteral("MPI_Send"), QStringLiteral("step.cpp:50")},
            {2, 12, 1, 1, 2, 4, 0, QStringLiteral("MPI_Recv"), QStringLiteral("step.cpp:55")},
            {2, 12, 1, 2, 3, 4, 0, QStringLiteral("MPI_Send"), QStringLiteral("step.cpp:58")},
        };

        HybridRankCorrelation rank3;
        rank3.mpiRank = 3;
        rank3.providedThreadLevel = MpiThreadLevel::Multiple;
        rank3.threads = {
            {3, 13, 1, 0, 1, 8, 1, QStringLiteral("MPI_Allreduce"), QStringLiteral("step.cpp:60")},
            {3, 13, 1, 1, 2, 8, 2, QStringLiteral("MPI_Isend"), QStringLiteral("step.cpp:62")},
            {3, 13, 1, 5, 6, 8, 3, QStringLiteral("PMPI_Irecv"), QStringLiteral("step.cpp:64")},
        };

        HybridRankCorrelation rank4;
        rank4.mpiRank = 4;
        rank4.providedThreadLevel = MpiThreadLevel::Unknown;
        rank4.threads = {
            {4, 14, 1, 2, 3, 4, 0, QStringLiteral("MPI_Send"), QStringLiteral("step.cpp:70")},
            {4, 14, 1, 3, 4, 4, 0, QStringLiteral("MPI_Recv"), QStringLiteral("step.cpp:72")},
        };

        const auto mixedRep = HybridMpiOmpAnalyzer::analyze({rank0, rank1, rank2, rank3, rank4});
        QCOMPARE(mixedRep.correlations.size(), 5);
        QVERIFY(mixedRep.hasViolations());
        // Rank 0: 1 Single violation; Rank 1: 2 Funneled violations; Rank 2: 1 Serialized violation;
        // Rank 3 (Multiple) and Rank 4 (Unknown): 0 violations.
        QCOMPARE(mixedRep.violations.size(), 4);

        QCOMPARE(mixedRep.violations[0].mpiRank, 0);
        QCOMPARE(mixedRep.violations[0].kind, HybridViolationKind::SingleLevelMultiThreadMpi);

        QCOMPARE(mixedRep.violations[1].mpiRank, 1);
        QCOMPARE(mixedRep.violations[1].kind, HybridViolationKind::FunneledNonMasterMpi);
        QCOMPARE(mixedRep.violations[1].ompThreadNums, (QVector<int>{1}));

        QCOMPARE(mixedRep.violations[2].mpiRank, 1);
        QCOMPARE(mixedRep.violations[2].kind, HybridViolationKind::FunneledNonMasterMpi);
        QCOMPARE(mixedRep.violations[2].ompThreadNums, (QVector<int>{3}));

        QCOMPARE(mixedRep.violations[3].mpiRank, 2);
        QCOMPARE(mixedRep.violations[3].kind, HybridViolationKind::SerializedConcurrentMpi);
        QCOMPARE(mixedRep.violations[3].ompThreadNums, (QVector<int>{0, 1, 2}));
        QCOMPARE(mixedRep.violations[3].mpiPrimitive, QStringLiteral("MPI_Send / MPI_Recv"));

        // MPI_THREAD_MULTIPLE negative case: multiple ranks with heavy concurrent non-master MPI traffic
        // must produce zero false-positive violations.
        HybridRankCorrelation multiA = rank3;
        multiA.mpiRank = 0;
        HybridRankCorrelation multiB = rank3;
        multiB.mpiRank = 1;
        multiB.threads[0].mpiRank = 1;
        multiB.threads[1].mpiRank = 1;
        multiB.threads[2].mpiRank = 1;
        const auto multiClean = HybridMpiOmpAnalyzer::analyze({multiA, multiB});
        QCOMPARE(multiClean.correlations.size(), 2);
        QVERIFY(!multiClean.hasViolations());
        QVERIFY(multiClean.violations.isEmpty());
    }
};

int run_hybrid_mpi_omp_analyzer(int argc, char** argv) {
    TestHybridMpiOmpAnalyzer tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_hybrid_mpi_omp_analyzer.moc"
