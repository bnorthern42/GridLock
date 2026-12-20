/**
 * @file OsThreadTypes.hpp
 * @brief Data types for 1:1 OS kernel thread tracking, lock contention, and deadlock analysis.
 */

#pragma once

#include <QString>
#include <QVector>

#include <cstdint>

namespace gridlock::core::hpc::threads {

/** @brief Lifecycle and blocking state for a tracked 1:1 OS thread. */
enum class OsThreadState {
  Created,
  Running,
  BlockedOnMutex,
  WaitingOnCondvar,
  Joined,
  Detached,
  Exited
};

/** @brief Converts OsThreadState into a concise display label. */
[[nodiscard]] inline QString osThreadStateLabel(OsThreadState state) {
  switch (state) {
    case OsThreadState::Created: return QStringLiteral("Created");
    case OsThreadState::Running: return QStringLiteral("Running");
    case OsThreadState::BlockedOnMutex: return QStringLiteral("Blocked (Mutex)");
    case OsThreadState::WaitingOnCondvar: return QStringLiteral("Waiting (Condvar)");
    case OsThreadState::Joined: return QStringLiteral("Joined");
    case OsThreadState::Detached: return QStringLiteral("Detached");
    case OsThreadState::Exited: return QStringLiteral("Exited");
  }
  return QStringLiteral("Running");
}

/** @brief Unified per-(rank, osTid) thread record merging LD_PRELOAD and debugger snapshots. */
struct OsThreadRecord {
  int rank = 0;
  int64_t osTid = 0;
  uint64_t pthreadId = 0ULL;
  int64_t parentTid = 0;
  int debuggerThreadId = 0;
  QString name;
  OsThreadState state = OsThreadState::Running;
  QString frameFunction;
  QString frameFile;
  int frameLine = 0;
  QVector<uint64_t> heldMutexes;
  uint64_t waitingOnMutex = 0ULL;
  uint64_t waitingOnCondvar = 0ULL;
  uint64_t waitStartNs = 0ULL;
  uint64_t createdTsNs = 0ULL;
  uint64_t exitedTsNs = 0ULL;
};

/** @brief Aggregated ownership and contention metrics for a tracked pthread_mutex_t. */
struct MutexContentionRecord {
  int rank = 0;
  uint64_t mutexAddr = 0ULL;
  QString name;
  int64_t ownerTid = 0;
  uint64_t lockCount = 0ULL;
  uint64_t contentionCount = 0ULL;
  uint64_t totalWaitNs = 0ULL;
  uint64_t maxWaitNs = 0ULL;
  QVector<int64_t> waiters;
};

/** @brief Aggregated wait and wake metrics for a tracked pthread_cond_t. */
struct CondvarContentionRecord {
  int rank = 0;
  uint64_t condvarAddr = 0ULL;
  uint64_t associatedMutex = 0ULL;
  uint64_t waitCount = 0ULL;
  uint64_t signalCount = 0ULL;
  uint64_t broadcastCount = 0ULL;
  uint64_t totalWaitNs = 0ULL;
  uint64_t maxWaitNs = 0ULL;
  QVector<int64_t> activeWaiters;
};

/** @brief Active wait-for deadlock cycle detected across OS threads and mutexes. */
struct DeadlockCycle {
  int rank = 0;
  QVector<int64_t> threadTids;
  QVector<uint64_t> mutexAddrs;
  uint64_t maxWaitNs = 0ULL;
  QString summary;
};

/** @brief Observed AB-BA lock-order inversion warning (potential deadlock). */
struct LockOrderInversion {
  int rank = 0;
  uint64_t mutexA = 0ULL;
  uint64_t mutexB = 0ULL;
  int64_t firstObservedTid = 0;
  int64_t invertedTid = 0;
  QString summary;
};

}  // namespace gridlock::core::hpc::threads
