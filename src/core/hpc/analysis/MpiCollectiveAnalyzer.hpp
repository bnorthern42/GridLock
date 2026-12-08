/**
 * @file MpiCollectiveAnalyzer.hpp
 * @brief MPI runtime progress-spin unwinder, `[MPI WAIT]` classifier, collective alignment
 *        matrix builder, and single-rank collective resume guard.
 */

#pragma once

#include <optional>

#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include "../IBackendCoordinator.hpp"

namespace gridlock {
struct RankState;
}  // namespace gridlock

namespace gridlock::core {

/**
 * @struct RankCollectiveState
 * @brief Per-rank unwound MPI progress/collective classification snapshot.
 */
struct RankCollectiveState {
  int rank = 0;                   ///< Zero-based MPI rank index.
  bool isActive = true;           ///< False when rank is idle or exited.
  bool isRunning = false;         ///< True when rank is currently executing (`*running`).
  bool inMpiWait = false;         ///< True when top frames spin/wait inside MPI/UCX/OFI/PAL runtime.
  bool isCollective = false;      ///< True when `collective` is a collective routine (`MPI_Allreduce`, `MPI_Bcast`, `MPI_Barrier`, etc.).
  QString collective;             ///< Canonical `MPI_*` primitive name (empty when at a user line).
  QString callerFile;             ///< First non-runtime user/solver caller source path.
  int callerLine = 0;             ///< 1-based line number of the first non-runtime caller frame.
  QString callerFunc;             ///< Demangled function name of the first non-runtime caller frame.
  quint64 callerAddress = 0;      ///< Instruction address of the first non-runtime caller frame.
  bool mismatch = false;          ///< True when active stopped ranks diverge across collectives or user lines.
  QString statusBadge;            ///< Formatted badge string (e.g. `"[MPI WAIT] (MPI_Allreduce)"`).
};

/**
 * @struct CollectiveAlignmentGroup
 * @brief Groups ranks sharing the same `(Caller Location, MPI Collective)` state.
 */
struct CollectiveAlignmentGroup {
  QString callerLocation;   ///< Display caller `file:line` (or function name when sourceless).
  QString callerFile;       ///< Full source path of representative caller frame.
  int callerLine = 0;       ///< 1-based caller line number.
  QString callerFunc;       ///< Representative demangled caller function.
  QString collective;       ///< Canonical `MPI_*` collective or `"(User Code)"`.
  QVector<int> ranks;       ///< Sorted rank indices in this alignment group.
  QString rankSetLabel;     ///< Compact rank range summary (e.g. `"R0-R2, R4 (4)"`).
  bool isMismatch = false;  ///< True when this group participates in a cross-rank collective mismatch.
  QString status;           ///< `"ALIGNED"`, `"MISMATCH: SPLIT COLLECTIVES"`, or `"MISMATCH: PEER AT USER LINE"`.
};

/**
 * @class MpiCollectiveAnalyzer
 * @brief Classifies per-rank MPI/UCX/OFI progress-spin stacks, builds the Collective Alignment
 *        Matrix, and guards single-rank resumes inside collective barriers/reductions.
 */
class MpiCollectiveAnalyzer : public QObject {
  Q_OBJECT

 public:
  explicit MpiCollectiveAnalyzer(::IBackendCoordinator* coordinator = nullptr,
                                 QObject* parent = nullptr);
  ~MpiCollectiveAnalyzer() override = default;

  void setCoordinator(::IBackendCoordinator* coordinator);

  /** @brief Classifies a single rank's stack frames without mutating analyzer state. */
  static RankCollectiveState classifyFrames(int rankId, const QVector<StackFrameEntry>& frames);

  /** @brief Returns true when @p frame belongs to MPI, OpenMPI PAL, UCX, Libfabric, or OS polling runtime. */
  static bool isMpiOrFabricRuntimeFrame(const StackFrameEntry& frame);

  /** @brief Extracts a canonical `MPI_*` symbol from @p rawSymbol (normalizing `PMPI_*`, `ompi_mpi_*`, `MPIR_*`, Fortran `_`), or empty if none. */
  static QString extractCanonicalMpiSymbol(const QString& rawSymbol);

  /** @brief Returns true when canonical @p mpiSymbol is a collective operation (`MPI_Allreduce`, `MPI_Bcast`, `MPI_Barrier`, etc.). */
  static bool isCollectiveMpiSymbol(const QString& mpiSymbol);

  /** @brief Formats a sorted rank list as compact range notation (e.g. `"R0-R2, R5 (4)"`). */
  static QString formatCompactRankSet(const QVector<int>& sortedRanks);

  /** @brief Resets all tracked rank states and alignment groups. */
  void reset(int configuredRanks = 0);

  /** @brief Updates @p rankId from its latest unwound `StackFrameEntry` backtrace and recomputes alignment. */
  void updateRankBacktrace(int rankId, const QVector<StackFrameEntry>& frames);

  /** @brief Updates @p rankId execution lifecycle state (`running`, `stopped`, `exited`, `idle`). */
  void updateRankExecutionState(int rankId, const gridlock::RankState& state);

  /** @brief Returns per-rank collective states ordered by rank ID. */
  QVector<RankCollectiveState> rankStates() const;

  /** @brief Returns the tracked state for @p rankId if present. */
  std::optional<RankCollectiveState> rankState(int rankId) const;

  /** @brief Returns the grouped Collective Alignment Matrix rows. */
  QVector<CollectiveAlignmentGroup> alignmentGroups() const { return m_groups; }

  /** @brief Returns true when active stopped ranks currently exhibit a collective mismatch. */
  bool hasCollectiveMismatch() const noexcept { return m_hasMismatch; }

  /**
   * @brief Returns true when resuming @p targetRank alone (`!isAllRanksScope` with `> 1` active ranks)
   *        risks a collective deadlock because @p targetRank is inside `[MPI WAIT]` on an `MPI_*` collective.
   */
  bool shouldGuardSingleRankContinue(int targetRank,
                                     bool isAllRanksScope,
                                     QString* outWarningMessage = nullptr) const;

 signals:
  void collectiveAlignmentUpdated();

 private:
  void recomputeAlignment();

  QPointer<::IBackendCoordinator> m_coordinator;
  QMap<int, RankCollectiveState> m_ranks;
  QVector<CollectiveAlignmentGroup> m_groups;
  bool m_hasMismatch = false;
};

}  // namespace gridlock::core

Q_DECLARE_METATYPE(gridlock::core::RankCollectiveState)
Q_DECLARE_METATYPE(gridlock::core::CollectiveAlignmentGroup)
