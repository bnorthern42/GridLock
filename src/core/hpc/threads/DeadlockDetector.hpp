/**
 * @file DeadlockDetector.hpp
 * @brief Live wait-for cycle detector and AB-BA lock-order inversion analyzer.
 */

#pragma once

#include "OsThreadTypes.hpp"

#include <QHash>
#include <QSet>
#include <QVector>

#include <cstdint>
#include <utility>

namespace gridlock::core::hpc::threads {

/**
 * @class DeadlockDetector
 * @brief Detects active mutex wait-for cycles via DFS color-marking and flags AB-BA lock inversions.
 */
class DeadlockDetector {
 public:
  /** @brief Clears all recorded lock-order history and inversion warnings. */
  void clear();

  /**
   * @brief Records a lock acquisition while `heldMutexes` are already held by `tid`,
   *        flagging any newly observed AB-BA lock-order inversion.
   */
  void recordLockAcquisition(int rank, int64_t tid,
                             const QVector<uint64_t>& heldMutexes,
                             uint64_t acquiredMutex);

  /** @brief Runs DFS 3-color cycle detection on the current thread->mutex->owner wait-for graph. */
  [[nodiscard]] static QVector<DeadlockCycle> detectCycles(
      const QVector<OsThreadRecord>& threads,
      const QVector<MutexContentionRecord>& mutexes,
      uint64_t nowNs = 0ULL);

  /** @brief Returns all observed AB-BA lock-order inversions. */
  [[nodiscard]] QVector<LockOrderInversion> inversions() const { return m_inversions; }

 private:
  struct LockEdgeKey {
    int rank = 0;
    uint64_t fromMutex = 0ULL;
    uint64_t toMutex = 0ULL;
    bool operator==(const LockEdgeKey& o) const noexcept {
      return rank == o.rank && fromMutex == o.fromMutex && toMutex == o.toMutex;
    }
  };

  friend size_t qHash(const LockEdgeKey& k, size_t seed) noexcept {
    size_t h = ::qHash(k.rank, seed);
    h = ::qHash(k.fromMutex, h ^ 0x9e3779b97f4a7c15ULL);
    h = ::qHash(k.toMutex, h ^ 0xbf58476d1ce4e5b9ULL);
    return h;
  }

  QHash<LockEdgeKey, int64_t> m_lockOrderEdges;
  QSet<LockEdgeKey> m_reportedInversions;
  QVector<LockOrderInversion> m_inversions;
};

}  // namespace gridlock::core::hpc::threads
