/// @file RankOutputRingBuffer.hpp
/// @brief Thread-safe bounded per-rank output ring buffer with lock-free cancellation backpressure.

#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <unordered_map>

#include <QString>
#include <QStringList>

namespace gridlock::core::utils {

/// @brief Bounded per-rank output ring buffer supporting concurrent producers and lock-free cancellation.
/// @par Memory Bound & Teardown
/// Caps retained stdout, stderr, and MI lines per MPI rank (`<= kDefaultMaxLinesPerRank`) so
/// 256-rank bursts remain bounded. `append()` checks `m_cancelled` with acquire ordering before
/// taking `m_mutex` so background rank-reader threads stop enqueuing immediately during teardown
/// or session cancellation.
class RankOutputRingBuffer {
 public:
  /// @brief Default maximum number of lines retained per MPI rank before oldest-line eviction begins.
  static constexpr int kDefaultMaxLinesPerRank = 2000;

  /// @brief Constructs a ring buffer retaining at most `maxLinesPerRank` lines per rank (falling back to `kDefaultMaxLinesPerRank` when non-positive).
  /// @param maxLinesPerRank Maximum retained lines per MPI rank.
  explicit RankOutputRingBuffer(int maxLinesPerRank = kDefaultMaxLinesPerRank)
      : m_maxLinesPerRank(maxLinesPerRank > 0 ? maxLinesPerRank : kDefaultMaxLinesPerRank) {}

  /// @brief Appends `line` to `rank`'s deque, evicting the oldest entry at capacity.
  /// @param rank Source MPI rank index.
  /// @param line Output line text to store.
  /// @returns False immediately if `cancel()` has been called; otherwise true.
  bool append(int rank, const QString& line) {
    if (m_cancelled.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cancelled.load(std::memory_order_relaxed)) return false;
    auto& q = m_ranks[rank];
    while (static_cast<int>(q.size()) >= m_maxLinesPerRank) {
      q.pop_front();
    }
    q.push_back(line);
    m_totalAppended.fetch_add(1, std::memory_order_relaxed);
    return true;
  }

  /// @brief Signals concurrent producer threads to stop appending immediately.
  void cancel() noexcept { m_cancelled.store(true, std::memory_order_release); }

  /// @brief Returns true once `cancel()` has been requested.
  bool isCancelled() const noexcept { return m_cancelled.load(std::memory_order_acquire); }

  /// @brief Clears all buffered per-rank lines and resets counters and cancellation.
  void reset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_ranks.clear();
    m_totalAppended.store(0, std::memory_order_relaxed);
    m_cancelled.store(false, std::memory_order_release);
  }

  /// @brief Returns the number of lines currently retained for `rank`.
  /// @param rank Target MPI rank index.
  /// @returns Retained line count for `rank`.
  int lineCountForRank(int rank) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_ranks.find(rank);
    return (it != m_ranks.end()) ? static_cast<int>(it->second.size()) : 0;
  }

  /// @brief Returns a thread-safe snapshot copy of retained lines for `rank`.
  /// @param rank Target MPI rank index.
  /// @returns Copy of retained output lines in FIFO order.
  QStringList linesForRank(int rank) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    QStringList out;
    const auto it = m_ranks.find(rank);
    if (it == m_ranks.end()) return out;
    out.reserve(static_cast<qsizetype>(it->second.size()));
    for (const QString& s : it->second) out.append(s);
    return out;
  }

  /// @brief Returns the total number of lines accepted since construction or `reset()`.
  uint64_t totalAppended() const noexcept { return m_totalAppended.load(std::memory_order_relaxed); }

  /// @brief Returns the configured per-rank line retention limit.
  int maxLinesPerRank() const noexcept { return m_maxLinesPerRank; }

 private:
  int m_maxLinesPerRank = kDefaultMaxLinesPerRank;
  mutable std::mutex m_mutex;
  std::unordered_map<int, std::deque<QString>> m_ranks;
  std::atomic<bool> m_cancelled{false};
  std::atomic<uint64_t> m_totalAppended{0};
};

}  // namespace gridlock::core::utils
