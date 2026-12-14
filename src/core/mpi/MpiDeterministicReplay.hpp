/// @file MpiDeterministicReplay.hpp
/// @brief Binary trace persistence and PMPI environment configuration for deterministic
///        MPI wildcard message record & replay (`.gridlock/mpi_replay_rank_<r>.bin`).

#pragma once

#include "core/hpc/pmpi/GridlockPmpiReplay.h"
#include "core/mpi/MpiLimits.hpp"

#include <QHash>
#include <QString>
#include <QStringView>
#include <QVector>

#include <cstdint>
#include <optional>

namespace gridlock::core::mpi {

/// @brief Maximum single-host ranks (`0..255`) supported for local replay traces.
inline constexpr int kMaxReplaySingleHostRanks = kMaxMpiRanks;

/// @brief Deterministic wildcard record/replay execution mode.
enum class MpiReplayMode {
    Off = 0,
    Record = 1,
    Replay = 2,
};

/// @brief Strongly typed category of a recorded non-deterministic MPI operation.
enum class MpiReplayOpKind {
    Recv = GRIDLOCK_MPI_REPLAY_OP_RECV,
    Irecv = GRIDLOCK_MPI_REPLAY_OP_IRECV,
    Test = GRIDLOCK_MPI_REPLAY_OP_TEST,
    Waitany = GRIDLOCK_MPI_REPLAY_OP_WAITANY,
    Waitsome = GRIDLOCK_MPI_REPLAY_OP_WAITSOME,
};

/// @brief One recorded wildcard/completion resolution event for a single MPI rank.
struct MpiReplayEvent {
    uint32_t seq = 0;
    MpiReplayOpKind opKind = MpiReplayOpKind::Recv;
    int sourceRank = -1;
    int tag = -1;
    int completedIndex = -1;
    int batchCount = 1;
    bool wasAnySource = false;
    bool wasAnyTag = false;
    bool testCompleted = false;
};

/// @brief Full per-rank deterministic replay trace loaded from or saved to `.gridlock/mpi_replay_rank_<r>.bin`.
struct MpiReplayTrace {
    int rank = 0;
    int worldSize = 1;
    QVector<MpiReplayEvent> events;
};

/// @brief Utilities for reading, writing, querying, and configuring deterministic MPI replay traces.
class MpiDeterministicReplay {
public:
    static QString modeToString(MpiReplayMode mode);
    static MpiReplayMode modeFromString(QStringView text) noexcept;
    static QString modeDisplayLabel(MpiReplayMode mode);
    static QString opKindLabel(MpiReplayOpKind kind);

    /// @brief Returns `<workspaceRoot>/.gridlock/mpi_replay_rank_<rank>.bin` (rank clamped to `0..255`).
    static QString traceFilePath(const QString& workspaceRoot, int rank);

    /// @brief Atomically writes a binary per-rank replay trace via `QSaveFile`.
    static bool saveTrace(const QString& filePath,
                          const MpiReplayTrace& trace,
                          QString* errorOut = nullptr);

    /// @brief Loads and validates a binary per-rank replay trace; returns `std::nullopt` on invalid/corrupt files.
    static std::optional<MpiReplayTrace> loadTrace(const QString& filePath,
                                                   QString* errorOut = nullptr);

    /// @brief Loads all available local rank replay traces (`0..maxRanks-1`) from `<workspaceRoot>/.gridlock/`.
    static QVector<MpiReplayTrace> loadWorkspaceTraces(const QString& workspaceRoot,
                                                       int maxRanks = kMaxReplaySingleHostRanks);

    /// @brief Returns true if at least one valid `mpi_replay_rank_<r>.bin` trace exists in `<workspaceRoot>/.gridlock/`.
    static bool hasRecordedTraces(const QString& workspaceRoot,
                                  int maxRanks = kMaxReplaySingleHostRanks);

    /// @brief Removes all `mpi_replay_rank_<r>.bin` trace files under `<workspaceRoot>/.gridlock/`.
    static bool clearWorkspaceTraces(const QString& workspaceRoot,
                                     int maxRanks = kMaxReplaySingleHostRanks);

    /// @brief Builds PMPI environment variables (`GRIDLOCK_MPI_REPLAY_MODE`, `GRIDLOCK_MPI_REPLAY_DIR`) for @p mode.
    static QHash<QString, QString> buildPmpiEnvironment(MpiReplayMode mode,
                                                        const QString& workspaceRoot);
};

}  // namespace gridlock::core::mpi
