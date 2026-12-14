/// @file HybridMpiOmpAnalyzer.cpp
/// @brief Implementation of the hybrid `MPI_Init_thread` concurrency linter and rank/team/thread correlation helpers.

#include "core/analyzers/HybridMpiOmpAnalyzer.hpp"

#include <QStringList>

#include <algorithm>

namespace gridlock::core::analyzers {

MpiThreadLevel HybridMpiOmpAnalyzer::parseThreadLevel(QStringView text) noexcept {
    const QStringView t = text.trimmed();
    if (t.isEmpty()) return MpiThreadLevel::Unknown;
    if (t == u"0" || t.compare(u"MPI_THREAD_SINGLE", Qt::CaseInsensitive) == 0 ||
        t.compare(u"SINGLE", Qt::CaseInsensitive) == 0) {
        return MpiThreadLevel::Single;
    }
    if (t == u"1" || t.compare(u"MPI_THREAD_FUNNELED", Qt::CaseInsensitive) == 0 ||
        t.compare(u"FUNNELED", Qt::CaseInsensitive) == 0) {
        return MpiThreadLevel::Funneled;
    }
    if (t == u"2" || t.compare(u"MPI_THREAD_SERIALIZED", Qt::CaseInsensitive) == 0 ||
        t.compare(u"SERIALIZED", Qt::CaseInsensitive) == 0) {
        return MpiThreadLevel::Serialized;
    }
    if (t == u"3" || t.compare(u"MPI_THREAD_MULTIPLE", Qt::CaseInsensitive) == 0 ||
        t.compare(u"MULTIPLE", Qt::CaseInsensitive) == 0) {
        return MpiThreadLevel::Multiple;
    }
    return MpiThreadLevel::Unknown;
}

QString HybridMpiOmpAnalyzer::threadLevelLabel(MpiThreadLevel level) {
    switch (level) {
        case MpiThreadLevel::Single: return QStringLiteral("MPI_THREAD_SINGLE");
        case MpiThreadLevel::Funneled: return QStringLiteral("MPI_THREAD_FUNNELED");
        case MpiThreadLevel::Serialized: return QStringLiteral("MPI_THREAD_SERIALIZED");
        case MpiThreadLevel::Multiple: return QStringLiteral("MPI_THREAD_MULTIPLE");
        case MpiThreadLevel::Unknown:
        default: return QStringLiteral("MPI_THREAD_UNKNOWN");
    }
}

QString HybridMpiOmpAnalyzer::violationKindLabel(HybridViolationKind kind) {
    switch (kind) {
        case HybridViolationKind::SingleLevelMultiThreadMpi:
            return QStringLiteral("MPI_THREAD_SINGLE Violation");
        case HybridViolationKind::FunneledNonMasterMpi:
            return QStringLiteral("MPI_THREAD_FUNNELED Non-Master Call");
        case HybridViolationKind::SerializedConcurrentMpi:
            return QStringLiteral("MPI_THREAD_SERIALIZED Concurrent Call");
    }
    return QStringLiteral("Hybrid MPI+OpenMP Violation");
}

bool HybridMpiOmpAnalyzer::isMpiCallName(QStringView funcName) noexcept {
    const QStringView f = funcName.trimmed();
    const bool startsMpi = f.startsWith(u"MPI_", Qt::CaseSensitive) ||
                           f.startsWith(u"PMPI_", Qt::CaseSensitive);
    if (!startsMpi) return false;
    if (f == u"MPI_Init" || f == u"PMPI_Init" ||
        f == u"MPI_Init_thread" || f == u"PMPI_Init_thread" ||
        f == u"MPI_Initialized" || f == u"PMPI_Initialized" ||
        f == u"MPI_Query_thread" || f == u"PMPI_Query_thread" ||
        f == u"MPI_Is_thread_main" || f == u"PMPI_Is_thread_main") {
        return false;
    }
    return true;
}

QString HybridMpiOmpAnalyzer::formatCorrelationBadge(int mpiRank,
                                                     uint64_t teamId,
                                                     int ompThreadNum,
                                                     uint64_t taskId) {
    QString base = QStringLiteral("Rank %1 -> Team #%2 -> OMP #%3")
                       .arg(mpiRank)
                       .arg(teamId)
                       .arg(ompThreadNum);
    if (taskId > 0) {
        base += QStringLiteral(" (Task #%1)").arg(taskId);
    }
    return base;
}

HybridAnalysisReport HybridMpiOmpAnalyzer::analyze(const QVector<HybridRankCorrelation>& ranks) {
    HybridAnalysisReport report;
    for (const auto& r : ranks) {
        if (r.mpiRank < 0 || r.mpiRank >= kMaxHybridSingleHostRanks) continue;
        report.correlations.push_back(r);

        if (r.providedThreadLevel == MpiThreadLevel::Unknown ||
            r.providedThreadLevel == MpiThreadLevel::Multiple) {
            continue;
        }

        const int observedThreads = static_cast<int>(r.threads.size());
        QVector<const HybridThreadContext*> activeMpiCallers;
        for (const auto& th : r.threads) {
            if (!isMpiCallName(th.activeMpiPrimitive)) continue;
            activeMpiCallers.push_back(&th);
            const int teamSize = (std::max)(observedThreads, th.activeTeamThreads);

            if (r.providedThreadLevel == MpiThreadLevel::Single && teamSize > 1) {
                report.violations.push_back({
                    HybridViolationKind::SingleLevelMultiThreadMpi,
                    r.mpiRank,
                    th.teamId,
                    {th.ompThreadNum},
                    th.activeMpiPrimitive,
                    QStringLiteral("Rank %1 called %2 on OMP #%3 inside a %4-thread team under MPI_THREAD_SINGLE")
                        .arg(r.mpiRank)
                        .arg(th.activeMpiPrimitive)
                        .arg(th.ompThreadNum)
                        .arg(teamSize),
                });
            } else if (r.providedThreadLevel == MpiThreadLevel::Funneled && th.ompThreadNum != 0) {
                report.violations.push_back({
                    HybridViolationKind::FunneledNonMasterMpi,
                    r.mpiRank,
                    th.teamId,
                    {th.ompThreadNum},
                    th.activeMpiPrimitive,
                    QStringLiteral("Rank %1 called %2 from non-master OMP #%3 under MPI_THREAD_FUNNELED (only tid 0 permitted)")
                        .arg(r.mpiRank)
                        .arg(th.activeMpiPrimitive)
                        .arg(th.ompThreadNum),
                });
            }
        }

        if (r.providedThreadLevel == MpiThreadLevel::Serialized && activeMpiCallers.size() >= 2) {
            QVector<int> tids;
            QStringList prims;
            tids.reserve(activeMpiCallers.size());
            for (const auto* th : activeMpiCallers) {
                tids.push_back(th->ompThreadNum);
                if (!prims.contains(th->activeMpiPrimitive)) prims.append(th->activeMpiPrimitive);
            }
            QStringList tidLabels;
            for (const int t : tids) tidLabels.append(QStringLiteral("#%1").arg(t));
            report.violations.push_back({
                HybridViolationKind::SerializedConcurrentMpi,
                r.mpiRank,
                activeMpiCallers.first()->teamId,
                tids,
                prims.join(QStringLiteral(" / ")),
                QStringLiteral("Rank %1 has %2 threads (%3) concurrently inside %4 under MPI_THREAD_SERIALIZED")
                    .arg(r.mpiRank)
                    .arg(activeMpiCallers.size())
                    .arg(tidLabels.join(QStringLiteral(", ")), prims.join(QStringLiteral(" / "))),
            });
        }
    }
    return report;
}

}  // namespace gridlock::core::analyzers
