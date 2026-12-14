/// @file MpiCommunicatorRegistry.hpp
/// @brief Tracks live MPI communicators (`MPI_Comm_split`, `MPI_Comm_split_type`, `MPI_Comm_create`,
///        `MPI_Comm_create_group`, `MPI_Comm_dup`, `MPI_Cart_create`, `MPI_Comm_free`), maps sub-communicator
///        ranks back to `MPI_COMM_WORLD` (`0..255`), and exposes 1D/2D/3D Cartesian topology coordinates.

#pragma once

#include "core/mpi/MpiLimits.hpp"

#include <cstdint>
#include <optional>

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVector>

namespace gridlock::core::mpi {

/// @brief Maximum single-host `MPI_COMM_WORLD` rank count tracked by GridLock.
inline constexpr int kMaxSingleHostMpiRanks = kMaxMpiRanks;

/// @brief Creation primitive recorded by the PMPI interposer for an MPI communicator.
enum class MpiCommCreationOp {
    World = 0,
    Split = 1,
    SplitType = 2,
    Create = 3,
    CreateGroup = 4,
    Dup = 5,
    CartCreate = 6
};

/// @brief 1D/2D/3D Cartesian virtual topology metadata captured from `MPI_Cart_create`.
struct MpiCartTopology {
    /// @brief Dimensionality (`0` for non-Cartesian, `1..3` for 1D/2D/3D Cartesian).
    int ndims = 0;
    /// @brief Extent along each Cartesian axis (`dims.size() == ndims`).
    QVector<int> dims;
    /// @brief Wrap-around periodicity flag per axis (`periods.size() == ndims`).
    QVector<bool> periods;
    /// @brief Maps `MPI_COMM_WORLD` rank -> Cartesian coordinate tuple `{c0, ...}`.
    QHash<int, QVector<int>> coordsByWorldRank;

    /// @brief Returns true when this topology describes a valid 1D–3D Cartesian grid.
    bool isValid() const;

    /// @brief Returns a compact human-readable description (e.g. `"2x4 (periodic X)"`).
    QString summaryText() const;

    /// @brief Returns the `MPI_COMM_WORLD` rank occupying coordinate `(x, y, z)`, or `-1` if unoccupied.
    int worldRankAt(int x, int y = 0, int z = 0) const;
};

/// @brief Logical MPI communicator aggregated across member ranks with `MPI_COMM_WORLD` rank mapping.
struct MpiCommunicatorInfo {
    /// @brief Canonical deduplicated identifier (`"MPI_COMM_WORLD"` or synthesized sub-comm key).
    QString id;
    /// @brief Human-readable dropdown display label (e.g. `"Split[c=0] (4)"`, `"Cart 2x4 (8)"`).
    QString label;
    /// @brief MPI constructor that created this communicator.
    MpiCommCreationOp op = MpiCommCreationOp::World;
    /// @brief Split color or `split_type` / tag value (`-1` when not applicable).
    int color = -1;
    /// @brief Ordered `MPI_COMM_WORLD` rank IDs indexed by sub-communicator rank `0 .. size-1`.
    QVector<int> worldRanks;
    /// @brief Reverse map from `MPI_COMM_WORLD` rank -> sub-communicator rank (`0 .. size-1`).
    QHash<int, int> subRankByWorldRank;
    /// @brief Rank-local opaque `MPI_Comm` handle keyed by `MPI_COMM_WORLD` rank.
    QHash<int, uint64_t> handleByWorldRank;
    /// @brief Optional 1D/2D/3D Cartesian topology metadata (`cart.isValid()` when created by `MPI_Cart_create`).
    MpiCartTopology cart;
    /// @brief True while at least one member rank holds the communicator open (not freed).
    bool active = true;

    /// @brief Returns all member `MPI_COMM_WORLD` ranks as a fast lookup set.
    QSet<int> worldRankSet() const;

    /// @brief Maps a sub-communicator rank (`0 .. worldRanks.size()-1`) to its `MPI_COMM_WORLD` rank, or `-1`.
    int worldRankForSubRank(int subRank) const;

    /// @brief Maps an `MPI_COMM_WORLD` rank to its sub-communicator rank, or `-1` if not a member.
    int subRankForWorldRank(int worldRank) const;
};

/// @brief Central registry of live MPI communicators and Cartesian topologies for single-host jobs (`<= 256` ranks).
class MpiCommunicatorRegistry : public QObject {
    Q_OBJECT

public:
    explicit MpiCommunicatorRegistry(QObject* parent = nullptr);
    ~MpiCommunicatorRegistry() override = default;

    /// @brief Returns a short label for `op`.
    static QString creationOpName(MpiCommCreationOp op);

    /// @brief Computes a deterministic canonical communicator ID from creation op, color, world ranks, and Cartesian dims.
    static QString canonicalCommunicatorId(MpiCommCreationOp op,
                                           int color,
                                           const QVector<int>& worldRanks,
                                           const MpiCartTopology& cart = {});

    /// @brief Clears all communicators and optionally seeds `MPI_COMM_WORLD` for `0 .. worldSize-1`.
    void reset(int worldSize = 0);

    /// @brief Registers or updates a communicator record and emits `communicatorsChanged()`.
    QString registerCommunicator(const MpiCommunicatorInfo& info);

    /// @brief Marks a communicator freed for `worldRank` / `commHandle`; removes the communicator once all members free it.
    bool unregisterCommunicatorByHandle(int worldRank, uint64_t commHandle);

    /// @brief Removes a communicator by canonical ID (`"MPI_COMM_WORLD"` cannot be removed via this helper).
    bool removeCommunicator(const QString& commId);

    /// @brief Snapshots `/dev/shm/<shmPrefix>_r<rank>` PMPI segments and rebuilds live communicators + Cartesian grids.
    bool ingestSharedMemorySession(const QString& shmPrefix, int maxRanks = kMaxSingleHostMpiRanks);

    /// @brief Parses structured JSON communicator and Cartesian topology payloads (for adapters and tests).
    bool ingestStructuredJson(const QByteArray& jsonUtf8);

    /// @brief Returns all active communicators with `MPI_COMM_WORLD` ordered first.
    QVector<MpiCommunicatorInfo> communicators() const;

    /// @brief Looks up an active communicator by canonical ID.
    std::optional<MpiCommunicatorInfo> communicatorById(const QString& commId) const;

    /// @brief Returns the set of `MPI_COMM_WORLD` ranks belonging to `commId` (empty if unknown).
    QSet<int> worldRanksForCommunicator(const QString& commId) const;

    /// @brief Translates `subRank` inside `commId` back to its `MPI_COMM_WORLD` rank (`-1` if invalid).
    int mapToWorldRank(const QString& commId, int subRank) const;

    /// @brief Translates `worldRank` into its sub-rank inside `commId` (`-1` if not a member).
    int mapToSubRank(const QString& commId, int worldRank) const;

    /// @brief Returns the active `MPI_COMM_WORLD` size (`0` if uninitialized).
    int worldSize() const { return m_worldSize; }

signals:
    /// @brief Emitted whenever the set of live communicators or Cartesian coordinates changes.
    void communicatorsChanged();

private:
    void ensureWorldCommunicator(int worldSize);
    static void normalizeCommunicatorInfo(MpiCommunicatorInfo& info, bool synthesizeMissingCartCoords = true);

    int m_worldSize = 0;
    QVector<QString> m_commOrder;
    QHash<QString, MpiCommunicatorInfo> m_commsById;
};

}  // namespace gridlock::core::mpi
