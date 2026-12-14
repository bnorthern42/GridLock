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
    }
};

int run_hybrid_mpi_omp_analyzer(int argc, char** argv) {
    TestHybridMpiOmpAnalyzer tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "test_hybrid_mpi_omp_analyzer.moc"
