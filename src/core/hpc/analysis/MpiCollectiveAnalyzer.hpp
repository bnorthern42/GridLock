/// @file MpiCollectiveAnalyzer.hpp
/// @brief MPI runtime progress-spin unwinder, `[MPI WAIT]` classifier, Collective Alignment Matrix builder, and single-rank collective resume guard.

#pragma once

#include <optional>

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include "../IBackendCoordinator.hpp"

namespace gridlock {
struct RankState;
}  // namespace gridlock

namespace gridlock::core {

/// @brief Per-rank unwound MPI progress-engine and collective classification snapshot.
struct RankCollectiveState {
  /// @brief Zero-based MPI rank index.
  int rank = 0;
  /// @brief False when the rank is idle or has exited.
  bool isActive = true;
  /// @brief True when the rank is actively executing (`*running`).
  bool isRunning = false;
  /// @brief True when top stack frames are spinning or polling inside MPI, OpenMPI PAL, UCX, Libfabric, or OS wait primitives.
  bool inMpiWait = false;
  /// @brief True when `collective` names an MPI collective (`MPI_Allreduce`, `MPI_Bcast`, `MPI_Barrier`, etc.).
  bool isCollective = false;
  /// @brief Canonical `MPI_*` primitive name, or empty when stopped in user code.
  QString collective;
  /// @brief Source path of the first non-runtime user caller frame.
  QString callerFile;
  /// @brief 1-based line number of the first non-runtime user caller frame.
  int callerLine = 0;
  /// @brief Demangled function name of the first non-runtime user caller frame.
  QString callerFunc;
  /// @brief Instruction address of the first non-runtime user caller frame.
  quint64 callerAddress = 0;
  /// @brief True when active stopped ranks diverge across collectives or user lines.
  bool mismatch = false;
  /// @brief Formatted UI badge string (for example, `"[MPI WAIT] (MPI_Allreduce)"`).
  QString statusBadge;
};

/// @brief Groups MPI ranks sharing the same `(callerLocation, collective)` alignment bucket in the Collective Alignment Matrix.
struct CollectiveAlignmentGroup {
  /// @brief Display caller `file:line`, or function name when source metadata is absent.
  QString callerLocation;
  /// @brief Full source path of the representative caller frame.
  QString callerFile;
  /// @brief 1-based caller line number.
  int callerLine = 0;
  /// @brief Representative demangled caller function name.
  QString callerFunc;
  /// @brief Canonical `MPI_*` collective name or `"(User Code)"`.
  QString collective;
  /// @brief Sorted rank indices belonging to this alignment group.
  QVector<int> ranks;
  /// @brief Compact range summary (for example, `"R0-R2, R4 (4)"`).
  QString rankSetLabel;
  /// @brief True when this group participates in a cross-rank collective mismatch.
  bool isMismatch = false;
  /// @brief Alignment verdict (`"ALIGNED"`, `"MISMATCH: SPLIT COLLECTIVES"`, or `"MISMATCH: PEER AT USER LINE"`).
  QString status;
};

/// @brief Classifies per-rank MPI/UCX/OFI progress-spin stacks, maintains the Collective Alignment Matrix, and guards single-rank resumes inside barriers and reductions.
/// @par Unwinding & Hang Prevention
/// Because high-speed fabrics (OpenMPI OPAL/UCX/Libfabric) busy-poll deep inside runtime frames,
/// `classifyFrames()` strips transport and polling frames to expose both the canonical `MPI_*`
/// primitive (normalizing `PMPI_*`, `ompi_mpi_*`, `MPIR_*`, and Fortran trailing-underscore wrappers)
/// and the enclosing user callsite. When a user attempts to resume only one rank parked inside a
/// collective while peers remain paused, `shouldGuardSingleRankContinue()` flags the inevitable
/// self-induced barrier hang before the step is issued.
class MpiCollectiveAnalyzer : public QObject {
  Q_OBJECT

 public:
  /// @brief Constructs the analyzer optionally attached to `coordinator`.
  /// @param coordinator Active backend coordinator or null.
  /// @param parent Optional Qt parent object.
  explicit MpiCollectiveAnalyzer(::IBackendCoordinator* coordinator = nullptr,
                                 QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~MpiCollectiveAnalyzer() override = default;

  /// @brief Binds or replaces the observed `IBackendCoordinator`.
  void setCoordinator(::IBackendCoordinator* coordinator);

  /// @brief Classifies a single rank's stack `frames` into a `RankCollectiveState` without mutating analyzer state.
  /// @param rankId Zero-based MPI rank index.
  /// @param frames Unwound call stack frames.
  /// @returns Classified per-rank collective state.
  static RankCollectiveState classifyFrames(int rankId, const QVector<StackFrameEntry>& frames);

  /// @brief Returns true when `frame` belongs to MPI, OpenMPI PAL, UCX, Libfabric, or OS polling runtime code rather than application logic.
  static bool isMpiOrFabricRuntimeFrame(const StackFrameEntry& frame);

  /// @brief Extracts a canonical `MPI_*` symbol from `rawSymbol` (normalizing `PMPI_*`, `ompi_mpi_*`, `MPIR_*`, and Fortran underscore wrappers), or empty if none.
  static QString extractCanonicalMpiSymbol(const QString& rawSymbol);

  /// @brief Returns true when canonical `mpiSymbol` is a collective MPI primitive (`MPI_Allreduce`, `MPI_Bcast`, `MPI_Barrier`, etc.).
  static bool isCollectiveMpiSymbol(const QString& mpiSymbol);

  /// @brief Formats `sortedRanks` as compact range notation (for example, `"R0-R2, R5 (4)"`).
  static QString formatCompactRankSet(const QVector<int>& sortedRanks);

  /// @brief Resets all tracked rank states and alignment groups for `configuredRanks`.
  void reset(int configuredRanks = 0);

  /// @brief Updates `rankId` from its latest unwound `StackFrameEntry` backtrace and recomputes cross-rank alignment groups.
  void updateRankBacktrace(int rankId, const QVector<StackFrameEntry>& frames);

  /// @brief Updates `rankId`'s execution lifecycle state (`running`, `stopped`, `exited`, `idle`) and recomputes alignment.
  void updateRankExecutionState(int rankId, const gridlock::RankState& state);

  /// @brief Returns all per-rank collective states ordered by ascending rank ID.
  QVector<RankCollectiveState> rankStates() const;

  /// @brief Returns the tracked state for `rankId`, or `std::nullopt` if unknown.
  std::optional<RankCollectiveState> rankState(int rankId) const;

  /// @brief Returns the grouped Collective Alignment Matrix rows.
  QVector<CollectiveAlignmentGroup> alignmentGroups() const { return m_groups; }

  /// @brief Returns true when active stopped ranks currently exhibit a collective mismatch.
  bool hasCollectiveMismatch() const noexcept { return m_hasMismatch; }

  /// @brief Returns true when resuming `targetRank` alone (`!isAllRanksScope` with more than one active rank) risks hanging inside an `MPI_*` collective.
  /// @param targetRank Targeted zero-based MPI rank.
  /// @param isAllRanksScope True when the resume targets all ranks.
  /// @param outWarningMessage Optional output receiving a user-facing explanation when guarded.
  /// @returns True if single-rank continue should be guarded/warned.
  bool shouldGuardSingleRankContinue(int targetRank,
                                     bool isAllRanksScope,
                                     QString* outWarningMessage = nullptr) const;

 signals:
  /// @brief Emitted whenever per-rank states or alignment groups change.
  void collectiveAlignmentUpdated();

 private:
  void recomputeAlignment();

  QPointer<::IBackendCoordinator> m_coordinator;
  QHash<int, RankCollectiveState> m_ranks;
  QVector<CollectiveAlignmentGroup> m_groups;
  bool m_hasMismatch = false;
};

}  // namespace gridlock::core

Q_DECLARE_METATYPE(gridlock::core::RankCollectiveState)
Q_DECLARE_METATYPE(gridlock::core::CollectiveAlignmentGroup)
