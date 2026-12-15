/// @file DeadlockAnalyzer.hpp
/// @brief Automatic MPI collective and point-to-point deadlock detector across stopped ranks.

#pragma once

#include <optional>

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

#include "../IBackendCoordinator.hpp"
#include "../openmp/OmpConcurrencyAnalyzer.hpp"

namespace gridlock {
class GdbRankCoordinator;
struct RankState;
}  // namespace gridlock

namespace gridlock::core {

/// @brief Describes a stopped MPI rank stalled inside a blocking point-to-point or collective MPI call.
struct DeadlockInfo {
  /// @brief Blocking MPI or PMPI routine name (`MPI_Recv`, `MPI_Bcast`, etc.).
  QString blockedFunction;
  /// @brief Source file path of the outermost user caller frame.
  QString file;
  /// @brief Human-readable wait-cycle or collective divergence diagnostic summary.
  QString reason;
  /// @brief Zero-based MPI rank index.
  int rankId = 0;
  /// @brief 1-based source line number of the outermost user caller frame.
  int line = 0;
  /// @brief True when paused ranks diverged across incompatible collective primitives.
  bool isCollectiveMismatch = false;
};

/// @brief Observes live rank stack traces to detect MPI point-to-point wait cycles, collective divergence, and non-deadlocking `MPI_Finalize` arrivals.
/// @par Complexity & Deduplication
/// Maintains deduplicated per-rank stall signatures (`m_lastEmittedRankState`,
/// `m_emittedCycleSignatures`, `m_lastDivergenceSignature`) so repeated stop notifications across
/// large communicators do not produce `O(N^2)` UI alert storms. Ranks parked inside `MPI_Finalize`
/// are routed to `rankFinalizingDetected()` with their unwound user-space anchor frame rather than
/// being misreported as deadlocks when peer ranks are still computing.
/// @par Threading & Lifetime
/// Lives on the UI/coordinator Qt thread and holds a guarded non-owning `QPointer<IBackendCoordinator>`.
class DeadlockAnalyzer : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString lastDiagnosticAlert READ lastDiagnosticAlert NOTIFY lastDiagnosticAlertChanged FINAL)

 public:
  /// @brief Attaches the analyzer to a `GdbRankCoordinator` instance, preserving GDB-specific stack unwinding hooks.
  /// @param coordinator Active GDB rank coordinator.
  /// @param parent Optional Qt parent object.
  explicit DeadlockAnalyzer(gridlock::GdbRankCoordinator* coordinator,
                            QObject* parent = nullptr);

  /// @brief Attaches the analyzer polymorphically to any `IBackendCoordinator` (`gdb` or `lldb-dap`).
  /// @param coordinator Active backend coordinator.
  /// @param parent Optional Qt parent object.
  explicit DeadlockAnalyzer(::IBackendCoordinator* coordinator,
                            QObject* parent = nullptr);

  /// @brief Returns the latest human-readable wait-cycle or collective divergence alert.
  QString lastDiagnosticAlert() const { return m_lastDiagnosticAlert; }

  /// @brief Returns true when `rawSymbol` identifies an MPI finalization routine (`MPI_Finalize`, `PMPI_Finalize`, `ompi_mpi_finalize`, or `MPIR_Finalize`).
  static bool isFinalizeFrame(const QString& rawSymbol);

  /// @brief Returns true when any frame in `frames` is parked inside an MPI finalization routine.
  static bool hasFinalizeFrame(const QVector<StackFrameEntry>& frames);

  /// @brief Returns true when `frame` belongs to libc, libmpi, fabric/transport, or kernel polling runtime rather than user application code.
  static bool isSystemRuntimeFrame(const StackFrameEntry& frame);

  /// @brief Unwinds a finalizing backtrace to the nearest user-code caller frame (`MPI_Finalize()` call site), or returns `std::nullopt` if none is found.
  static std::optional<StackFrameEntry> findFinalizeUserAnchorFrame(const QVector<StackFrameEntry>& frames);

  /// @brief Returns true when `rankId` is currently tracked as waiting inside `MPI_Finalize()`.
  bool isRankFinalizing(int rankId) const { return m_finalizingRanks.contains(rankId); }

  /// @brief Returns the cached user-space `MPI_Finalize()` caller frame for `rankId`, if available.
  std::optional<StackFrameEntry> finalizingAnchorFrame(int rankId) const {
    if (!m_finalizingAnchorFrames.contains(rankId)) return std::nullopt;
    return m_finalizingAnchorFrames.value(rankId);
  }

  /// @brief Rotates `ranks` so the lowest rank ID appears first, producing a canonical ordering for cycle comparison and deduplication.
  static QVector<int> canonicalizeCycle(const QVector<int>& ranks);

  /// @brief Builds a stable canonical deduplication key from a cycle's rank sequence (`ranks`) and classification `kindTag`.
  static QString canonicalCycleSignature(const QVector<int>& ranks, const QString& kindTag);

  /// @brief Searches the directed wait-for graph `waitForEdges` (`rank -> waitingOnRank`) for elementary cycles.
  /// @param waitForEdges Directed wait-for edge map keyed by waiting rank.
  /// @returns Unique elementary cycles in canonical rank-rotated order; emits `waitCycleDetected` once per newly discovered cycle.
  QVector<QVector<int>> analyzeWaitGraph(const QHash<int, int>& waitForEdges);

  /// @brief Evaluates an OpenMP snapshot (`omp_lock_t`, `omp_nest_lock_t`, `#pragma omp critical`, and barrier stragglers)
  ///        for AB-BA lock cycles and barrier-inside-critical stalls, emitting `openMpDeadlockDetected` once per unique finding.
  gridlock::core::hpc::OmpConcurrencyReport analyzeOpenMpConcurrency(
      const gridlock::core::hpc::OmpdSnapshot& snapshot,
      const QVector<gridlock::core::hpc::OmpLockRecord>& extraLocks = {},
      const QHash<int, QVector<StackFrameEntry>>& perThreadStacks = {});

  /// @brief Returns the latest OpenMP concurrency analysis report produced by `analyzeOpenMpConcurrency()`.
  const gridlock::core::hpc::OmpConcurrencyReport& lastOpenMpReport() const { return m_lastOmpReport; }

  /// @brief Resets all cached per-rank stall states, finalizing anchors, and deduplication signatures.
  void reset();

 public slots:
  /// @brief Evaluates `rankId`'s unwound `StackFrameEntry` backtrace for blocking MPI stalls, `MPI_Finalize` parking, collective divergence, and wait cycles.
  /// @param rankId Zero-based MPI rank index.
  /// @param frames Unwound call stack from innermost to outermost frame.
  void updateRankBacktrace(int rankId, const QVector<StackFrameEntry>& frames);

 signals:
  /// @brief Emitted when a stopped rank is confirmed to be stalled in a blocking MPI call or collective divergence.
  void deadlockDetected(const gridlock::core::DeadlockInfo& info);

  /// @brief Emitted when `rankId` resumes execution or stops outside any blocking MPI call.
  void rankCleared(int rankId);

  /// @brief Emitted when `rankId` is waiting inside `MPI_Finalize()` with no deadlock cycle, reporting its unwound user callsite (`file`, `line`).
  void rankFinalizingDetected(int rankId, const QString& primitive, const QString& file, int line);

  /// @brief Emitted when two or more paused ranks are stalled in mismatched MPI collective primitives.
  void collectiveDivergenceDetected(const QString& summary);

  /// @brief Emitted once per unique canonical wait-for cycle detected across ranks.
  void waitCycleDetected(const QVector<int>& canonicalCycleRanks, const QString& summary);

  /// @brief Emitted once per unique OpenMP AB-BA lock cycle or barrier-inside-critical deadlock detected.
  void openMpDeadlockDetected(const gridlock::core::hpc::OmpDeadlockFinding& finding);

  /// @brief Emitted whenever `lastDiagnosticAlert` changes.
  void lastDiagnosticAlertChanged(const QString& alert);

 private slots:
  void onRankStateChanged(int rankId, const gridlock::RankState& state);

 private:
  void evaluateClusterStalls(int updatedRankId);
  void setLastDiagnosticAlert(const QString& alert);

  QPointer<::IBackendCoordinator> m_backend;
  QHash<int, DeadlockInfo> m_activeBlockedRanks;
  QHash<int, DeadlockInfo> m_finalizingRanks;
  QHash<int, StackFrameEntry> m_finalizingAnchorFrames;
  QHash<int, QString> m_lastEmittedRankState;
  QHash<int, QString> m_lastEmittedFinalizingState;
  QSet<QString> m_emittedCycleSignatures;
  QSet<QString> m_emittedOmpDeadlockSignatures;
  gridlock::core::hpc::OmpConcurrencyReport m_lastOmpReport;
  QString m_lastDivergenceSignature;
  QString m_lastDiagnosticAlert;
};

}  // namespace gridlock::core
Q_DECLARE_METATYPE(gridlock::core::DeadlockInfo)
