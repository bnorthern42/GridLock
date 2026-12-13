// MPI runtime progress-spin unwinder, `[MPI WAIT]` classifier, Collective
// Alignment Matrix builder, and single-rank collective resume guard.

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

// Per-rank unwound MPI progress-engine and collective classification snapshot.
struct RankCollectiveState {
  // Zero-based MPI rank index.
  int rank = 0;
  // False when the rank is idle or has exited.
  bool isActive = true;
  // True when the rank is actively executing (`*running`).
  bool isRunning = false;
  // True when top stack frames are spinning or polling inside MPI, OpenMPI
  // PAL, UCX, Libfabric, or OS wait primitives.
  bool inMpiWait = false;
  // True when `collective` names an MPI collective (`MPI_Allreduce`,
  // `MPI_Bcast`, `MPI_Barrier`, etc.).
  bool isCollective = false;
  // Canonical `MPI_*` primitive name, or empty when stopped in user code.
  QString collective;
  // Source path of the first non-runtime user caller frame.
  QString callerFile;
  // 1-based line number of the first non-runtime user caller frame.
  int callerLine = 0;
  // Demangled function name of the first non-runtime user caller frame.
  QString callerFunc;
  // Instruction address of the first non-runtime user caller frame.
  quint64 callerAddress = 0;
  // True when active stopped ranks diverge across collectives or user lines.
  bool mismatch = false;
  // Formatted UI badge string (for example, `"[MPI WAIT] (MPI_Allreduce)"`).
  QString statusBadge;
};

// Groups MPI ranks sharing the same `(callerLocation, collective)` alignment
// bucket in the Collective Alignment Matrix.
struct CollectiveAlignmentGroup {
  // Display caller `file:line`, or function name when source metadata is absent.
  QString callerLocation;
  // Full source path of the representative caller frame.
  QString callerFile;
  // 1-based caller line number.
  int callerLine = 0;
  // Representative demangled caller function name.
  QString callerFunc;
  // Canonical `MPI_*` collective name or `"(User Code)"`.
  QString collective;
  // Sorted rank indices belonging to this alignment group.
  QVector<int> ranks;
  // Compact range summary (for example, `"R0-R2, R4 (4)"`).
  QString rankSetLabel;
  // True when this group participates in a cross-rank collective mismatch.
  bool isMismatch = false;
  // Alignment verdict (`"ALIGNED"`, `"MISMATCH: SPLIT COLLECTIVES"`, or
  // `"MISMATCH: PEER AT USER LINE"`).
  QString status;
};

// Classifies per-rank MPI/UCX/OFI progress-spin stacks, maintains the
// Collective Alignment Matrix, and guards single-rank resumes inside barriers
// and reductions.
//
// Because high-speed fabrics (OpenMPI OPAL/UCX/Libfabric) busy-poll deep inside
// runtime frames, `classifyFrames` strips transport and polling frames to
// expose both the canonical `MPI_*` primitive (normalizing `PMPI_*`,
// `ompi_mpi_*`, `MPIR_*`, and Fortran trailing-underscore wrappers) and the
// enclosing user callsite. When a user attempts to resume only one rank parked
// inside a collective while peers remain paused, `shouldGuardSingleRankContinue`
// flags the inevitable self-induced barrier hang before the step is issued.
class MpiCollectiveAnalyzer : public QObject {
  Q_OBJECT

 public:
  // Constructs the analyzer optionally attached to `coordinator`.
  explicit MpiCollectiveAnalyzer(::IBackendCoordinator* coordinator = nullptr,
                                 QObject* parent = nullptr);
  ~MpiCollectiveAnalyzer() override = default;

  // Binds or replaces the observed `IBackendCoordinator`.
  void setCoordinator(::IBackendCoordinator* coordinator);

  // Classifies a single rank's stack `frames` into a `RankCollectiveState`
  // without mutating analyzer state.
  static RankCollectiveState classifyFrames(int rankId, const QVector<StackFrameEntry>& frames);

  // Returns true when `frame` belongs to MPI, OpenMPI PAL, UCX, Libfabric, or
  // OS polling runtime code rather than application logic.
  static bool isMpiOrFabricRuntimeFrame(const StackFrameEntry& frame);

  // Extracts a canonical `MPI_*` symbol from `rawSymbol` (normalizing `PMPI_*`,
  // `ompi_mpi_*`, `MPIR_*`, and Fortran underscore wrappers), or empty if none.
  static QString extractCanonicalMpiSymbol(const QString& rawSymbol);

  // Returns true when canonical `mpiSymbol` is a collective MPI primitive
  // (`MPI_Allreduce`, `MPI_Bcast`, `MPI_Barrier`, etc.).
  static bool isCollectiveMpiSymbol(const QString& mpiSymbol);

  // Formats `sortedRanks` as compact range notation (for example,
  // `"R0-R2, R5 (4)"`).
  static QString formatCompactRankSet(const QVector<int>& sortedRanks);

  // Resets all tracked rank states and alignment groups for `configuredRanks`.
  void reset(int configuredRanks = 0);

  // Updates `rankId` from its latest unwound `StackFrameEntry` backtrace and
  // recomputes cross-rank alignment groups.
  void updateRankBacktrace(int rankId, const QVector<StackFrameEntry>& frames);

  // Updates `rankId`'s execution lifecycle state (`running`, `stopped`,
  // `exited`, `idle`) and recomputes alignment.
  void updateRankExecutionState(int rankId, const gridlock::RankState& state);

  // Returns all per-rank collective states ordered by ascending rank ID.
  QVector<RankCollectiveState> rankStates() const;

  // Returns the tracked state for `rankId`, or `std::nullopt` if unknown.
  std::optional<RankCollectiveState> rankState(int rankId) const;

  // Returns the grouped Collective Alignment Matrix rows.
  QVector<CollectiveAlignmentGroup> alignmentGroups() const { return m_groups; }

  // Returns true when active stopped ranks currently exhibit a collective
  // mismatch.
  bool hasCollectiveMismatch() const noexcept { return m_hasMismatch; }

  // Returns true when resuming `targetRank` alone (`!isAllRanksScope` with
  // more than one active rank) risks hanging inside an `MPI_*` collective;
  // populates `outWarningMessage` with a user-facing explanation when non-null.
  bool shouldGuardSingleRankContinue(int targetRank,
                                     bool isAllRanksScope,
                                     QString* outWarningMessage = nullptr) const;

 signals:
  // Emitted whenever per-rank states or alignment groups change.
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
