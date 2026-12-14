/**
 * @file DeadlockAnalyzer.cpp
 * @brief Implementation of stack-frame and source-line MPI deadlock detection.
 *
 * Implements a two-pass heuristic over tokenized `StackFrameEntry` snapshots emitted
 * by `IBackendCoordinator::stackTraceUpdated` whenever an MPI rank pauses:
 * 1. Symbol-based pass over frames 0..7 for `MPI_*` / `PMPI_*` collective and
 *    point-to-point routines.
 * 2. Source-line fallback pass that reads the user source file at frame 0 when
 *    vendor MPI shared libraries are compiled without symbol tables.
 */

#include "DeadlockAnalyzer.hpp"

#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTextStream>

#include <utility>

#include "../dap/DapCoordinator.hpp"
#include "../gdb/GdbRankCoordinator.hpp"

namespace gridlock::core {
namespace {

/**
 * @brief Canonical list of synchronous MPI and PMPI primitives capable of blocking an MPI rank.
 */
const QStringList& blockingMpiPrimitives() {
  static const QStringList kList = {
      QStringLiteral("MPI_Barrier"),    QStringLiteral("MPI_Wait"),
      QStringLiteral("MPI_Waitall"),    QStringLiteral("MPI_Waitany"),
      QStringLiteral("MPI_Recv"),       QStringLiteral("MPI_Send"),
      QStringLiteral("MPI_Ssend"),      QStringLiteral("MPI_Sendrecv"),
      QStringLiteral("MPI_Bcast"),      QStringLiteral("MPI_Reduce"),
      QStringLiteral("MPI_Allreduce"),  QStringLiteral("MPI_Gather"),
      QStringLiteral("MPI_Scatter"),    QStringLiteral("MPI_Allgather"),
      QStringLiteral("MPI_Alltoall"),   QStringLiteral("MPI_Scan"),
      QStringLiteral("PMPI_Barrier"),   QStringLiteral("PMPI_Wait"),
      QStringLiteral("PMPI_Waitall"),   QStringLiteral("PMPI_Waitany"),
      QStringLiteral("PMPI_Recv"),      QStringLiteral("PMPI_Send"),
      QStringLiteral("PMPI_Ssend"),     QStringLiteral("PMPI_Sendrecv"),
      QStringLiteral("PMPI_Bcast"),     QStringLiteral("PMPI_Reduce"),
      QStringLiteral("PMPI_Allreduce"), QStringLiteral("PMPI_Gather"),
      QStringLiteral("PMPI_Scatter"),   QStringLiteral("PMPI_Allgather"),
      QStringLiteral("PMPI_Alltoall"),  QStringLiteral("PMPI_Scan")};
  return kList;
}

/**
 * @brief Normalizes `PMPI_*` profiling wrapper symbols to their canonical `MPI_*` primitive name.
 * @param sym Raw C/C++ symbol extracted from a paused rank's stack frame.
 * @return Canonical `MPI_*` routine identifier.
 */
QString canonicalMpiName(const QString& sym) {
  return sym.startsWith(QLatin1String("PMPI_")) ? sym.mid(1) : sym;
}

/**
 * @brief Returns true when @p sym is an MPI collective synchronization or reduction primitive.
 * @param sym Candidate MPI or PMPI routine name.
 * @return True if @p sym requires collective participation across communicator ranks.
 */
bool isCollectivePrimitive(const QString& sym) {
  const QString norm = canonicalMpiName(sym);
  static const QSet<QString> kCollectives = {
      QStringLiteral("MPI_Barrier"),   QStringLiteral("MPI_Bcast"),
      QStringLiteral("MPI_Reduce"),    QStringLiteral("MPI_Allreduce"),
      QStringLiteral("MPI_Gather"),    QStringLiteral("MPI_Scatter"),
      QStringLiteral("MPI_Allgather"), QStringLiteral("MPI_Alltoall"),
      QStringLiteral("MPI_Scan")};
  return kCollectives.contains(norm);
}

/**
 * @brief Matches @p rawSymbol against known blocking `MPI_*` / `PMPI_*` routines.
 * @param rawSymbol Demangled frame function string (with optional C++ parameter list).
 * @return Matched blocking MPI primitive name, or empty string if non-blocking.
 */
QString matchBlockingPrimitive(const QString& rawSymbol) {
  for (const QString& bFunc : blockingMpiPrimitives()) {
    if (rawSymbol == bFunc || rawSymbol.startsWith(bFunc + QLatin1Char('('))) {
      return bFunc;
    }
  }
  return QString();
}

}  // namespace

/**
 * @brief Connects rank state transitions, raw MI stack replies, and `stackTraceUpdated` on @p coordinator.
 * @param coordinator Pointer to the multi-rank GDB coordinator backend.
 * @param parent Optional QObject parent.
 */
DeadlockAnalyzer::DeadlockAnalyzer(gridlock::GdbRankCoordinator* coordinator,
                                   QObject* parent)
    : DeadlockAnalyzer(static_cast<::IBackendCoordinator*>(coordinator), parent) {}

/**
 * @brief Connects live `stackTraceUpdated` and engine-specific state lifecycle signals from @p coordinator.
 * @param coordinator Polymorphic `IBackendCoordinator` (`GdbRankCoordinator` or `DapCoordinator`).
 * @param parent Optional QObject parent.
 */
DeadlockAnalyzer::DeadlockAnalyzer(::IBackendCoordinator* coordinator,
                                   QObject* parent)
    : QObject(parent),
      m_backend(coordinator) {
  if (!m_backend) return;

  // Ingest live 64-frame backtraces emitted whenever any GDB or LLDB-DAP rank stops.
  connect(m_backend.data(), &::IBackendCoordinator::stackTraceUpdated, this,
          &DeadlockAnalyzer::updateRankBacktrace);

  // Subscribe to GDB per-rank state changes or DAP session state transitions.
  if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_backend.data())) {
    connect(gdb, &gridlock::GdbRankCoordinator::rankStateChanged,
            this, &DeadlockAnalyzer::onRankStateChanged);
  } else if (auto* dap = dynamic_cast<DapCoordinator*>(m_backend.data())) {
    // Clear cached rank stalls when a DAP session resumes execution or disconnects.
    connect(dap, &DapCoordinator::stateChanged, this, [this](SessionState st) {
      if (st == SessionState::Running || st == SessionState::Disconnected) reset();
    });
  }
}

bool DeadlockAnalyzer::isFinalizeFrame(const QString& rawSymbol) {
  const QString sym = rawSymbol.trimmed();
  static const QStringList kFinalizeSyms = {
      QStringLiteral("mpi_finalize"),
      QStringLiteral("mpi_finalize_"),
      QStringLiteral("mpi_finalize__"),
      QStringLiteral("pmpi_finalize"),
      QStringLiteral("pmpi_finalize_"),
      QStringLiteral("pmpi_finalize__"),
      QStringLiteral("ompi_mpi_finalize"),
      QStringLiteral("mpir_finalize"),
      QStringLiteral("mpi_finalized"),
      QStringLiteral("pmpi_finalized"),
  };
  const QString lower = sym.toLower();
  for (const QString& fn : kFinalizeSyms) {
    if (lower == fn || lower.startsWith(fn + QLatin1Char('(')) || lower.startsWith(fn + QLatin1Char('@'))) {
      return true;
    }
  }
  return false;
}

bool DeadlockAnalyzer::hasFinalizeFrame(const QVector<StackFrameEntry>& frames) {
  for (const auto& frame : frames) {
    if (isFinalizeFrame(frame.function)) return true;
  }
  return false;
}

bool DeadlockAnalyzer::isSystemRuntimeFrame(const StackFrameEntry& frame) {
  const QString fn = frame.function.trimmed().toLower();
  if (fn.startsWith(QLatin1String("mpi_")) || fn.startsWith(QLatin1String("pmpi_")) ||
      fn.startsWith(QLatin1String("ompi_")) || fn.startsWith(QLatin1String("mpir_")) ||
      fn.startsWith(QLatin1String("opal_")) || fn.startsWith(QLatin1String("ucp_")) ||
      fn.startsWith(QLatin1String("fi_")) || fn == QLatin1String("poll") ||
      fn == QLatin1String("__poll") || fn == QLatin1String("epoll_wait") ||
      fn == QLatin1String("sched_yield") || fn == QLatin1String("??")) {
    return true;
  }
  const QString f = frame.file.trimmed();
  if (f.isEmpty() || frame.line <= 0) return true;
  if (f.startsWith(QLatin1String("/lib/")) || f.startsWith(QLatin1String("/lib64/")) ||
      f.startsWith(QLatin1String("/usr/lib")) || f.startsWith(QLatin1String("/usr/include")) ||
      f.contains(QLatin1String("libmpi")) || f.contains(QLatin1String("libc.so")) ||
      f.contains(QLatin1String("libopen-pal")) || f.contains(QLatin1String("libucp")) ||
      f.contains(QLatin1String("libfabric"))) {
    return true;
  }
  return false;
}

std::optional<StackFrameEntry> DeadlockAnalyzer::findFinalizeUserAnchorFrame(
    const QVector<StackFrameEntry>& frames) {
  int finalizeIdx = -1;
  for (int i = 0; i < frames.size(); ++i) {
    if (isFinalizeFrame(frames.at(i).function)) {
      finalizeIdx = i;
      break;
    }
  }
  const int startIdx = (finalizeIdx >= 0) ? (finalizeIdx + 1) : 0;
  for (int i = startIdx; i < frames.size(); ++i) {
    if (!isSystemRuntimeFrame(frames.at(i))) {
      return frames.at(i);
    }
  }
  // Fallback: any frame with a non-empty file and line > 0 below finalizeIdx.
  for (int i = startIdx; i < frames.size(); ++i) {
    if (!frames.at(i).file.isEmpty() && frames.at(i).line > 0) {
      return frames.at(i);
    }
  }
  return std::nullopt;
}

QVector<int> DeadlockAnalyzer::canonicalizeCycle(const QVector<int>& ranks) {
  if (ranks.size() <= 1) return ranks;
  int minIdx = 0;
  for (int i = 1; i < ranks.size(); ++i) {
    if (ranks[i] < ranks[minIdx]) minIdx = i;
  }
  QVector<int> rotated;
  rotated.reserve(ranks.size());
  for (int i = 0; i < ranks.size(); ++i) {
    rotated.append(ranks[(minIdx + i) % ranks.size()]);
  }
  return rotated;
}

QString DeadlockAnalyzer::canonicalCycleSignature(const QVector<int>& ranks, const QString& kindTag) {
  const QVector<int> canon = canonicalizeCycle(ranks);
  QStringList parts;
  parts.reserve(canon.size());
  for (int r : canon) parts.append(QString::number(r));
  return kindTag + QLatin1Char(':') + parts.join(QLatin1Char(','));
}

QVector<QVector<int>> DeadlockAnalyzer::analyzeWaitGraph(const QHash<int, int>& waitForEdges) {
  QVector<QVector<int>> uniqueCycles;
  QSet<QString> seenPassSignatures;
  // Standard O(V + E) 3-color cycle extraction (0 = unvisited, 1 = on path, 2 = done).
  QHash<int, int> color;
  QVector<int> path;
  QHash<int, int> posInPath;

  QList<int> sortedStarts = waitForEdges.keys();
  std::sort(sortedStarts.begin(), sortedStarts.end());
  for (const int start : sortedStarts) {
    if (color.value(start, 0) != 0) continue;
    path.clear();
    posInPath.clear();
    int cur = start;
    while (waitForEdges.contains(cur) && color.value(cur, 0) == 0) {
      color.insert(cur, 1);
      posInPath.insert(cur, path.size());
      path.append(cur);
      cur = waitForEdges.value(cur);
    }
    if (color.value(cur, 0) == 1 && posInPath.contains(cur)) {
      const int cycStart = posInPath.value(cur);
      QVector<int> rawCycle;
      rawCycle.reserve(path.size() - cycStart);
      for (int i = cycStart; i < path.size(); ++i) rawCycle.append(path[i]);
      const QVector<int> canon = canonicalizeCycle(rawCycle);
      const QString sig = canonicalCycleSignature(canon, QStringLiteral("GRAPH_CYCLE"));
      if (!seenPassSignatures.contains(sig)) {
        seenPassSignatures.insert(sig);
        uniqueCycles.append(canon);
        if (!m_emittedCycleSignatures.contains(sig)) {
          m_emittedCycleSignatures.insert(sig);
          QStringList preview;
          const int showN = std::min<int>(8, canon.size());
          for (int i = 0; i < showN; ++i) preview.append(QStringLiteral("Rank %1").arg(canon[i]));
          const QString suffix = (canon.size() > showN)
                                     ? QStringLiteral(" -> ... (%1 ranks total)").arg(canon.size())
                                     : QStringLiteral(" -> Rank %1").arg(canon.first());
          const QString summary = QStringLiteral("Wait-For Cycle (%1 ranks): %2%3")
                                      .arg(canon.size())
                                      .arg(preview.join(QStringLiteral(" -> ")), suffix);
          setLastDiagnosticAlert(summary);
          emit waitCycleDetected(canon, summary);
        }
      }
    }
    for (int node : path) color.insert(node, 2);
  }
  return uniqueCycles;
}

gridlock::core::hpc::OmpConcurrencyReport DeadlockAnalyzer::analyzeOpenMpConcurrency(
    const gridlock::core::hpc::OmpdSnapshot& snapshot,
    const QVector<gridlock::core::hpc::OmpLockRecord>& extraLocks,
    const QHash<int, QVector<StackFrameEntry>>& perThreadStacks) {
  const gridlock::core::hpc::OmpConcurrencyReport report =
      gridlock::core::hpc::OmpConcurrencyAnalyzer::analyze(snapshot, extraLocks, perThreadStacks);
  m_lastOmpReport = report;
  const QPointer<DeadlockAnalyzer> self(this);
  for (const auto& finding : report.deadlocks) {
    if (!self) break;
    if (!finding.canonicalSignature.isEmpty() && m_emittedOmpDeadlockSignatures.contains(finding.canonicalSignature)) {
      continue;
    }
    if (!finding.canonicalSignature.isEmpty()) {
      m_emittedOmpDeadlockSignatures.insert(finding.canonicalSignature);
    }
    setLastDiagnosticAlert(finding.summary);
    if (!self) break;
    emit openMpDeadlockDetected(finding);
  }
  return report;
}

/**
 * @brief Clears all tracked rank stall descriptors and resets diagnostic alerts.
 */
void DeadlockAnalyzer::reset() {
  const QList<int> prevRanks = m_activeBlockedRanks.keys();
  m_activeBlockedRanks.clear();
  m_finalizingRanks.clear();
  m_finalizingAnchorFrames.clear();
  m_lastEmittedRankState.clear();
  m_lastEmittedFinalizingState.clear();
  m_emittedCycleSignatures.clear();
  m_emittedOmpDeadlockSignatures.clear();
  m_lastOmpReport = {};
  m_lastDivergenceSignature.clear();
  setLastDiagnosticAlert(QString());
  for (int r : prevRanks) emit rankCleared(r);
}

/**
 * @brief Requests tokenized stack unwinding when @p rankId stops, or clears deadlock status when running.
 * @param rankId Zero-based MPI rank index.
 * @param state Updated operational state snapshot for @p rankId.
 */
void DeadlockAnalyzer::onRankStateChanged(int rankId,
                                          const gridlock::RankState& state) {
  switch (state.executionState()) {
    case gridlock::RankExecutionState::Stopped:
      if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_backend.data())) {
        gdb->requestStackAndThreads(rankId);
      }
      break;
    case gridlock::RankExecutionState::Running:
    case gridlock::RankExecutionState::Exited:
      // Remove resolved rank from active stall and finalizing maps and emit rankCleared.
      m_activeBlockedRanks.remove(rankId);
      m_finalizingRanks.remove(rankId);
      m_finalizingAnchorFrames.remove(rankId);
      m_lastEmittedRankState.remove(rankId);
      m_lastEmittedFinalizingState.remove(rankId);
      m_emittedCycleSignatures.clear();
      m_emittedOmpDeadlockSignatures.clear();
      m_lastOmpReport = {};
      m_lastDivergenceSignature.clear();
      emit rankCleared(rankId);
      break;
    default:
      break;
  }
}

/**
 * @brief Inspects live `StackFrameEntry` backtraces (frames `0..15`) for MPI_Finalize wait states, stalls, and collective divergence.
 * @param rankId Zero-based MPI rank index whose call stack was unwound.
 * @param frames Ordered stack frames (`0` = innermost active frame).
 */
void DeadlockAnalyzer::updateRankBacktrace(int rankId,
                                           const QVector<StackFrameEntry>& frames) {
  if (frames.isEmpty()) {
    m_activeBlockedRanks.remove(rankId);
    m_finalizingRanks.remove(rankId);
    m_finalizingAnchorFrames.remove(rankId);
    m_lastEmittedRankState.remove(rankId);
    m_lastEmittedFinalizingState.remove(rankId);
    m_emittedCycleSignatures.clear();
    m_lastDivergenceSignature.clear();
    emit rankCleared(rankId);
    return;
  }

  QString callerFile = frames.front().file;
  int callerLine = frames.front().line;

  // Pass 0: Detect MPI_Finalize wait-state frames across the full backtrace before generic blocking
  // primitives so deep libc/libopen-pal/libmpi finalize stacks never misreport as user deadlocks.
  int finalizeIdx = -1;
  for (int i = 0; i < frames.size(); ++i) {
    if (isFinalizeFrame(frames.at(i).function)) {
      finalizeIdx = i;
      break;
    }
  }
  bool finalizingBySource = false;
  if (finalizeIdx < 0 && !callerFile.isEmpty() && callerLine > 0 &&
      frames.front().function == QLatin1String("??")) {
    QFile file(callerFile);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
      QTextStream in(&file);
      for (int cur = 1; !in.atEnd(); ++cur) {
        const QString lineCode = in.readLine();
        if (cur == callerLine) {
          finalizingBySource = lineCode.contains(QStringLiteral("MPI_Finalize"));
          break;
        }
      }
    }
  }
  if (finalizeIdx >= 0 || finalizingBySource) {
    const auto anchor = findFinalizeUserAnchorFrame(frames);
    if (anchor.has_value()) {
      callerFile = anchor->file;
      callerLine = anchor->line;
      m_finalizingAnchorFrames.insert(rankId, *anchor);
    } else {
      m_finalizingAnchorFrames.remove(rankId);
    }
    const bool wasBlocked = (m_activeBlockedRanks.remove(rankId) > 0);
    DeadlockInfo finInfo;
    finInfo.rankId = rankId;
    finInfo.blockedFunction = QStringLiteral("MPI_Finalize");
    finInfo.file = callerFile;
    finInfo.line = callerLine;
    finInfo.reason = QStringLiteral("Waiting inside MPI_Finalize");
    m_finalizingRanks[rankId] = finInfo;

    const QString finKey = QStringLiteral("FIN|%1|%2").arg(callerFile).arg(callerLine);
    if (m_lastEmittedFinalizingState.value(rankId) != finKey) {
      m_lastEmittedFinalizingState.insert(rankId, finKey);
      emit rankFinalizingDetected(rankId, QStringLiteral("MPI_Finalize"), callerFile, callerLine);
    }
    if (wasBlocked) {
      m_lastEmittedRankState.remove(rankId);
      m_emittedCycleSignatures.clear();
      emit rankCleared(rankId);
    }
    evaluateClusterStalls(rankId);
    return;
  }

  m_finalizingRanks.remove(rankId);
  m_lastEmittedFinalizingState.remove(rankId);

  QString detectedFunc;
  // Pass 1: Scan innermost 8 frames for an active blocking MPI/PMPI symbol and user caller site.
  const int maxDepth = std::min<int>(8, frames.size());
  for (int i = 0; i < maxDepth; ++i) {
    const QString matched = matchBlockingPrimitive(frames.at(i).function);
    if (!matched.isEmpty() && detectedFunc.isEmpty()) {
      detectedFunc = matched;
    }
    // Prefer the first user-code caller frame outside libmpi so double-clicking jumps to user C++ source.
    if (!detectedFunc.isEmpty() && !frames.at(i).file.isEmpty() && frames.at(i).line > 0) {
      callerFile = frames.at(i).file;
      callerLine = frames.at(i).line;
      if (!frames.at(i).function.startsWith(QLatin1String("MPI_")) &&
          !frames.at(i).function.startsWith(QLatin1String("PMPI_"))) {
        break;
      }
    }
  }

  // Pass 2 (Fallback): Inspect source line at frame 0 when binary symbols are stripped (`??`).
  if (detectedFunc.isEmpty() && !callerFile.isEmpty() && callerLine > 0 &&
      frames.front().function == QLatin1String("??")) {
    QFile file(callerFile);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
      QTextStream in(&file);
      for (int cur = 1; !in.atEnd(); ++cur) {
        const QString lineCode = in.readLine();
        if (cur == callerLine) {
          for (const QString& bFunc : blockingMpiPrimitives()) {
            if (lineCode.contains(bFunc)) {
              detectedFunc = bFunc;
              break;
            }
          }
          break;
        }
      }
    }
  }

  // Clear any prior stall alert if the rank paused outside all blocking MPI routines.
  if (detectedFunc.isEmpty()) {
    if (m_activeBlockedRanks.remove(rankId) > 0) {
      m_lastEmittedRankState.remove(rankId);
      m_emittedCycleSignatures.clear();
      emit rankCleared(rankId);
    }
    return;
  }

  // Record this rank's active blocking MPI primitive and evaluate multi-rank cycle/divergence state.
  DeadlockInfo info;
  info.rankId = rankId;
  info.blockedFunction = detectedFunc;
  info.file = callerFile;
  info.line = callerLine;
  m_activeBlockedRanks[rankId] = info;
  evaluateClusterStalls(rankId);
}

/**
 * @brief Detects cross-rank collective call divergence (`MPI_Bcast` vs `MPI_Barrier` / `MPI_Finalize`) and P2P wait cycles.
 * @param updatedRankId Most recently updated MPI rank index.
 */
void DeadlockAnalyzer::evaluateClusterStalls(int updatedRankId) {
  static constexpr int kMaxPreviewRanks = 8;
  QSet<QString> distinctCollectives;
  QStringList rankSummaries;
  rankSummaries.reserve(kMaxPreviewRanks);
  int p2pWaitCount = 0;

  // Inspect currently paused ranks stalled inside blocking MPI primitives (bounded summary preview).
  for (auto it = m_activeBlockedRanks.constBegin(); it != m_activeBlockedRanks.constEnd(); ++it) {
    const QString& fn = it.value().blockedFunction;
    if (rankSummaries.size() < kMaxPreviewRanks) {
      rankSummaries.append(QStringLiteral("Rank %1 in %2").arg(it.key()).arg(fn));
    }
    if (isCollectivePrimitive(fn)) {
      distinctCollectives.insert(canonicalMpiName(fn));
    } else {
      ++p2pWaitCount;
    }
  }

  // Genuine collective divergence: one or more ranks reached MPI_Finalize while peer(s) remain
  // blocked inside a non-finalize collective (e.g. MPI_Bcast / MPI_Barrier) that finalizing ranks skipped.
  const bool finalizeVsCollective = (!m_finalizingRanks.isEmpty() && !distinctCollectives.isEmpty());
  if (finalizeVsCollective) {
    distinctCollectives.insert(QStringLiteral("MPI_Finalize"));
    for (auto it = m_finalizingRanks.constBegin(); it != m_finalizingRanks.constEnd(); ++it) {
      if (rankSummaries.size() < kMaxPreviewRanks) {
        rankSummaries.append(QStringLiteral("Rank %1 in MPI_Finalize").arg(it.key()));
      }
    }
  }

  // Ranks parked in MPI_Finalize with no non-finalize collective mismatch are normal wait states, never deadlocks.
  if (m_activeBlockedRanks.isEmpty()) {
    return;
  }

  const int totalBlocked = m_activeBlockedRanks.size() + (finalizeVsCollective ? m_finalizingRanks.size() : 0);
  const QString overflowSuffix =
      (totalBlocked > kMaxPreviewRanks)
          ? QStringLiteral(" (+%1 more)").arg(totalBlocked - kMaxPreviewRanks)
          : QString();

  const bool hasCollectiveMismatch =
      finalizeVsCollective ||
      (distinctCollectives.size() >= 2) ||
      (distinctCollectives.size() == 1 && p2pWaitCount >= 1 && totalBlocked >= 2);
  const bool hasWaitCycle = (!hasCollectiveMismatch && p2pWaitCount >= 2);

  auto emitIfRankStateChanged = [this](DeadlockInfo& entry, const QString& stallTag) {
    const QString stateKey = QStringLiteral("%1|%2|%3|%4")
                                 .arg(stallTag, entry.blockedFunction)
                                 .arg(entry.isCollectiveMismatch ? 1 : 0)
                                 .arg(entry.line);
    if (m_lastEmittedRankState.value(entry.rankId) == stateKey) return;
    m_lastEmittedRankState.insert(entry.rankId, stateKey);
    emit deadlockDetected(entry);
  };

  if (hasCollectiveMismatch) {
    setLastDiagnosticAlert(QStringLiteral("Collective Divergence: %1%2")
                               .arg(rankSummaries.join(QStringLiteral(" vs ")), overflowSuffix));
    QStringList sortedCollectives = distinctCollectives.values();
    std::sort(sortedCollectives.begin(), sortedCollectives.end());
    const QString divSig = QStringLiteral("COLL:%1:%2").arg(sortedCollectives.join(QLatin1Char(','))).arg(p2pWaitCount > 0 ? 1 : 0);
    if (m_lastDivergenceSignature != divSig) {
      m_lastDivergenceSignature = divSig;
      emit collectiveDivergenceDetected(m_lastDiagnosticAlert);
    }
    // Emit only for ranks whose stall state actually changed (O(R) total instead of O(R^2)).
    for (auto it = m_activeBlockedRanks.begin(); it != m_activeBlockedRanks.end(); ++it) {
      it.value().isCollectiveMismatch = true;
      it.value().reason = m_lastDiagnosticAlert;
      emitIfRankStateChanged(it.value(), QStringLiteral("COLL"));
    }
    if (finalizeVsCollective) {
      for (auto it = m_finalizingRanks.begin(); it != m_finalizingRanks.end(); ++it) {
        it.value().isCollectiveMismatch = true;
        it.value().reason = m_lastDiagnosticAlert;
        emitIfRankStateChanged(it.value(), QStringLiteral("COLL_FIN"));
      }
    }
    return;
  }

  if (hasWaitCycle) {
    setLastDiagnosticAlert(QStringLiteral("Wait-For Cycle Stall: %1%2")
                               .arg(rankSummaries.join(QStringLiteral(", ")), overflowSuffix));
    for (auto it = m_activeBlockedRanks.begin(); it != m_activeBlockedRanks.end(); ++it) {
      it.value().isCollectiveMismatch = false;
      it.value().reason = m_lastDiagnosticAlert;
      emitIfRankStateChanged(it.value(), QStringLiteral("CYCLE"));
    }
    return;
  }

  // Single-rank blocking MPI call notification (preserving per-rank stall visibility).
  if (m_activeBlockedRanks.contains(updatedRankId)) {
    DeadlockInfo& single = m_activeBlockedRanks[updatedRankId];
    single.isCollectiveMismatch = false;
    single.reason = QStringLiteral("Blocked in %1").arg(single.blockedFunction);
    setLastDiagnosticAlert(single.reason);
    emitIfRankStateChanged(single, QStringLiteral("SINGLE"));
  }
}

void DeadlockAnalyzer::setLastDiagnosticAlert(const QString& alert) {
  if (m_lastDiagnosticAlert == alert) return;
  m_lastDiagnosticAlert = alert;
  emit lastDiagnosticAlertChanged(m_lastDiagnosticAlert);
}

}  // namespace gridlock::core
