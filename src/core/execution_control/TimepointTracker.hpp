/**
 * @file TimepointTracker.hpp
 * @brief Per-rank `Start -> End` monotonic timing tracker (`TimepointTracker`), cross-rank
 *        latency/skew statistics, and `AnchorStore` inline timing lens formatter.
 */

#pragma once

#include "../editor/BufferEngine.hpp"
#include "EventPointRegistry.hpp"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <chrono>
#include <cstdint>
#include <optional>
#include <unordered_map>

namespace gridlock::core::execution {

class HitHistoryStore;

/** @brief Cross-file/cross-rank pending `T0` start arming state shared across editor tabs. */
struct PendingTimepointStart {
  QString file;
  int line = 0;
  TriggerScope rankScope;

  [[nodiscard]] bool isValid() const noexcept { return !file.isEmpty() && line > 0; }
};

/** @brief Individual chronological interval or log hit entry recorded on `T0`/`T1`. */
struct TimepointHitEntry {
  qint64 timestampMs = 0;
  int rank = 0;
  int startRank = 0;
  int endRank = 0;
  QString displayCode;
  QString targetRange;
  double elapsedMs = 0.0;
  QString formattedLine;
  bool isLogOnly = false;
};

/** @brief Result returned by `TimepointTracker::handleBreakpointHit()`. */
struct TimepointHitDispatch {
  bool matchedAny = false;
  bool shouldSuspend = false;
  bool hasCoLocatedSourceBreakpoint = false;
};

/** @brief Per-rank rolling latency statistics for one `EventPointType::Timepoint`. */
struct RankTimingStats {
  int rank = 0;
  double lastMs = 0.0;
  double minMs = 0.0;
  double maxMs = 0.0;
  double avgMs = 0.0;
  uint64_t sampleCount = 0;
  uint64_t unmatchedStartCount = 0;
  bool hasActiveStart = false;
};

/** @brief Aggregated cross-rank latency & skew summary for one `EventPointType::Timepoint`. */
struct TimepointSummary {
  uint64_t eventPointId = 0;
  QString displayCode;
  QString startTarget;
  QString endTarget;
  uint64_t totalSamples = 0;
  double minMs = 0.0;
  double maxMs = 0.0;
  double avgMs = 0.0;
  double skewPct = 0.0;
  QVector<RankTimingStats> perRank;
  QStringList warnings;
};

/**
 * @class TimepointTracker
 * @brief Tracks per-rank `steady_clock` timestamps between paired `Start` and `End` probes,
 *        aggregates min/avg/max/skew across MPI ranks, detects unmatched/re-entered starts,
 *        and formats/applies `AnchorStore` inline timing lenses.
 */
class TimepointTracker : public QObject {
  Q_OBJECT

 public:
  using Clock = std::chrono::steady_clock;
  using TimePoint = Clock::time_point;

  static constexpr uint64_t kTimepointLensAnchorTag = 0x54494D4550545331ULL;

  explicit TimepointTracker(QObject* parent = nullptr);
  ~TimepointTracker() override = default;

  [[nodiscard]] static TimepointTracker& instance();

  /** @brief Optionally binds a registry for formatting hit logs (defaults to singleton). */
  void setRegistry(EventPointRegistry* registry) noexcept { m_registry = registry; }
  [[nodiscard]] EventPointRegistry* registry() const noexcept { return m_registry; }

  /** @brief Optionally binds a `HitHistoryStore` for recording interval hits (defaults to singleton). */
  void setHitHistoryStore(HitHistoryStore* store) noexcept { m_historyStore = store; }
  [[nodiscard]] HitHistoryStore* hitHistoryStore() const noexcept { return m_historyStore; }

  /** @brief Records a `Start` probe hit for `rank`. Warns if `rank` already had an open start. */
  void recordStartHit(uint64_t eventPointId, int rank, TimePoint ts = Clock::now());

  /**
   * @brief Records an `End` probe hit for `rank`, returning elapsed milliseconds if a matching
   *        `Start` timestamp was active (or `std::nullopt` with a recorded warning otherwise).
   */
  std::optional<double> recordEndHit(uint64_t eventPointId, int rank, TimePoint ts = Clock::now());

  /** @brief Computes aggregated min/avg/max/skew and per-rank rows for `eventPointId`. */
  [[nodiscard]] TimepointSummary summary(uint64_t eventPointId,
                                         const EventPointRegistry* registry = nullptr) const;

  /** @brief Returns chronological `T0 -> T1` interval hit log entries for `eventPointId`. */
  [[nodiscard]] QVector<TimepointHitEntry> hitLog(uint64_t eventPointId) const;

  /** @brief Returns true if `a` and `b` refer to the same source file (basename fallback only if a path is bare). */
  [[nodiscard]] static bool pathsReferToSameSource(const QString& a, const QString& b);

  /** @brief Formats elapsed duration in `ns`, `µs`, or `ms`. */
  [[nodiscard]] static QString formatElapsedDuration(double elapsedMs);

  /** @brief Clears accumulated timing samples and warnings for `eventPointId`. */
  void resetStats(uint64_t eventPointId);

  /** @brief Clears all tracked timepoint state across every event point. */
  void resetAll();

  /** @brief Clears dangling active `T0` starts at the beginning of a new run without deleting timepoints. */
  void clearPendingRunStarts();

  /** @brief Dispatches a live debugger breakpoint hit at `(rank, filePath, line)` to matching Timepoints. */
  TimepointHitDispatch handleBreakpointHit(int rank,
                                           const QString& filePath,
                                           int line,
                                           TimePoint ts = Clock::now());

  /** @brief Expands `{rank}`, `{file}`, `{line}`, `{id}`, `{point}`, `{dt}` in a Timepoint `Log message`. */
  [[nodiscard]] static QString expandTimepointLogTemplate(const EventPointSpec& spec,
                                                          int rank,
                                                          bool isStart,
                                                          std::optional<double> elapsedMs,
                                                          const QString& logTemplate);

  /** @brief Arms a shared pending `T0` anchor across open editor tabs (for cross-file/cross-rank pairing). */
  void setPendingStart(const PendingTimepointStart& pending);

  /** @brief Clears any armed pending `T0` anchor. */
  void clearPendingStart();

  /** @brief Returns the currently armed pending `T0` anchor, if any. */
  [[nodiscard]] const std::optional<PendingTimepointStart>& pendingStart() const noexcept {
    return m_pendingStart;
  }

  /** @brief Formats a compact end-of-line virtual text lens (`// time: avg ... | r0: ... .. r5: ...`). */
  [[nodiscard]] static QString formatInlineLensSummary(const TimepointSummary& summary);

  /** @brief Attaches an `AnchorStore` extmark virtual-text timing lens at `zeroBasedEndLine`. */
  static core::editor::AnchorId applyInlineLens(core::editor::BufferEngine& buffer,
                                                size_t zeroBasedEndLine,
                                                const TimepointSummary& summary);

  /** @brief Removes all timepoint virtual-text lenses from `buffer`. */
  static void clearInlineLenses(core::editor::BufferEngine& buffer);

 signals:
  void statsUpdated(uint64_t eventPointId);
  void intervalRecorded(uint64_t eventPointId,
                        const gridlock::core::execution::TimepointHitEntry& entry);
  void logMessageRecorded(uint64_t eventPointId,
                          const gridlock::core::execution::TimepointHitEntry& entry);
  void pendingStartChanged();

 private:
  struct PendingCrossRankStart {
    int startRank = 0;
    uint64_t sequence = 0;
    TimePoint ts = {};
  };

  struct RankSlot {
    bool hasActiveStart = false;
    TimePoint activeStart = {};
    double lastMs = 0.0;
    double minMs = 0.0;
    double maxMs = 0.0;
    double totalMs = 0.0;
    uint64_t sampleCount = 0;
    uint64_t unmatchedStartCount = 0;
  };

  struct TimepointState {
    QHash<int, RankSlot> ranks;
    QVector<PendingCrossRankStart> pendingCrossRankStarts;
    uint64_t nextCrossSeq = 0;
    QStringList warnings;
    QVector<TimepointHitEntry> hitLog;
  };

  QPointer<EventPointRegistry> m_registry;
  HitHistoryStore* m_historyStore = nullptr;
  std::optional<PendingTimepointStart> m_pendingStart = std::nullopt;
  std::unordered_map<uint64_t, TimepointState> m_states;
};

}  // namespace gridlock::core::execution
