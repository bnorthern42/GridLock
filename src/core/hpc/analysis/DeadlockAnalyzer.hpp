// Automatic MPI collective and point-to-point deadlock detector across stopped
// ranks.
//
// Observes tokenized `StackFrameEntry` backtraces emitted by
// `IBackendCoordinator::stackTraceUpdated` whenever an MPI rank stops, flags
// ranks stalled inside blocking MPI/PMPI routines, separates healthy
// `MPI_Finalize` subset arrivals from true deadlocks, and detects both
// collective mismatches and canonicalized directed wait-for cycles.

#pragma once

#include <optional>

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

#include "../IBackendCoordinator.hpp"

namespace gridlock {
class GdbRankCoordinator;
struct RankState;
}  // namespace gridlock

namespace gridlock::core {

// Describes a stopped MPI rank stalled inside a blocking point-to-point or
// collective MPI call.
struct DeadlockInfo {
  // Zero-based MPI rank index.
  int rankId = 0;
  // Blocking MPI or PMPI routine name (`MPI_Recv`, `MPI_Bcast`, etc.).
  QString blockedFunction;
  // Source file path of the outermost user caller frame.
  QString file;
  // 1-based source line number of the outermost user caller frame.
  int line = 0;
  // Human-readable wait-cycle or collective divergence diagnostic summary.
  QString reason;
  // True when paused ranks diverged across incompatible collective primitives.
  bool isCollectiveMismatch = false;
};

// Observes live rank stack traces to detect MPI point-to-point wait cycles,
// collective divergence, and non-deadlocking `MPI_Finalize` arrivals.
//
// Maintains deduplicated per-rank stall signatures (`m_lastEmittedRankState`,
// `m_emittedCycleSignatures`, `m_lastDivergenceSignature`) so repeated stop
// notifications across large communicators do not produce O(N^2) UI alert
// storms. Ranks parked inside `MPI_Finalize` are routed to
// `rankFinalizingDetected` with their unwound user-space anchor frame rather
// than being misreported as deadlocks when peer ranks are still computing.
//
// Threading & lifetime: lives on the UI/coordinator Qt thread and holds a
// guarded non-owning `QPointer<IBackendCoordinator>`.
class DeadlockAnalyzer : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString lastDiagnosticAlert READ lastDiagnosticAlert NOTIFY lastDiagnosticAlertChanged FINAL)

 public:
  // Attaches the analyzer to a `GdbRankCoordinator` instance, preserving
  // GDB-specific stack unwinding hooks.
  explicit DeadlockAnalyzer(gridlock::GdbRankCoordinator* coordinator,
                            QObject* parent = nullptr);

  // Attaches the analyzer polymorphically to any `IBackendCoordinator` (`gdb`
  // or `lldb-dap`).
  explicit DeadlockAnalyzer(::IBackendCoordinator* coordinator,
                            QObject* parent = nullptr);

  // Returns the latest human-readable wait-cycle or collective divergence alert.
  QString lastDiagnosticAlert() const { return m_lastDiagnosticAlert; }

  // Returns true when `rawSymbol` identifies an MPI finalization routine
  // (`MPI_Finalize`, `PMPI_Finalize`, `ompi_mpi_finalize`, or `MPIR_Finalize`).
  static bool isFinalizeFrame(const QString& rawSymbol);

  // Returns true when any frame in `frames` is parked inside an MPI
  // finalization routine.
  static bool hasFinalizeFrame(const QVector<StackFrameEntry>& frames);

  // Returns true when `frame` belongs to libc, libmpi, fabric/transport, or
  // kernel polling runtime rather than user application code.
  static bool isSystemRuntimeFrame(const StackFrameEntry& frame);

  // Unwinds a finalizing backtrace to the nearest user-code caller frame
  // (`MPI_Finalize()` call site), or returns `std::nullopt` if none is found.
  static std::optional<StackFrameEntry> findFinalizeUserAnchorFrame(const QVector<StackFrameEntry>& frames);

  // Returns true when `rankId` is currently tracked as waiting inside
  // `MPI_Finalize()`.
  bool isRankFinalizing(int rankId) const { return m_finalizingRanks.contains(rankId); }

  // Returns the cached user-space `MPI_Finalize()` caller frame for `rankId`,
  // if available.
  std::optional<StackFrameEntry> finalizingAnchorFrame(int rankId) const {
    if (!m_finalizingAnchorFrames.contains(rankId)) return std::nullopt;
    return m_finalizingAnchorFrames.value(rankId);
  }

  // Rotates `ranks` so the lowest rank ID appears first, producing a canonical
  // ordering for cycle comparison and deduplication.
  static QVector<int> canonicalizeCycle(const QVector<int>& ranks);

  // Builds a stable canonical deduplication key from a cycle's rank sequence
  // (`ranks`) and classification `kindTag`.
  static QString canonicalCycleSignature(const QVector<int>& ranks, const QString& kindTag);

  // Searches the directed wait-for graph `waitForEdges` (`rank ->
  // waitingOnRank`) for elementary cycles, returning each unique cycle in
  // canonical rank-rotated order and emitting `waitCycleDetected` once per
  // newly discovered cycle in the current pass.
  QVector<QVector<int>> analyzeWaitGraph(const QHash<int, int>& waitForEdges);

  // Resets all cached per-rank stall states, finalizing anchors, and
  // deduplication signatures.
  void reset();

 public slots:
  // Evaluates `rankId`'s unwound `StackFrameEntry` backtrace for blocking MPI
  // stalls, `MPI_Finalize` parking, collective divergence, and wait cycles.
  void updateRankBacktrace(int rankId, const QVector<StackFrameEntry>& frames);

 signals:
  // Emitted when a stopped rank is confirmed to be stalled in a blocking MPI
  // call or collective divergence.
  void deadlockDetected(const gridlock::core::DeadlockInfo& info);

  // Emitted when `rankId` resumes execution or stops outside any blocking MPI
  // call.
  void rankCleared(int rankId);

  // Emitted when `rankId` is waiting inside `MPI_Finalize()` with no deadlock
  // cycle, reporting its unwound user callsite (`file`, `line`).
  void rankFinalizingDetected(int rankId, const QString& primitive, const QString& file, int line);

  // Emitted when two or more paused ranks are stalled in mismatched MPI
  // collective primitives.
  void collectiveDivergenceDetected(const QString& summary);

  // Emitted once per unique canonical wait-for cycle detected across ranks.
  void waitCycleDetected(const QVector<int>& canonicalCycleRanks, const QString& summary);

  // Emitted whenever `lastDiagnosticAlert` changes.
  void lastDiagnosticAlertChanged(const QString& alert);

 private slots:
  // Requests stack unwinding when a rank stops, or clears cached stall alerts
  // when the rank resumes or exits.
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
  QString m_lastDivergenceSignature;
  QString m_lastDiagnosticAlert;
};

}  // namespace gridlock::core
Q_DECLARE_METATYPE(gridlock::core::DeadlockInfo)
