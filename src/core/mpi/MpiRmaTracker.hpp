/// @file MpiRmaTracker.hpp
/// @brief MPI-3/4 One-Sided RMA window/epoch tracker and persistent/partitioned request auditor.
///
/// Tracks `MPI_Win_create`/`allocate`/`allocate_shared`/`free`, active/passive RMA epochs
/// (`Fence`, `PSCW`, `Lock`/`Lock_all`, `Flush*`), one-sided operations (`Put`/`Get`/`Accumulate`/
/// `Compare_and_swap`), classic persistent requests (`Send_init`/`Recv_init`/`Start`/`Startall`/
/// `Request_free`), and MPI-4 partitioned requests (`Psend_init`/`Precv_init`/`Pready`/`Parrived`)
/// across single-host ranks (`0..255`).

#pragma once

#include "core/hpc/pmpi/GridlockPmpiShm.h"
#include "core/mpi/MpiLimits.hpp"

#include <QHash>
#include <QString>
#include <QVector>

#include <cstdint>

namespace gridlock::core::mpi {

/// @brief Maximum single-host rank index (`0..255`) tracked by `MpiRmaTracker`.
inline constexpr int kMaxRmaSingleHostRanks = kMaxMpiRanks;

/// @brief Window allocation primitive category.
enum class MpiWinCreateKind {
    Create = 1,
    Allocate = 2,
    AllocateShared = 3,
};

/// @brief Active RMA synchronization epoch category.
enum class MpiRmaEpochKind {
    None = 0,
    Fence = 1,
    PscwAccess = 2,
    PscwExposure = 3,
    Lock = 4,
    LockAll = 5,
};

/// @brief One-sided RMA transfer primitive category.
enum class MpiRmaOpKind {
    Put = 1,
    Get = 2,
    Accumulate = 3,
    CompareAndSwap = 4,
};

/// @brief Persistent or MPI-4 partitioned request category.
enum class MpiPersistentKind {
    Send = 1,
    Recv = 2,
    PartitionedSend = 3,
    PartitionedRecv = 4,
};

/// @brief Lifecycle state of a tracked persistent or partitioned request.
enum class MpiPersistentState {
    Inactive = 1,
    Active = 2,
    Freed = 3,
};

/// @brief Semantic violation or resource leak detected by `MpiRmaTracker`.
enum class MpiRmaAuditKind {
    OutOfEpochRma = 0,
    MissingWinFlush = 1,
    ConflictingConcurrentPut = 2,
    WindowFreedInActiveEpoch = 3,
    LeakedWindowAtFinalize = 4,
    PersistentDoubleStart = 5,
    UnfreedPersistentRequest = 6,
    FreedActivePersistentRequest = 7,
    PartitionedInvalidReady = 8,
};

/// @brief Snapshot of one tracked MPI-3 RMA window on a rank.
struct MpiRmaWindowInfo {
    int rank = 0;
    uint64_t winHandle = 0;
    uint64_t baseAddr = 0;
    uint64_t sizeBytes = 0;
    int dispUnit = 1;
    MpiWinCreateKind createKind = MpiWinCreateKind::Create;
    MpiRmaEpochKind epochKind = MpiRmaEpochKind::None;
    uint32_t epochSeq = 0;
    int lockTargetRank = -1;
    int unflushedCount = 0;
    bool live = true;
    bool inAccessEpoch = false;
    bool inExposureEpoch = false;
    bool lockExclusive = false;
    bool freedInActiveEpoch = false;
    bool leakedAtFinalize = false;
    QString communicator;
    QString label;
};

/// @brief Snapshot of one intercepted MPI-3 RMA data transfer (`Put`/`Get`/`Accumulate`/`CAS`).
struct MpiRmaOpRecord {
    int originRank = 0;
    int targetRank = 0;
    uint64_t winHandle = 0;
    uint64_t targetDispBytes = 0;
    uint64_t bytes = 0;
    uint64_t timestampNs = 0;
    uint64_t callerPc = 0;
    MpiRmaOpKind opKind = MpiRmaOpKind::Put;
    MpiRmaEpochKind epochKind = MpiRmaEpochKind::None;
    uint32_t epochSeq = 0;
    bool outOfEpoch = false;
    bool flushed = false;
    QString winLabel;
    QString funcName;
};

/// @brief Snapshot of one tracked persistent or MPI-4 partitioned `MPI_Request`.
struct MpiPersistentRequestInfo {
    int rank = 0;
    int peer = -1;
    int tag = 0;
    int partitions = 0;
    int preadyCount = 0;
    int parrivedCount = 0;
    uint32_t startCount = 0;
    uint64_t requestPtr = 0;
    uint64_t bytes = 0;
    uint64_t preadyMask = 0;
    MpiPersistentKind kind = MpiPersistentKind::Send;
    MpiPersistentState state = MpiPersistentState::Inactive;
    bool doubleStartDetected = false;
    bool unfreedAtFinalize = false;
    bool freedWhileActive = false;
    bool preadyOutOfRange = false;
    bool preadyDuplicate = false;
    QString communicator;
    QString funcName;
};

/// @brief Single RMA or persistent/partitioned request audit finding.
struct MpiRmaAuditFinding {
    MpiRmaAuditKind kind = MpiRmaAuditKind::OutOfEpochRma;
    bool isError = true;
    int primaryRank = 0;
    QVector<int> involvedRanks;
    QString targetLabel;
    QString summary;
};

/// @brief Aggregated single-host RMA windows, persistent requests, and audit findings.
struct MpiRmaAuditReport {
    QVector<MpiRmaWindowInfo> windows;
    QVector<MpiRmaOpRecord> rmaOps;
    QVector<MpiPersistentRequestInfo> persistentRequests;
    QVector<MpiRmaAuditFinding> findings;

    int activeEpochCount() const noexcept {
        int count = 0;
        for (const auto& w : windows) {
            if (w.live && (w.inAccessEpoch || w.inExposureEpoch)) ++count;
        }
        return count;
    }

    int errorCount() const noexcept {
        int count = 0;
        for (const auto& f : findings) {
            if (f.isError) ++count;
        }
        return count;
    }
};

/// @brief Tracks MPI-3/4 RMA epochs and persistent/partitioned requests across single-host ranks.
class MpiRmaTracker {
public:
    MpiRmaTracker() = default;

    /// @brief Clears all tracked windows, RMA ops, and persistent/partitioned requests.
    void clear();

    /// @brief Ingests RMA windows, RMA operations, and persistent requests from one rank's PMPI SHM snapshot.
    void ingestRankShm(int rank, const gridlock_pmpi_rank_shm_t& shm);

    /// @brief Records a window creation (`MPI_Win_create`/`allocate`/`allocate_shared`).
    void recordWindowCreate(int rank,
                            uint64_t winHandle,
                            MpiWinCreateKind createKind,
                            uint64_t sizeBytes,
                            int dispUnit,
                            const QString& communicator = QStringLiteral("MPI_COMM_WORLD"),
                            const QString& label = QString());

    /// @brief Records an active or passive RMA epoch transition (`Fence`, `Post`/`Start`/`Complete`/`Wait`, `Lock`/`Lock_all`/`Unlock`/`Unlock_all`).
    void recordWindowEpoch(int rank,
                           uint64_t winHandle,
                           MpiRmaEpochKind epochKind,
                           bool openEpoch,
                           int lockTargetRank = -1,
                           bool lockExclusive = false);

    /// @brief Records `MPI_Win_flush`, `MPI_Win_flush_all`, `MPI_Win_flush_local`, or `MPI_Win_flush_local_all`.
    void recordWindowFlush(int rank, uint64_t winHandle, int targetRank = -1);

    /// @brief Records `MPI_Win_free`.
    void recordWindowFree(int rank, uint64_t winHandle);

    /// @brief Records `MPI_Put`, `MPI_Get`, `MPI_Accumulate`, or `MPI_Compare_and_swap`.
    void recordRmaOp(int originRank,
                     uint64_t winHandle,
                     MpiRmaOpKind opKind,
                     int targetRank,
                     uint64_t targetDispBytes,
                     uint64_t bytes,
                     const QString& funcName = QString());

    /// @brief Records `MPI_Send_init`, `MPI_Recv_init`, `MPI_Psend_init`, or `MPI_Precv_init`.
    void recordPersistentInit(int rank,
                              uint64_t requestPtr,
                              MpiPersistentKind kind,
                              int peer,
                              int tag,
                              uint64_t bytes,
                              int partitions = 0,
                              const QString& communicator = QStringLiteral("MPI_COMM_WORLD"),
                              const QString& funcName = QString());

    /// @brief Records `MPI_Start` or `MPI_Startall` for a persistent/partitioned request.
    void recordPersistentStart(int rank, uint64_t requestPtr);

    /// @brief Records completion (`MPI_Wait`/`MPI_Waitall`/`MPI_Test`) transitioning an active persistent request back to `Inactive`.
    void recordPersistentComplete(int rank, uint64_t requestPtr);

    /// @brief Records `MPI_Request_free`.
    void recordPersistentFree(int rank, uint64_t requestPtr);

    /// @brief Records MPI-4 `MPI_Pready(partition, request)`.
    void recordPartitionReady(int rank, uint64_t requestPtr, int partition);

    /// @brief Records MPI-4 `MPI_Parrived(request, partition, &flag)` when `arrived == true`.
    void recordPartitionArrived(int rank, uint64_t requestPtr, int partition, bool arrived);

    /// @brief Marks rank finalization (`MPI_Finalize`), flagging leaked windows and unfreed persistent requests.
    void recordRankFinalize(int rank);

    /// @brief Builds the full snapshot and runs all RMA epoch, flush, conflicting-Put, and persistent/partitioned audits.
    [[nodiscard]] MpiRmaAuditReport buildReport() const;

    /// @brief Human-readable labels for enum display.
    static QString createKindLabel(MpiWinCreateKind kind);
    static QString epochKindLabel(MpiRmaEpochKind kind);
    static QString opKindLabel(MpiRmaOpKind kind);
    static QString persistentKindLabel(MpiPersistentKind kind);
    static QString persistentStateLabel(MpiPersistentState state);
    static QString auditKindLabel(MpiRmaAuditKind kind);

private:
    struct RankState {
        QVector<MpiRmaWindowInfo> windows;
        QVector<MpiRmaOpRecord> rmaOps;
        QVector<MpiPersistentRequestInfo> persistentReqs;
        bool finalized = false;
    };

    MpiRmaWindowInfo* findWindow(RankState& st, uint64_t winHandle);
    MpiPersistentRequestInfo* findPersistent(RankState& st, uint64_t requestPtr);
    void markOpsFlushed(RankState& st, uint64_t winHandle, int targetRank);

    QHash<int, RankState> m_ranks;
};

}  // namespace gridlock::core::mpi
