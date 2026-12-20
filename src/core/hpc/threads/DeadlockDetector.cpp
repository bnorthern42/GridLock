/**
 * @file DeadlockDetector.cpp
 * @brief Implementation of DFS wait-for deadlock cycle detection and AB-BA lock-order tracking.
 */

#include "DeadlockDetector.hpp"

#include <QMap>

#include <algorithm>

namespace gridlock::core::hpc::threads {

namespace {

QString formatHexAddr(uint64_t addr) {
  return QStringLiteral("0x%1").arg(addr, 0, 16);
}

QString formatCycleSummary(const QVector<int64_t>& tids, const QVector<uint64_t>& mutexes,
                           const QHash<uint64_t, QString>& mutexNames) {
  QStringList parts;
  for (int i = 0; i < tids.size(); ++i) {
    parts << QStringLiteral("T%1").arg(tids[i]);
    if (i < mutexes.size()) {
      const QString mName = mutexNames.value(mutexes[i]);
      parts << (mName.isEmpty() ? formatHexAddr(mutexes[i]) : mName);
    }
  }
  if (!tids.isEmpty()) {
    parts << QStringLiteral("T%1").arg(tids.first());
  }
  return parts.join(QStringLiteral(" -> "));
}

}  // namespace

void DeadlockDetector::clear() {
  m_lockOrderEdges.clear();
  m_reportedInversions.clear();
  m_inversions.clear();
}

void DeadlockDetector::recordLockAcquisition(int rank, int64_t tid,
                                             const QVector<uint64_t>& heldMutexes,
                                             uint64_t acquiredMutex) {
  if (acquiredMutex == 0ULL || heldMutexes.isEmpty()) return;
  for (uint64_t held : heldMutexes) {
    if (held == 0ULL || held == acquiredMutex) continue;
    const LockEdgeKey fwd{rank, held, acquiredMutex};
    if (!m_lockOrderEdges.contains(fwd)) {
      m_lockOrderEdges.insert(fwd, tid);
    }
    const LockEdgeKey rev{rank, acquiredMutex, held};
    if (m_lockOrderEdges.contains(rev)) {
      const uint64_t lo = (std::min)(held, acquiredMutex);
      const uint64_t hi = (std::max)(held, acquiredMutex);
      const LockEdgeKey canon{rank, lo, hi};
      if (!m_reportedInversions.contains(canon)) {
        m_reportedInversions.insert(canon);
        LockOrderInversion inv;
        inv.rank = rank;
        inv.mutexA = lo;
        inv.mutexB = hi;
        inv.firstObservedTid = m_lockOrderEdges.value(rev);
        inv.invertedTid = tid;
        inv.summary = QStringLiteral("Lock-order inversion (AB-BA) on rank %1: %2 <-> %3 (T%4 vs T%5)")
                          .arg(rank)
                          .arg(formatHexAddr(lo), formatHexAddr(hi))
                          .arg(inv.firstObservedTid)
                          .arg(inv.invertedTid);
        m_inversions.append(inv);
      }
    }
  }
}

QVector<DeadlockCycle> DeadlockDetector::detectCycles(
    const QVector<OsThreadRecord>& threads,
    const QVector<MutexContentionRecord>& mutexes,
    uint64_t nowNs) {
  QVector<DeadlockCycle> cycles;
  QMap<int, QHash<uint64_t, int64_t>> ownerByRank;
  QMap<int, QHash<uint64_t, QString>> nameByRank;
  for (const auto& m : mutexes) {
    if (m.mutexAddr == 0ULL) continue;
    if (m.ownerTid > 0) ownerByRank[m.rank].insert(m.mutexAddr, m.ownerTid);
    if (!m.name.isEmpty()) nameByRank[m.rank].insert(m.mutexAddr, m.name);
  }

  // Group waiting threads per rank (each thread waits on at most one mutex).
  struct WaitEdge {
    int64_t nextTid = 0;
    uint64_t mutexAddr = 0ULL;
    uint64_t waitStartNs = 0ULL;
  };
  QMap<int, QHash<int64_t, WaitEdge>> waitGraphByRank;
  for (const auto& th : threads) {
    if (th.osTid <= 0 || th.state != OsThreadState::BlockedOnMutex || th.waitingOnMutex == 0ULL) {
      continue;
    }
    const int64_t owner = ownerByRank[th.rank].value(th.waitingOnMutex, 0);
    if (owner <= 0) continue;
    waitGraphByRank[th.rank].insert(th.osTid, WaitEdge{owner, th.waitingOnMutex, th.waitStartNs});
  }

  for (auto rankIt = waitGraphByRank.cbegin(); rankIt != waitGraphByRank.cend(); ++rankIt) {
    const int rank = rankIt.key();
    const auto& graph = rankIt.value();
    const auto& names = nameByRank[rank];

    // 0 = White (unvisited), 1 = Gray (in current DFS stack), 2 = Black (fully explored).
    QHash<int64_t, int> color;
    QSet<QString> seenCanonicalKeys;
    QList<int64_t> nodes = graph.keys();
    std::sort(nodes.begin(), nodes.end());

    for (int64_t startTid : nodes) {
      if (color.value(startTid, 0) != 0) continue;
      QVector<int64_t> pathTids;
      QVector<uint64_t> pathMutexes;
      QHash<int64_t, int> posInPath;

      int64_t curr = startTid;
      while (curr > 0 && color.value(curr, 0) == 0) {
        color.insert(curr, 1);
        posInPath.insert(curr, pathTids.size());
        pathTids.append(curr);

        const auto edgeIt = graph.constFind(curr);
        if (edgeIt == graph.constEnd()) break;
        const WaitEdge& edge = edgeIt.value();
        pathMutexes.append(edge.mutexAddr);
        const int64_t next = edge.nextTid;

        if (color.value(next, 0) == 1) {
          // Found a cycle starting at posInPath[next].
          const int cycStart = posInPath.value(next, 0);
          QVector<int64_t> cycTids;
          QVector<uint64_t> cycMutexes;
          uint64_t maxWait = 0ULL;
          for (int i = cycStart; i < pathTids.size(); ++i) {
            const int64_t tid = pathTids[i];
            cycTids.append(tid);
            cycMutexes.append(pathMutexes[i]);
            const uint64_t ws = graph.value(tid).waitStartNs;
            if (nowNs > ws && ws > 0ULL) {
              maxWait = (std::max)(maxWait, nowNs - ws);
            }
          }
          // Rotate cycle so smallest TID is first for deterministic deduplication.
          int minIdx = 0;
          for (int i = 1; i < cycTids.size(); ++i) {
            if (cycTids[i] < cycTids[minIdx]) minIdx = i;
          }
          QVector<int64_t> rotTids;
          QVector<uint64_t> rotMutexes;
          QStringList keyParts;
          for (int i = 0; i < cycTids.size(); ++i) {
            const int idx = (minIdx + i) % cycTids.size();
            rotTids.append(cycTids[idx]);
            rotMutexes.append(cycMutexes[idx]);
            keyParts << QString::number(cycTids[idx]);
          }
          const QString canonKey = keyParts.join(QLatin1Char(','));
          if (!seenCanonicalKeys.contains(canonKey)) {
            seenCanonicalKeys.insert(canonKey);
            DeadlockCycle c;
            c.rank = rank;
            c.threadTids = rotTids;
            c.mutexAddrs = rotMutexes;
            c.maxWaitNs = maxWait;
            c.summary = formatCycleSummary(rotTids, rotMutexes, names);
            cycles.append(c);
          }
          break;
        }
        curr = next;
      }
      for (int64_t visited : pathTids) {
        color.insert(visited, 2);
      }
    }
  }
  return cycles;
}

}  // namespace gridlock::core::hpc::threads
