/// @file MpiCollectiveValidator.cpp
/// @brief Cross-rank MPI collective semantic, ordering, `MPI_IN_PLACE` aliasing, and arrival-skew validator.

#include "core/mpi/MpiCollectiveValidator.hpp"
#include "core/mpi/MpiDatatypeRegistry.hpp"

#include <QMap>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace gridlock::core::mpi {

namespace {

struct EpochKey {
    QString communicator;
    uint32_t seqOrder = 0;

    bool operator<(const EpochKey& other) const {
        if (communicator != other.communicator) return communicator < other.communicator;
        return seqOrder < other.seqOrder;
    }
};

} // namespace

QString MpiCollectiveValidator::issueKindLabel(MpiCollectiveIssueKind kind) {
    switch (kind) {
        case MpiCollectiveIssueKind::OpMismatch: return QStringLiteral("MPI_Op Mismatch");
        case MpiCollectiveIssueKind::DatatypeMismatch: return QStringLiteral("Datatype Mismatch");
        case MpiCollectiveIssueKind::CountMismatch: return QStringLiteral("Element Count Mismatch");
        case MpiCollectiveIssueKind::RootMismatch: return QStringLiteral("Root Rank Mismatch");
        case MpiCollectiveIssueKind::InPlaceAliasing: return QStringLiteral("MPI_IN_PLACE / Buffer Aliasing");
        case MpiCollectiveIssueKind::NonBlockingOrderMismatch: return QStringLiteral("Non-Blocking Collective Order");
        case MpiCollectiveIssueKind::ArrivalSkew: return QStringLiteral("Collective Arrival Skew");
    }
    return QStringLiteral("Collective Issue");
}

MpiCollectiveValidationReport MpiCollectiveValidator::validate(const QVector<MpiCollectiveCallRecord>& calls,
                                                               double skewThresholdMs) {
    MpiCollectiveValidationReport report;
    if (calls.isEmpty()) return report;

    // 1. Per-call MPI_IN_PLACE and sendbuf/recvbuf aliasing checks (valid even on single rank).
    for (const MpiCollectiveCallRecord& c : calls) {
        const QString comm = c.communicator.isEmpty() ? QStringLiteral("MPI_COMM_WORLD") : c.communicator;
        if ((c.inPlaceFlags & kMpiCollFlagBufferAliasing) != 0u) {
            MpiCollectiveSemanticFinding f;
            f.kind = MpiCollectiveIssueKind::InPlaceAliasing;
            f.isError = true;
            f.communicator = comm;
            f.primitive = c.primitive;
            f.seqOrder = c.seqOrder;
            f.involvedRanks = {c.rank};
            f.summary = QStringLiteral("Buffer aliasing in %1 on Rank %2").arg(c.primitive).arg(c.rank);
            f.detail = QStringLiteral("Rank %1 passed identical non-null sendbuf and recvbuf to %2 on %3 "
                                      "without using MPI_IN_PLACE.")
                           .arg(c.rank)
                           .arg(c.primitive, comm);
            report.findings.append(f);
        }
        if ((c.inPlaceFlags & kMpiCollFlagInvalidInPlace) != 0u) {
            MpiCollectiveSemanticFinding f;
            f.kind = MpiCollectiveIssueKind::InPlaceAliasing;
            f.isError = true;
            f.communicator = comm;
            f.primitive = c.primitive;
            f.seqOrder = c.seqOrder;
            f.involvedRanks = {c.rank};
            f.summary = QStringLiteral("Invalid MPI_IN_PLACE in %1 on Rank %2").arg(c.primitive).arg(c.rank);
            f.detail = QStringLiteral("Rank %1 used MPI_IN_PLACE in an invalid buffer slot for %2 on %3 "
                                      "(e.g. non-root MPI_Reduce or recvbuf == MPI_IN_PLACE).")
                           .arg(c.rank)
                           .arg(c.primitive, comm);
            report.findings.append(f);
        }
    }

    // 2. Group calls by (communicator, seqOrder) and deduplicate per rank.
    QMap<EpochKey, QMap<int, MpiCollectiveCallRecord>> epochs;
    for (const MpiCollectiveCallRecord& c : calls) {
        if (c.rank < 0) continue;
        EpochKey key;
        key.communicator = c.communicator.isEmpty() ? QStringLiteral("MPI_COMM_WORLD") : c.communicator;
        key.seqOrder = c.seqOrder;
        epochs[key].insert(c.rank, c);
    }

    for (auto it = epochs.constBegin(); it != epochs.constEnd(); ++it) {
        const EpochKey& key = it.key();
        const QMap<int, MpiCollectiveCallRecord>& rankMap = it.value();
        if (rankMap.size() < 2) continue;

        QVector<MpiCollectiveCallRecord> group;
        group.reserve(rankMap.size());
        QVector<int> allRanks;
        allRanks.reserve(rankMap.size());
        for (auto rit = rankMap.constBegin(); rit != rankMap.constEnd(); ++rit) {
            group.append(rit.value());
            allRanks.append(rit.key());
        }

        const MpiCollectiveCallRecord& base = group.first();

        // 2a. Check primitive / non-blocking collective ordering mismatch across ranks.
        QSet<QString> primitives;
        bool anyNonBlocking = false;
        for (const MpiCollectiveCallRecord& c : group) {
            primitives.insert(c.primitive);
            if (c.isNonBlocking || c.primitive.startsWith(QStringLiteral("MPI_I"))) {
                anyNonBlocking = true;
            }
        }
        if (primitives.size() > 1) {
            QStringList desc;
            for (const MpiCollectiveCallRecord& c : group) {
                desc.append(QStringLiteral("R%1=%2").arg(c.rank).arg(c.primitive));
            }
            MpiCollectiveSemanticFinding f;
            f.kind = MpiCollectiveIssueKind::NonBlockingOrderMismatch;
            f.isError = true;
            f.communicator = key.communicator;
            f.primitive = base.primitive;
            f.seqOrder = key.seqOrder;
            f.involvedRanks = allRanks;
            f.summary = anyNonBlocking
                            ? QStringLiteral("Non-blocking collective order mismatch at seq #%1 on %2")
                                  .arg(key.seqOrder)
                                  .arg(key.communicator)
                            : QStringLiteral("Collective primitive mismatch at seq #%1 on %2")
                                  .arg(key.seqOrder)
                                  .arg(key.communicator);
            f.detail = QStringLiteral("Ranks invoked mismatched collectives in order slot #%1 on %2: %3.")
                           .arg(key.seqOrder)
                           .arg(key.communicator, desc.join(QStringLiteral(", ")));
            report.findings.append(f);
            continue;
        }

        // 2b. Check MPI_Op agreement across ranks.
        QSet<QString> ops;
        for (const MpiCollectiveCallRecord& c : group) {
            if (!c.opName.isEmpty()) ops.insert(c.opName);
        }
        if (ops.size() > 1) {
            QStringList desc;
            for (const MpiCollectiveCallRecord& c : group) {
                desc.append(QStringLiteral("R%1=%2").arg(c.rank).arg(c.opName.isEmpty() ? QStringLiteral("none") : c.opName));
            }
            MpiCollectiveSemanticFinding f;
            f.kind = MpiCollectiveIssueKind::OpMismatch;
            f.isError = true;
            f.communicator = key.communicator;
            f.primitive = base.primitive;
            f.seqOrder = key.seqOrder;
            f.involvedRanks = allRanks;
            f.summary = QStringLiteral("MPI_Op mismatch in %1 on %2").arg(base.primitive, key.communicator);
            f.detail = QStringLiteral("Ranks disagree on reduction operator for %1 (#%2): %3.")
                           .arg(base.primitive)
                           .arg(key.seqOrder)
                           .arg(desc.join(QStringLiteral(", ")));
            report.findings.append(f);
        }

        // 2c. Check root rank agreement across ranks for rooted collectives.
        QSet<int> roots;
        for (const MpiCollectiveCallRecord& c : group) {
            if (c.root >= 0) roots.insert(c.root);
        }
        if (roots.size() > 1) {
            QStringList desc;
            for (const MpiCollectiveCallRecord& c : group) {
                desc.append(QStringLiteral("R%1->root %2").arg(c.rank).arg(c.root));
            }
            MpiCollectiveSemanticFinding f;
            f.kind = MpiCollectiveIssueKind::RootMismatch;
            f.isError = true;
            f.communicator = key.communicator;
            f.primitive = base.primitive;
            f.seqOrder = key.seqOrder;
            f.involvedRanks = allRanks;
            f.summary = QStringLiteral("Root rank mismatch in %1 on %2").arg(base.primitive, key.communicator);
            f.detail = QStringLiteral("Ranks passed conflicting root arguments to %1 (#%2): %3.")
                           .arg(base.primitive)
                           .arg(key.seqOrder)
                           .arg(desc.join(QStringLiteral(", ")));
            report.findings.append(f);
        }

        // 2d. Check datatype signature & total scalar element count agreement.
        const MpiFlattenedSignature baseFlat =
            MpiDatatypeRegistry::flattenSignature(base.datatypeSignature, (std::max)(1, base.elementCount));
        bool reportedDtype = false;
        bool reportedCount = false;
        for (int i = 1; i < group.size(); ++i) {
            const MpiCollectiveCallRecord& cur = group.at(i);
            if (base.datatypeSignature.isEmpty() || cur.datatypeSignature.isEmpty()) continue;

            QString reason;
            if (!MpiDatatypeRegistry::signaturesCompatible(base.datatypeSignature,
                                                           (std::max)(1, base.elementCount),
                                                           cur.datatypeSignature,
                                                           (std::max)(1, cur.elementCount),
                                                           /*exactCount=*/true,
                                                           &reason)) {
                const MpiFlattenedSignature curFlat =
                    MpiDatatypeRegistry::flattenSignature(cur.datatypeSignature, (std::max)(1, cur.elementCount));
                bool scalarTypesDiffer = false;
                if (baseFlat.valid && curFlat.valid) {
                    const int n = static_cast<int>((std::min)(baseFlat.prefix.size(), curFlat.prefix.size()));
                    for (int k = 0; k < n; ++k) {
                        if (baseFlat.prefix.at(k) != curFlat.prefix.at(k)) {
                            scalarTypesDiffer = true;
                            break;
                        }
                    }
                } else {
                    scalarTypesDiffer = (base.datatypeSignature != cur.datatypeSignature);
                }

                if (scalarTypesDiffer && !reportedDtype) {
                    reportedDtype = true;
                    MpiCollectiveSemanticFinding f;
                    f.kind = MpiCollectiveIssueKind::DatatypeMismatch;
                    f.isError = true;
                    f.communicator = key.communicator;
                    f.primitive = base.primitive;
                    f.seqOrder = key.seqOrder;
                    f.involvedRanks = {base.rank, cur.rank};
                    f.summary = QStringLiteral("Datatype mismatch in %1 (%2 vs %3)")
                                    .arg(base.primitive, base.datatypeSignature, cur.datatypeSignature);
                    f.detail = QStringLiteral("Rank %1 (%2 x %3) vs Rank %4 (%5 x %6) in %7 on %8: %9")
                                   .arg(base.rank)
                                   .arg(base.datatypeSignature)
                                   .arg(base.elementCount)
                                   .arg(cur.rank)
                                   .arg(cur.datatypeSignature)
                                   .arg(cur.elementCount)
                                   .arg(base.primitive, key.communicator, reason);
                    report.findings.append(f);
                } else if (!scalarTypesDiffer && !reportedCount) {
                    reportedCount = true;
                    MpiCollectiveSemanticFinding f;
                    f.kind = MpiCollectiveIssueKind::CountMismatch;
                    f.isError = true;
                    f.communicator = key.communicator;
                    f.primitive = base.primitive;
                    f.seqOrder = key.seqOrder;
                    f.involvedRanks = {base.rank, cur.rank};
                    f.summary = QStringLiteral("Element count mismatch in %1 (R%2=%3 vs R%4=%5)")
                                    .arg(base.primitive)
                                    .arg(base.rank)
                                    .arg(base.elementCount)
                                    .arg(cur.rank)
                                    .arg(cur.elementCount);
                    f.detail = QStringLiteral("Rank %1 passed count %2 (%3) while Rank %4 passed count %5 (%6) in %7 on %8.")
                                   .arg(base.rank)
                                   .arg(base.elementCount)
                                   .arg(base.datatypeSignature)
                                   .arg(cur.rank)
                                   .arg(cur.elementCount)
                                   .arg(cur.datatypeSignature, base.primitive, key.communicator);
                    report.findings.append(f);
                }
            }
        }

        // 2e. Arrival skew / "Late Rank" detection using CLOCK_MONOTONIC timestamps.
        uint64_t minNs = UINT64_MAX;
        uint64_t maxNs = 0;
        const MpiCollectiveCallRecord* latest = nullptr;
        int timedRanks = 0;
        for (const MpiCollectiveCallRecord& c : group) {
            if (c.enterNs == 0) continue;
            ++timedRanks;
            if (c.enterNs < minNs) minNs = c.enterNs;
            if (c.enterNs >= maxNs) {
                maxNs = c.enterNs;
                latest = &c;
            }
        }
        if (timedRanks >= 2 && latest != nullptr && maxNs > minNs) {
            const double skewMs = static_cast<double>(maxNs - minNs) / 1e6;
            if (skewMs >= skewThresholdMs) {
                MpiCollectiveSemanticFinding f;
                f.kind = MpiCollectiveIssueKind::ArrivalSkew;
                f.isError = false;
                f.communicator = key.communicator;
                f.primitive = base.primitive;
                f.seqOrder = key.seqOrder;
                f.involvedRanks = {latest->rank};
                f.summary = QStringLiteral("Late Rank %1 (+%2 ms skew) in %3")
                                .arg(latest->rank)
                                .arg(skewMs, 0, 'f', 1)
                                .arg(base.primitive);
                f.detail = QStringLiteral("Rank %1 entered %2 on %3 %4 ms after the earliest arriving rank.")
                               .arg(latest->rank)
                               .arg(base.primitive, key.communicator)
                               .arg(skewMs, 0, 'f', 1);
                report.findings.append(f);

                if (!report.lateRank.has_value() || skewMs > report.lateRank->skewMs) {
                    MpiLateRankInfo info;
                    info.rank = latest->rank;
                    info.communicator = key.communicator;
                    info.primitive = base.primitive;
                    info.skewMs = skewMs;
                    info.callsiteFile = latest->callsiteFile;
                    info.callsiteLine = latest->callsiteLine;
                    info.callsiteFunction = latest->callsiteFunction;
                    report.lateRank = info;
                }
            }
        }
    }

    return report;
}

} // namespace gridlock::core::mpi
