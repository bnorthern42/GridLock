/**
 * @file OsThreadTracker.hpp
 * @brief Unified 1:1 OS kernel thread, mutex, and condvar contention tracker.
 */

#pragma once

#include "DeadlockDetector.hpp"
#include "OsThreadTypes.hpp"
#include "../IBackendCoordinator.hpp"

#include <QHash>
#include <QString>
#include <QVector>

#include <cstdint>

namespace gridlock::core::hpc::threads {

/**
 * @class OsThreadTracker
 * @brief Merges libgridlock_pthread LD_PRELOAD streams and debugger thread snapshots into
 *        a live per-(rank, osTid) view with wait-for deadlock and lock-inversion analysis.
 */
class OsThreadTracker {
 public:
  /** @brief Resets all tracked threads, mutexes, condvars, and deadlock history. */
  void clear();

  /** @brief Parses a single line emitted by libgridlock_pthread.so. Returns true if valid. */
  bool ingestTraceLine(const QString& line);

  /**
   * @brief Incrementally reads newly appended trace lines from `traceFilePath` starting at `*offsetInOut`.
   * @return Number of valid events ingested.
   */
  int pollTraceFile(const QString& traceFilePath, qint64* offsetInOut);

  /** @brief Merges a debugger `-thread-info` / LLDB-DAP thread snapshot for `rank`. */
  void ingestDebuggerThreads(int rank, const QVector<ThreadEntry>& threads);

  /** @brief Returns all tracked OS threads sorted by (rank, osTid). */
  [[nodiscard]] QVector<OsThreadRecord> threads() const;

  /** @brief Returns all tracked mutexes sorted by contention severity (contentionCount, totalWaitNs). */
  [[nodiscard]] QVector<MutexContentionRecord> mutexes() const;

  /** @brief Returns all tracked condvars sorted by total wait duration descending. */
  [[nodiscard]] QVector<CondvarContentionRecord> condvars() const;

  /** @brief Detects active wait-for deadlock cycles across all tracked threads and mutexes. */
  [[nodiscard]] QVector<DeadlockCycle> detectDeadlockCycles() const;

  /** @brief Returns all observed AB-BA lock-order inversion warnings. */
  [[nodiscard]] QVector<LockOrderInversion> lockOrderInversions() const {
    return m_deadlockDetector.inversions();
  }

  /** @brief Returns the latest monotonic event timestamp observed in nanoseconds. */
  [[nodiscard]] uint64_t latestTimestampNs() const noexcept { return m_latestTsNs; }

  /** @brief Resolves the path to `libgridlock_pthread.so` from env, builddir, or install dirs. */
  [[nodiscard]] static QString resolvePthreadLibraryPath();

 private:
  struct ThreadKey {
    int rank = 0;
    int64_t osTid = 0;
    bool operator==(const ThreadKey& o) const noexcept {
      return rank == o.rank && osTid == o.osTid;
    }
  };
  friend size_t qHash(const ThreadKey& k, size_t seed) noexcept {
    return ::qHash(k.osTid, ::qHash(k.rank, seed) ^ 0x9e3779b97f4a7c15ULL);
  }

  struct ObjKey {
    int rank = 0;
    uint64_t addr = 0ULL;
    bool operator==(const ObjKey& o) const noexcept {
      return rank == o.rank && addr == o.addr;
    }
  };
  friend size_t qHash(const ObjKey& k, size_t seed) noexcept {
    return ::qHash(k.addr, ::qHash(k.rank, seed) ^ 0xbf58476d1ce4e5b9ULL);
  }

  OsThreadRecord& ensureThread(int rank, int64_t osTid);
  MutexContentionRecord& ensureMutex(int rank, uint64_t addr);
  CondvarContentionRecord& ensureCondvar(int rank, uint64_t addr);

  QHash<ThreadKey, OsThreadRecord> m_threads;
  QHash<ObjKey, MutexContentionRecord> m_mutexes;
  QHash<ObjKey, CondvarContentionRecord> m_condvars;
  QHash<ObjKey, int64_t> m_pthreadToTid;
  DeadlockDetector m_deadlockDetector;
  uint64_t m_latestTsNs = 0ULL;
};

}  // namespace gridlock::core::hpc::threads
