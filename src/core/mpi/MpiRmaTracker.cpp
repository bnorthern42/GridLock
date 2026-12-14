/// @file MpiRmaTracker.cpp
/// @brief Implementation of MPI-3/4 One-Sided RMA epoch tracking and persistent/partitioned request auditing.

#include "core/mpi/MpiRmaTracker.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace gridlock::core::mpi {

namespace {

bool isValidRank(int rank) noexcept {
    return rank >= 0 && rank < kMaxRmaSingleHostRanks;
}

QString boundedUtf8(const char* buf, size_t maxLen) {
    if (!buf || maxLen == 0) return {};
    return QString::fromUtf8(buf, static_cast<qsizetype>(::strnlen(buf, maxLen)));
}

bool rangesOverlap(uint64_t aStart, uint64_t aBytes, uint64_t bStart, uint64_t bBytes) noexcept {
    if (aBytes == 0 || bBytes == 0) return false;
    const uint64_t aEnd = (UINT64_MAX - aStart < aBytes) ? UINT64_MAX : (aStart + aBytes);
    const uint64_t bEnd = (UINT64_MAX - bStart < bBytes) ? UINT64_MAX : (bStart + bBytes);
    return aStart < bEnd && bStart < aEnd;
}

MpiWinCreateKind mapWinCreateKind(uint32_t raw) noexcept {
    switch (raw) {
        case GRIDLOCK_PMPI_WIN_ALLOCATE: return MpiWinCreateKind::Allocate;
        case GRIDLOCK_PMPI_WIN_ALLOCATE_SHARED: return MpiWinCreateKind::AllocateShared;
        default: return MpiWinCreateKind::Create;
    }
}

MpiRmaEpochKind mapEpochKind(uint32_t raw) noexcept {
    switch (raw) {
        case GRIDLOCK_PMPI_RMA_EPOCH_FENCE: return MpiRmaEpochKind::Fence;
        case GRIDLOCK_PMPI_RMA_EPOCH_PSCW_ACCESS: return MpiRmaEpochKind::PscwAccess;
        case GRIDLOCK_PMPI_RMA_EPOCH_PSCW_EXPOSURE: return MpiRmaEpochKind::PscwExposure;
        case GRIDLOCK_PMPI_RMA_EPOCH_LOCK: return MpiRmaEpochKind::Lock;
        case GRIDLOCK_PMPI_RMA_EPOCH_LOCK_ALL: return MpiRmaEpochKind::LockAll;
        default: return MpiRmaEpochKind::None;
    }
}

MpiRmaOpKind mapOpKind(uint32_t raw) noexcept {
    switch (raw) {
        case GRIDLOCK_PMPI_RMA_OP_GET: return MpiRmaOpKind::Get;
        case GRIDLOCK_PMPI_RMA_OP_ACCUMULATE: return MpiRmaOpKind::Accumulate;
        case GRIDLOCK_PMPI_RMA_OP_COMPARE_AND_SWAP: return MpiRmaOpKind::CompareAndSwap;
        default: return MpiRmaOpKind::Put;
    }
}

MpiPersistentKind mapPersistKind(uint32_t raw) noexcept {
    switch (raw) {
        case GRIDLOCK_PMPI_PERSIST_RECV: return MpiPersistentKind::Recv;
        case GRIDLOCK_PMPI_PERSIST_PSEND: return MpiPersistentKind::PartitionedSend;
        case GRIDLOCK_PMPI_PERSIST_PRECV: return MpiPersistentKind::PartitionedRecv;
        default: return MpiPersistentKind::Send;
    }
}

MpiPersistentState mapPersistState(uint32_t raw) noexcept {
    switch (raw) {
        case GRIDLOCK_PMPI_PERSIST_STATE_ACTIVE: return MpiPersistentState::Active;
        case GRIDLOCK_PMPI_PERSIST_STATE_FREED: return MpiPersistentState::Freed;
        default: return MpiPersistentState::Inactive;
    }
}

}  // namespace

void MpiRmaTracker::clear() {
    m_ranks.clear();
}

void MpiRmaTracker::ingestRankShm(int rank, const gridlock_pmpi_rank_shm_t& shm) {
    if (!isValidRank(rank)) return;
    RankState st;
    st.finalized = (shm.in_finalize != 0u);

    const uint32_t wlim = (std::min)(shm.win_count, static_cast<uint32_t>(GRIDLOCK_PMPI_MAX_WINDOWS));
    st.windows.reserve(static_cast<qsizetype>(wlim));
    for (uint32_t i = 0u; i < wlim; ++i) {
        const auto& src = shm.windows[i];
        if (src.active == 0u) continue;
        MpiRmaWindowInfo w;
        w.rank = rank;
        w.winHandle = src.win_handle;
        w.baseAddr = src.base_addr;
        w.sizeBytes = src.size_bytes;
        w.dispUnit = src.disp_unit > 0 ? src.disp_unit : 1;
        w.createKind = mapWinCreateKind(src.create_kind);
        w.epochKind = mapEpochKind(src.epoch_kind);
        w.epochSeq = src.epoch_seq;
        w.lockTargetRank = src.lock_target_rank;
        w.unflushedCount = src.unflushed_count;
        w.live = (src.active == 1u);
        w.inAccessEpoch = (src.flags & GRIDLOCK_PMPI_WIN_FLAG_ACCESS_EPOCH) != 0u;
        w.inExposureEpoch = (src.flags & GRIDLOCK_PMPI_WIN_FLAG_EXPOSURE_EPOCH) != 0u;
        w.lockExclusive = (src.flags & GRIDLOCK_PMPI_WIN_FLAG_LOCK_EXCLUSIVE) != 0u;
        w.freedInActiveEpoch = (src.flags & GRIDLOCK_PMPI_WIN_FLAG_FREED_IN_EPOCH) != 0u;
        w.leakedAtFinalize = (src.flags & GRIDLOCK_PMPI_WIN_FLAG_LEAKED_AT_FINALIZE) != 0u;
        w.communicator = boundedUtf8(src.comm_utf8, sizeof(src.comm_utf8));
        if (w.communicator.isEmpty()) w.communicator = QStringLiteral("MPI_COMM_WORLD");
        w.label = boundedUtf8(src.label_utf8, sizeof(src.label_utf8));
        if (w.label.isEmpty()) {
            w.label = QStringLiteral("win@0x%1").arg(w.winHandle, 0, 16);
        }
        st.windows.push_back(std::move(w));
    }

    const uint32_t olim = (std::min)(shm.rma_op_count, static_cast<uint32_t>(GRIDLOCK_PMPI_MAX_RMA_OPS));
    st.rmaOps.reserve(static_cast<qsizetype>(olim));
    for (uint32_t i = 0u; i < olim; ++i) {
        const auto& src = shm.rma_ops[i];
        if (src.active == 0u) continue;
        MpiRmaOpRecord op;
        op.originRank = rank;
        op.targetRank = src.target_rank;
        op.winHandle = src.win_handle;
        op.targetDispBytes = src.target_disp_bytes;
        op.bytes = src.bytes;
        op.timestampNs = src.timestamp_ns;
        op.callerPc = src.caller_pc;
        op.opKind = mapOpKind(src.op_kind);
        op.epochKind = mapEpochKind(src.epoch_kind);
        op.epochSeq = src.epoch_seq;
        op.outOfEpoch = (src.flags & GRIDLOCK_PMPI_RMA_OP_FLAG_OUT_OF_EPOCH) != 0u;
        op.flushed = (src.flags & GRIDLOCK_PMPI_RMA_OP_FLAG_FLUSHED) != 0u;
        op.winLabel = boundedUtf8(src.win_label_utf8, sizeof(src.win_label_utf8));
        op.funcName = boundedUtf8(src.func_utf8, sizeof(src.func_utf8));
        st.rmaOps.push_back(std::move(op));
    }

    const uint32_t plim =
        (std::min)(shm.persist_req_count, static_cast<uint32_t>(GRIDLOCK_PMPI_MAX_PERSIST_REQ));
    st.persistentReqs.reserve(static_cast<qsizetype>(plim));
    for (uint32_t i = 0u; i < plim; ++i) {
        const auto& src = shm.persist_reqs[i];
        if (src.state == GRIDLOCK_PMPI_PERSIST_STATE_EMPTY) continue;
        MpiPersistentRequestInfo req;
        req.rank = rank;
        req.peer = src.peer;
        req.tag = src.tag;
        req.partitions = src.partitions;
        req.preadyCount = src.pready_count;
        req.parrivedCount = src.parrived_count;
        req.startCount = src.start_count;
        req.requestPtr = src.request_ptr;
        req.bytes = src.bytes;
        req.preadyMask = src.pready_mask;
        req.kind = mapPersistKind(src.kind);
        req.state = mapPersistState(src.state);
        req.doubleStartDetected = (src.flags & GRIDLOCK_PMPI_PERSIST_FLAG_DOUBLE_START) != 0u;
        req.unfreedAtFinalize = (src.flags & GRIDLOCK_PMPI_PERSIST_FLAG_UNFREED_FINALIZE) != 0u;
        req.freedWhileActive = (src.flags & GRIDLOCK_PMPI_PERSIST_FLAG_FREED_ACTIVE) != 0u;
        req.preadyOutOfRange = (src.flags & GRIDLOCK_PMPI_PERSIST_FLAG_PREADY_RANGE) != 0u;
        req.preadyDuplicate = (src.flags & GRIDLOCK_PMPI_PERSIST_FLAG_PREADY_DUP) != 0u;
        req.communicator = boundedUtf8(src.comm_utf8, sizeof(src.comm_utf8));
        if (req.communicator.isEmpty()) req.communicator = QStringLiteral("MPI_COMM_WORLD");
        req.funcName = boundedUtf8(src.func_utf8, sizeof(src.func_utf8));
        st.persistentReqs.push_back(std::move(req));
    }

    m_ranks.insert(rank, std::move(st));
}

MpiRmaWindowInfo* MpiRmaTracker::findWindow(RankState& st, uint64_t winHandle) {
    for (auto& w : st.windows) {
        if (w.live && w.winHandle == winHandle) return &w;
    }
    return nullptr;
}

MpiPersistentRequestInfo* MpiRmaTracker::findPersistent(RankState& st, uint64_t requestPtr) {
    for (auto& r : st.persistentReqs) {
        if (r.state != MpiPersistentState::Freed && r.requestPtr == requestPtr) return &r;
    }
    return nullptr;
}

void MpiRmaTracker::markOpsFlushed(RankState& st, uint64_t winHandle, int targetRank) {
    for (auto& op : st.rmaOps) {
        if (op.winHandle != winHandle) continue;
        if (targetRank >= 0 && op.targetRank != targetRank) continue;
        op.flushed = true;
    }
}

void MpiRmaTracker::recordWindowCreate(int rank,
                                       uint64_t winHandle,
                                       MpiWinCreateKind createKind,
                                       uint64_t sizeBytes,
                                       int dispUnit,
                                       const QString& communicator,
                                       const QString& label) {
    if (!isValidRank(rank) || winHandle == 0) return;
    auto& st = m_ranks[rank];
    MpiRmaWindowInfo w;
    w.rank = rank;
    w.winHandle = winHandle;
    w.sizeBytes = sizeBytes;
    w.dispUnit = (std::max)(1, dispUnit);
    w.createKind = createKind;
    w.communicator = communicator.isEmpty() ? QStringLiteral("MPI_COMM_WORLD") : communicator;
    w.label = label.isEmpty()
                  ? QStringLiteral("win#%1(%2)").arg(st.windows.size() + 1).arg(w.communicator)
                  : label;
    if (MpiRmaWindowInfo* existing = findWindow(st, winHandle)) {
        *existing = std::move(w);
    } else {
        st.windows.push_back(std::move(w));
    }
}

void MpiRmaTracker::recordWindowEpoch(int rank,
                                      uint64_t winHandle,
                                      MpiRmaEpochKind epochKind,
                                      bool openEpoch,
                                      int lockTargetRank,
                                      bool lockExclusive) {
    if (!isValidRank(rank) || winHandle == 0) return;
    auto& st = m_ranks[rank];
    MpiRmaWindowInfo* w = findWindow(st, winHandle);
    if (!w) return;

    if (epochKind == MpiRmaEpochKind::Fence) {
        markOpsFlushed(st, winHandle, -1);
        w->unflushedCount = 0;
        w->lockTargetRank = -1;
        if (openEpoch) {
            w->epochKind = MpiRmaEpochKind::Fence;
            w->epochSeq += 1u;
            w->inAccessEpoch = true;
            w->inExposureEpoch = true;
        } else {
            w->epochKind = MpiRmaEpochKind::None;
            w->inAccessEpoch = false;
            w->inExposureEpoch = false;
        }
        return;
    }

    if (epochKind == MpiRmaEpochKind::PscwAccess) {
        if (openEpoch) {
            w->epochKind = MpiRmaEpochKind::PscwAccess;
            w->epochSeq += 1u;
            w->inAccessEpoch = true;
        } else {
            markOpsFlushed(st, winHandle, -1);
            w->inAccessEpoch = false;
            if (!w->inExposureEpoch) w->epochKind = MpiRmaEpochKind::None;
        }
        return;
    }

    if (epochKind == MpiRmaEpochKind::PscwExposure) {
        if (openEpoch) {
            w->epochKind = MpiRmaEpochKind::PscwExposure;
            w->epochSeq += 1u;
            w->inExposureEpoch = true;
        } else {
            w->inExposureEpoch = false;
            if (!w->inAccessEpoch) w->epochKind = MpiRmaEpochKind::None;
        }
        return;
    }

    if (epochKind == MpiRmaEpochKind::Lock || epochKind == MpiRmaEpochKind::LockAll) {
        if (openEpoch) {
            w->epochKind = epochKind;
            w->epochSeq += 1u;
            w->inAccessEpoch = true;
            w->lockTargetRank = (epochKind == MpiRmaEpochKind::Lock) ? lockTargetRank : -1;
            w->lockExclusive = (epochKind == MpiRmaEpochKind::Lock) && lockExclusive;
        } else {
            markOpsFlushed(st, winHandle, (epochKind == MpiRmaEpochKind::Lock) ? lockTargetRank : -1);
            w->unflushedCount = 0;
            w->inAccessEpoch = false;
            w->lockExclusive = false;
            w->lockTargetRank = -1;
            w->epochKind = MpiRmaEpochKind::None;
        }
    }
}

void MpiRmaTracker::recordWindowFlush(int rank, uint64_t winHandle, int targetRank) {
    if (!isValidRank(rank) || winHandle == 0) return;
    auto& st = m_ranks[rank];
    MpiRmaWindowInfo* w = findWindow(st, winHandle);
    if (!w) return;
    markOpsFlushed(st, winHandle, targetRank);
    w->unflushedCount = 0;
}

void MpiRmaTracker::recordWindowFree(int rank, uint64_t winHandle) {
    if (!isValidRank(rank) || winHandle == 0) return;
    auto& st = m_ranks[rank];
    MpiRmaWindowInfo* w = findWindow(st, winHandle);
    if (!w) return;
    if (w->inAccessEpoch || w->inExposureEpoch || w->unflushedCount > 0) {
        w->freedInActiveEpoch = true;
    }
    w->live = false;
}

void MpiRmaTracker::recordRmaOp(int originRank,
                                uint64_t winHandle,
                                MpiRmaOpKind opKind,
                                int targetRank,
                                uint64_t targetDispBytes,
                                uint64_t bytes,
                                const QString& funcName) {
    if (!isValidRank(originRank) || winHandle == 0) return;
    auto& st = m_ranks[originRank];
    MpiRmaWindowInfo* w = findWindow(st, winHandle);

    MpiRmaOpRecord op;
    op.originRank = originRank;
    op.targetRank = targetRank;
    op.winHandle = winHandle;
    op.targetDispBytes = targetDispBytes;
    op.bytes = bytes;
    op.opKind = opKind;
    op.funcName = funcName;

    if (w) {
        op.epochKind = w->epochKind;
        op.epochSeq = w->epochSeq;
        op.winLabel = w->label;
        const bool lockTargetOk =
            (w->epochKind != MpiRmaEpochKind::Lock) || (w->lockTargetRank == targetRank);
        if (!w->inAccessEpoch || !lockTargetOk) {
            op.outOfEpoch = true;
        } else if (w->epochKind == MpiRmaEpochKind::Lock ||
                   w->epochKind == MpiRmaEpochKind::LockAll) {
            w->unflushedCount += 1;
        }
    } else {
        op.outOfEpoch = true;
        op.winLabel = QStringLiteral("win@0x%1").arg(winHandle, 0, 16);
    }

    st.rmaOps.push_back(std::move(op));
}

void MpiRmaTracker::recordPersistentInit(int rank,
                                         uint64_t requestPtr,
                                         MpiPersistentKind kind,
                                         int peer,
                                         int tag,
                                         uint64_t bytes,
                                         int partitions,
                                         const QString& communicator,
                                         const QString& funcName) {
    if (!isValidRank(rank) || requestPtr == 0) return;
    auto& st = m_ranks[rank];
    MpiPersistentRequestInfo req;
    req.rank = rank;
    req.peer = peer;
    req.tag = tag;
    req.partitions = (std::max)(0, partitions);
    req.requestPtr = requestPtr;
    req.bytes = bytes;
    req.kind = kind;
    req.state = MpiPersistentState::Inactive;
    req.communicator = communicator.isEmpty() ? QStringLiteral("MPI_COMM_WORLD") : communicator;
    req.funcName = funcName;
    st.persistentReqs.push_back(std::move(req));
}

void MpiRmaTracker::recordPersistentStart(int rank, uint64_t requestPtr) {
    if (!isValidRank(rank) || requestPtr == 0) return;
    auto& st = m_ranks[rank];
    MpiPersistentRequestInfo* req = findPersistent(st, requestPtr);
    if (!req) return;
    if (req->state == MpiPersistentState::Active) {
        req->doubleStartDetected = true;
    } else {
        req->state = MpiPersistentState::Active;
        req->preadyMask = 0;
        req->preadyCount = 0;
        req->parrivedCount = 0;
    }
    req->startCount += 1u;
}

void MpiRmaTracker::recordPersistentComplete(int rank, uint64_t requestPtr) {
    if (!isValidRank(rank) || requestPtr == 0) return;
    auto& st = m_ranks[rank];
    MpiPersistentRequestInfo* req = findPersistent(st, requestPtr);
    if (req && req->state == MpiPersistentState::Active) {
        req->state = MpiPersistentState::Inactive;
        req->preadyMask = 0;
    }
}

void MpiRmaTracker::recordPersistentFree(int rank, uint64_t requestPtr) {
    if (!isValidRank(rank) || requestPtr == 0) return;
    auto& st = m_ranks[rank];
    MpiPersistentRequestInfo* req = findPersistent(st, requestPtr);
    if (!req) return;
    if (req->state == MpiPersistentState::Active) {
        req->freedWhileActive = true;
    }
    req->state = MpiPersistentState::Freed;
}

void MpiRmaTracker::recordPartitionReady(int rank, uint64_t requestPtr, int partition) {
    if (!isValidRank(rank) || requestPtr == 0) return;
    auto& st = m_ranks[rank];
    MpiPersistentRequestInfo* req = findPersistent(st, requestPtr);
    if (!req) return;
    if (partition < 0 || partition >= req->partitions) {
        req->preadyOutOfRange = true;
        return;
    }
    if (partition < 64) {
        const uint64_t bit = 1ull << static_cast<unsigned>(partition);
        if ((req->preadyMask & bit) != 0u) {
            req->preadyDuplicate = true;
        }
        req->preadyMask |= bit;
    }
    req->preadyCount += 1;
}

void MpiRmaTracker::recordPartitionArrived(int rank, uint64_t requestPtr, int /*partition*/, bool arrived) {
    if (!isValidRank(rank) || requestPtr == 0 || !arrived) return;
    auto& st = m_ranks[rank];
    MpiPersistentRequestInfo* req = findPersistent(st, requestPtr);
    if (req) req->parrivedCount += 1;
}

void MpiRmaTracker::recordRankFinalize(int rank) {
    if (!isValidRank(rank)) return;
    auto& st = m_ranks[rank];
    st.finalized = true;
    for (auto& w : st.windows) {
        if (w.live) w.leakedAtFinalize = true;
    }
    for (auto& r : st.persistentReqs) {
        if (r.state != MpiPersistentState::Freed) r.unfreedAtFinalize = true;
    }
}

MpiRmaAuditReport MpiRmaTracker::buildReport() const {
    MpiRmaAuditReport report;

    QVector<int> sortedRanks = m_ranks.keys();
    std::sort(sortedRanks.begin(), sortedRanks.end());

    for (const int rank : std::as_const(sortedRanks)) {
        const RankState& st = m_ranks.value(rank);
        for (const auto& w : st.windows) {
            report.windows.push_back(w);
            if (w.unflushedCount > 0 &&
                (w.epochKind == MpiRmaEpochKind::Lock || w.epochKind == MpiRmaEpochKind::LockAll)) {
                report.findings.push_back({
                    MpiRmaAuditKind::MissingWinFlush,
                    true,
                    rank,
                    {rank},
                    w.label,
                    QStringLiteral("Rank %1 has %2 unflushed passive-target RMA op(s) on %3 (%4) — missing MPI_Win_flush/flush_all")
                        .arg(rank)
                        .arg(w.unflushedCount)
                        .arg(w.label, epochKindLabel(w.epochKind)),
                });
            }
            if (w.freedInActiveEpoch) {
                report.findings.push_back({
                    MpiRmaAuditKind::WindowFreedInActiveEpoch,
                    true,
                    rank,
                    {rank},
                    w.label,
                    QStringLiteral("Rank %1 called MPI_Win_free on %2 while an RMA epoch or unflushed ops were still active")
                        .arg(rank)
                        .arg(w.label),
                });
            }
            if (w.leakedAtFinalize) {
                report.findings.push_back({
                    MpiRmaAuditKind::LeakedWindowAtFinalize,
                    true,
                    rank,
                    {rank},
                    w.label,
                    QStringLiteral("Rank %1 entered MPI_Finalize with unfreed window %2 (%3 bytes)")
                        .arg(rank)
                        .arg(w.label)
                        .arg(w.sizeBytes),
                });
            }
        }

        for (const auto& op : st.rmaOps) {
            report.rmaOps.push_back(op);
            if (op.outOfEpoch) {
                report.findings.push_back({
                    MpiRmaAuditKind::OutOfEpochRma,
                    true,
                    op.originRank,
                    {op.originRank, op.targetRank},
                    op.winLabel,
                    QStringLiteral("Rank %1 issued %2 to target Rank %3 on %4 outside an active RMA access epoch")
                        .arg(op.originRank)
                        .arg(opKindLabel(op.opKind))
                        .arg(op.targetRank)
                        .arg(op.winLabel),
                });
            }
        }

        for (const auto& req : st.persistentReqs) {
            report.persistentRequests.push_back(req);
            const QString reqTag = QStringLiteral("0x%1 (%2)")
                                       .arg(req.requestPtr, 0, 16)
                                       .arg(persistentKindLabel(req.kind));
            if (req.doubleStartDetected) {
                report.findings.push_back({
                    MpiRmaAuditKind::PersistentDoubleStart,
                    true,
                    rank,
                    {rank},
                    reqTag,
                    QStringLiteral("Rank %1 double-started active persistent request %2 (MPI_Start/Startall before completion)")
                        .arg(rank)
                        .arg(reqTag),
                });
            }
            if (req.freedWhileActive) {
                report.findings.push_back({
                    MpiRmaAuditKind::FreedActivePersistentRequest,
                    true,
                    rank,
                    {rank},
                    reqTag,
                    QStringLiteral("Rank %1 called MPI_Request_free on active persistent request %2 before completion")
                        .arg(rank)
                        .arg(reqTag),
                });
            }
            if (req.unfreedAtFinalize) {
                report.findings.push_back({
                    MpiRmaAuditKind::UnfreedPersistentRequest,
                    true,
                    rank,
                    {rank},
                    reqTag,
                    QStringLiteral("Rank %1 reached MPI_Finalize with unfreed %2 handle 0x%3")
                        .arg(rank)
                        .arg(persistentKindLabel(req.kind))
                        .arg(req.requestPtr, 0, 16),
                });
            }
            if (req.preadyOutOfRange || req.preadyDuplicate) {
                report.findings.push_back({
                    MpiRmaAuditKind::PartitionedInvalidReady,
                    true,
                    rank,
                    {rank},
                    reqTag,
                    QStringLiteral("Rank %1 issued invalid MPI_Pready on %2 (%3)")
                        .arg(rank)
                        .arg(reqTag)
                        .arg(req.preadyOutOfRange ? QStringLiteral("partition out of range")
                                                  : QStringLiteral("duplicate partition ready")),
                });
            }
        }
    }

    // Cross-rank conflicting concurrent MPI_Put detection:
    // Two unflushed RMA operations targeting the same (targetRank, winLabel) with overlapping
    // byte ranges where at least one is MPI_Put and origins differ (same epoch or concurrent passive lock).
    const qsizetype opCount = report.rmaOps.size();
    for (qsizetype i = 0; i < opCount; ++i) {
        const auto& a = report.rmaOps[i];
        if (a.flushed || a.outOfEpoch) continue;
        for (qsizetype j = i + 1; j < opCount; ++j) {
            const auto& b = report.rmaOps[j];
            if (b.flushed || b.outOfEpoch) continue;
            if (a.targetRank != b.targetRank) continue;
            if (a.originRank == b.originRank) continue;
            if (a.opKind != MpiRmaOpKind::Put && b.opKind != MpiRmaOpKind::Put) continue;
            if (!a.winLabel.isEmpty() && !b.winLabel.isEmpty() && a.winLabel != b.winLabel) continue;
            if (a.epochKind == MpiRmaEpochKind::Fence && b.epochKind == MpiRmaEpochKind::Fence &&
                a.epochSeq != b.epochSeq) {
                continue;
            }
            if (!rangesOverlap(a.targetDispBytes, a.bytes, b.targetDispBytes, b.bytes)) continue;

            const uint64_t overlapStart = (std::max)(a.targetDispBytes, b.targetDispBytes);
            const uint64_t aEnd = a.targetDispBytes + a.bytes;
            const uint64_t bEnd = b.targetDispBytes + b.bytes;
            const uint64_t overlapEnd = (std::min)(aEnd, bEnd);
            report.findings.push_back({
                MpiRmaAuditKind::ConflictingConcurrentPut,
                true,
                a.originRank,
                {a.originRank, b.originRank, a.targetRank},
                a.winLabel,
                QStringLiteral("Conflicting concurrent RMA %1 (Rank %2) and %3 (Rank %4) on target Rank %5 [%6..%7) in %8")
                    .arg(opKindLabel(a.opKind))
                    .arg(a.originRank)
                    .arg(opKindLabel(b.opKind))
                    .arg(b.originRank)
                    .arg(a.targetRank)
                    .arg(overlapStart)
                    .arg(overlapEnd)
                    .arg(a.winLabel),
            });
        }
    }

    return report;
}

QString MpiRmaTracker::createKindLabel(MpiWinCreateKind kind) {
    switch (kind) {
        case MpiWinCreateKind::Create: return QStringLiteral("Win_create");
        case MpiWinCreateKind::Allocate: return QStringLiteral("Win_allocate");
        case MpiWinCreateKind::AllocateShared: return QStringLiteral("Win_allocate_shared");
    }
    return QStringLiteral("Win");
}

QString MpiRmaTracker::epochKindLabel(MpiRmaEpochKind kind) {
    switch (kind) {
        case MpiRmaEpochKind::None: return QStringLiteral("None");
        case MpiRmaEpochKind::Fence: return QStringLiteral("Fence");
        case MpiRmaEpochKind::PscwAccess: return QStringLiteral("PSCW Access");
        case MpiRmaEpochKind::PscwExposure: return QStringLiteral("PSCW Exposure");
        case MpiRmaEpochKind::Lock: return QStringLiteral("Lock");
        case MpiRmaEpochKind::LockAll: return QStringLiteral("Lock_all");
    }
    return QStringLiteral("None");
}

QString MpiRmaTracker::opKindLabel(MpiRmaOpKind kind) {
    switch (kind) {
        case MpiRmaOpKind::Put: return QStringLiteral("MPI_Put");
        case MpiRmaOpKind::Get: return QStringLiteral("MPI_Get");
        case MpiRmaOpKind::Accumulate: return QStringLiteral("MPI_Accumulate");
        case MpiRmaOpKind::CompareAndSwap: return QStringLiteral("MPI_Compare_and_swap");
    }
    return QStringLiteral("MPI_Put");
}

QString MpiRmaTracker::persistentKindLabel(MpiPersistentKind kind) {
    switch (kind) {
        case MpiPersistentKind::Send: return QStringLiteral("MPI_Send_init");
        case MpiPersistentKind::Recv: return QStringLiteral("MPI_Recv_init");
        case MpiPersistentKind::PartitionedSend: return QStringLiteral("MPI_Psend_init");
        case MpiPersistentKind::PartitionedRecv: return QStringLiteral("MPI_Precv_init");
    }
    return QStringLiteral("Persistent");
}

QString MpiRmaTracker::persistentStateLabel(MpiPersistentState state) {
    switch (state) {
        case MpiPersistentState::Inactive: return QStringLiteral("INACTIVE");
        case MpiPersistentState::Active: return QStringLiteral("ACTIVE");
        case MpiPersistentState::Freed: return QStringLiteral("FREED");
    }
    return QStringLiteral("INACTIVE");
}

QString MpiRmaTracker::auditKindLabel(MpiRmaAuditKind kind) {
    switch (kind) {
        case MpiRmaAuditKind::OutOfEpochRma: return QStringLiteral("Out-of-Epoch RMA");
        case MpiRmaAuditKind::MissingWinFlush: return QStringLiteral("Missing MPI_Win_flush");
        case MpiRmaAuditKind::ConflictingConcurrentPut: return QStringLiteral("Conflicting Concurrent Put");
        case MpiRmaAuditKind::WindowFreedInActiveEpoch: return QStringLiteral("Window Freed in Epoch");
        case MpiRmaAuditKind::LeakedWindowAtFinalize: return QStringLiteral("Leaked Window at Finalize");
        case MpiRmaAuditKind::PersistentDoubleStart: return QStringLiteral("Persistent Double-Start");
        case MpiRmaAuditKind::UnfreedPersistentRequest: return QStringLiteral("Unfreed Persistent Request");
        case MpiRmaAuditKind::FreedActivePersistentRequest: return QStringLiteral("Freed Active Request");
        case MpiRmaAuditKind::PartitionedInvalidReady: return QStringLiteral("Invalid MPI_Pready");
    }
    return QStringLiteral("RMA Audit");
}

}  // namespace gridlock::core::mpi
