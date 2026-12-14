/// @file HybridMpiOmpAnalyzer.hpp
/// @brief Live `MPI_Init_thread` concurrency linter and `MPI Rank -> OpenMP Team -> Thread/Task`
///        correlation engine for single-host (`<= 256` ranks) hybrid MPI+OpenMP debugging.

#pragma once

#include "core/mpi/MpiLimits.hpp"

#include <QString>
#include <QStringView>
#include <QVector>

#include <cstdint>

namespace gridlock::core::analyzers {

/// @brief Single-host maximum MPI rank count correlated by `HybridMpiOmpAnalyzer`.
inline constexpr int kMaxHybridSingleHostRanks = gridlock::core::mpi::kMaxMpiRanks;

/// @brief Thread support level returned by `MPI_Init_thread` / `MPI_Query_thread`.
enum class MpiThreadLevel : int {
    Unknown = -1,
    Single = 0,      ///< `MPI_THREAD_SINGLE`: only one thread will execute.
    Funneled = 1,    ///< `MPI_THREAD_FUNNELED`: only master thread (`tid == 0`) may call MPI.
    Serialized = 2,  ///< `MPI_THREAD_SERIALIZED`: multiple threads may call MPI, but only one at a time.
    Multiple = 3,    ///< `MPI_THREAD_MULTIPLE`: multiple threads may call MPI concurrently.
};

/// @brief Hybrid MPI + OpenMP thread-safety violation category.
enum class HybridViolationKind {
    SingleLevelMultiThreadMpi = 0,  ///< `MPI_*` called under `MPI_THREAD_SINGLE` while `activeTeamThreads > 1`.
    FunneledNonMasterMpi = 1,       ///< `MPI_*` called by `ompThreadNum != 0` under `MPI_THREAD_FUNNELED`.
    SerializedConcurrentMpi = 2,    ///< 2+ threads concurrently inside `MPI_*` under `MPI_THREAD_SERIALIZED`.
};

/// @brief Correlated execution context for one OpenMP thread inside an MPI rank.
struct HybridThreadContext {
    int mpiRank = 0;
    uint64_t teamId = 0;
    int nestingLevel = 1;
    int ompThreadNum = 0;
    int debuggerThreadId = 1;
    int activeTeamThreads = 1;
    uint64_t currentTaskId = 0;
    QString activeMpiPrimitive;
    QString sourceLocation;
};

/// @brief Per-rank correlation snapshot pairing `MPI_Init_thread` level with active OpenMP threads.
struct HybridRankCorrelation {
    int mpiRank = 0;
    MpiThreadLevel providedThreadLevel = MpiThreadLevel::Unknown;
    QVector<HybridThreadContext> threads;
};

/// @brief Single `MPI_Init_thread` concurrency violation detected by `HybridMpiOmpAnalyzer`.
struct HybridViolation {
    HybridViolationKind kind = HybridViolationKind::SingleLevelMultiThreadMpi;
    int mpiRank = 0;
    uint64_t teamId = 0;
    QVector<int> ompThreadNums;
    QString mpiPrimitive;
    QString summary;
};

/// @brief Aggregated hybrid MPI+OpenMP correlation and linter report.
struct HybridAnalysisReport {
    QVector<HybridRankCorrelation> correlations;
    QVector<HybridViolation> violations;

    bool hasViolations() const noexcept { return !violations.isEmpty(); }
};

/// @brief Stateless analyzer correlating `MPI Rank -> OpenMP Team -> Thread/Task` and linting `MPI_Init_thread` rules.
class HybridMpiOmpAnalyzer {
public:
    /// @brief Parses `"MPI_THREAD_SINGLE"`, `"FUNNELED"`, `"SERIALIZED"`, `"MULTIPLE"`, or numeric `"0".."3"`.
    static MpiThreadLevel parseThreadLevel(QStringView text) noexcept;

    /// @brief Returns the canonical `MPI_THREAD_*` label for @p level.
    static QString threadLevelLabel(MpiThreadLevel level);

    /// @brief Returns a human-readable badge label for @p kind.
    static QString violationKindLabel(HybridViolationKind kind);

    /// @brief Returns true if @p funcName is an MPI communication/runtime call subject to `MPI_Init_thread` rules.
    static bool isMpiCallName(QStringView funcName) noexcept;

    /// @brief Formats a compact `Rank R -> Team #T -> OMP #K (Task #X)` correlation badge.
    static QString formatCorrelationBadge(int mpiRank,
                                          uint64_t teamId,
                                          int ompThreadNum,
                                          uint64_t taskId = 0);

    /// @brief Lints all provided per-rank hybrid snapshots against `MPI_THREAD_SINGLE`, `FUNNELED`, and `SERIALIZED` rules.
    [[nodiscard]] static HybridAnalysisReport analyze(const QVector<HybridRankCorrelation>& ranks);
};

}  // namespace gridlock::core::analyzers
