/// @file TimepointTracker.hpp
/// @brief Per-rank and cross-rank `Start -> End` monotonic timing tracker (`TimepointTracker`), latency/skew aggregator, and `AnchorStore` inline timing lens formatter.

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

/// @brief Cross-file and cross-rank pending `T0` start-probe arming state shared across editor tabs while the user picks the matching `T1` end line.
struct PendingTimepointStart {
  /// @brief Source file path of the armed `T0` start line.
  QString file;
  /// @brief 1-based line number of the armed `T0` start probe.
  int line = 0;
  /// @brief Rank scope bound to the `T0` start probe.
  TriggerScope rankScope;

  /// @brief Returns true when both `file` and a positive 1-based `line` are set.
  [[nodiscard]] bool isValid() const noexcept { return !file.isEmpty() && line > 0; }
};

/// @brief Individual chronological interval or log-only hit recorded on `T0`/`T1`.
struct TimepointHitEntry {
  /// @brief Wall-clock epoch timestamp in milliseconds.
  qint64 timestampMs = 0;
  /// @brief Measured monotonic elapsed duration in milliseconds.
  double elapsedMs = 0.0;
  /// @brief Short timepoint code (`TM-1`, etc.).
  QString displayCode;
  /// @brief Formatted `start -> end` target summary.
  QString targetRange;
  /// @brief Preformatted log line for display in the Timepoints table and console.
  QString formattedLine;
  /// @brief Primary rank associated with the hit (`endRank` for completed intervals).
  int rank = 0;
  /// @brief Rank that triggered the matching `T0` start probe.
  int startRank = 0;
  /// @brief Rank that triggered the `T1` end probe.
  int endRank = 0;
  /// @brief True when emitted on a `T0` start or log-only hit rather than a completed `T0 -> T1` interval.
  bool isLogOnly = false;
};

/// @brief Dispatch outcome returned by `TimepointTracker::handleBreakpointHit()`.
struct TimepointHitDispatch {
  /// @brief True if at least one enabled `Timepoint` matched `(rank, filePath, line)`.
  bool matchedAny = false;
  /// @brief True if a matched timepoint requested suspending execution instead of auto-continuing.
  bool shouldSuspend = false;
  /// @brief True if a regular enabled `SourceBreakpoint` shares the same `(file, line)` and must still pause execution.
  bool hasCoLocatedSourceBreakpoint = false;
};

/// @brief Per-rank rolling latency statistics for one `EventPointType::Timepoint`.
struct RankTimingStats {
  /// @brief Most recent completed interval duration in milliseconds.
  double lastMs = 0.0;
  /// @brief Minimum observed interval duration in milliseconds.
  double minMs = 0.0;
  /// @brief Maximum observed interval duration in milliseconds.
  double maxMs = 0.0;
  /// @brief Arithmetic mean duration in milliseconds across `sampleCount`.
  double avgMs = 0.0;
  /// @brief Number of completed `T0 -> T1` intervals recorded on `rank`.
  uint64_t sampleCount = 0;
  /// @brief Count of `T0` starts overwritten before a matching `T1` arrived.
  uint64_t unmatchedStartCount = 0;
  /// @brief Zero-based MPI rank.
  int rank = 0;
  /// @brief True if a `T0` timestamp is currently open awaiting `T1`.
  bool hasActiveStart = false;
};

/// @brief Aggregated cross-rank latency and skew summary for one `EventPointType::Timepoint`.
struct TimepointSummary {
  /// @brief Target `EventPointSpec::id`.
  uint64_t eventPointId = 0;
  /// @brief Short display code (`TM-1`, etc.).
  QString displayCode;
  /// @brief Start-probe target description.
  QString startTarget;
  /// @brief End-probe target description.
  QString endTarget;
  /// @brief Total completed samples summed across all ranks.
  uint64_t totalSamples = 0;
  /// @brief Minimum interval across all ranks in milliseconds.
  double minMs = 0.0;
  /// @brief Maximum interval across all ranks in milliseconds.
  double maxMs = 0.0;
  /// @brief Mean interval across all samples in milliseconds.
  double avgMs = 0.0;
  /// @brief Cross-rank skew percentage `((maxMs - minMs) / avgMs) * 100` (`0` when fewer than 2 ranks or `avgMs == 0`).
  double skewPct = 0.0;
  /// @brief Ordered per-rank timing statistics.
  QVector<RankTimingStats> perRank;
  /// @brief Diagnostic warnings for unmatched ends or re-entered starts.
  QStringList warnings;
};

/// @brief Tracks per-rank and cross-rank `std::chrono::steady_clock` timestamps between paired `Start` (`T0`) and `End` (`T1`) probes, computes cross-rank min/avg/max/skew metrics, and attaches `AnchorStore` inline virtual-text timing lenses to editor buffers.
/// @par Pairing Semantics
/// For same-rank timepoints, timestamps pair strictly per `rank` in `RankSlot`; for cross-rank
/// timepoints (`EventPointSpec::isCrossRankTimepoint()`), open `T0` hits are queued FIFO in
/// `pendingCrossRankStarts` and matched against subsequent `T1` hits on the end scope.
class TimepointTracker : public QObject {
  Q_OBJECT

 public:
  /// @brief Monotonic clock used for interval measurements.
  using Clock = std::chrono::steady_clock;
  /// @brief Monotonic timestamp type.
  using TimePoint = Clock::time_point;

  /// @brief Reserved `AnchorStore` tag identifying inline timepoint virtual-text lenses.
  static constexpr uint64_t kTimepointLensAnchorTag = 0x54494D4550545331ULL;

  /// @brief Constructs a tracker owned by `parent`.
  /// @param parent Optional Qt parent object.
  explicit TimepointTracker(QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~TimepointTracker() override = default;

  /// @brief Returns the process-wide shared `TimepointTracker` singleton.
  [[nodiscard]] static TimepointTracker& instance();

  /// @brief Optionally binds a non-default `EventPointRegistry` (primarily for tests).
  void setRegistry(EventPointRegistry* registry) noexcept { m_registry = registry; }
  /// @brief Returns the explicitly bound registry, or null when using the singleton.
  [[nodiscard]] EventPointRegistry* registry() const noexcept { return m_registry; }

  /// @brief Optionally binds a non-default `HitHistoryStore`.
  void setHitHistoryStore(HitHistoryStore* store) noexcept { m_historyStore = store; }
  /// @brief Returns the explicitly bound `HitHistoryStore`, or null.
  [[nodiscard]] HitHistoryStore* hitHistoryStore() const noexcept { return m_historyStore; }

  /// @brief Records a `T0` start hit for `rank` at `ts`, appending a warning if `rank` already had an unclosed start timestamp.
  /// @param eventPointId Target timepoint `EventPointSpec::id`.
  /// @param rank Triggering MPI rank.
  /// @param ts Monotonic capture timestamp.
  void recordStartHit(uint64_t eventPointId, int rank, TimePoint ts = Clock::now());

  /// @brief Records a `T1` end hit for `rank` at `ts`.
  /// @param eventPointId Target timepoint `EventPointSpec::id`.
  /// @param rank Triggering MPI rank.
  /// @param ts Monotonic capture timestamp.
  /// @returns Elapsed milliseconds when a matching `T0` was active, or `std::nullopt` with a warning otherwise.
  std::optional<double> recordEndHit(uint64_t eventPointId, int rank, TimePoint ts = Clock::now());

  /// @brief Computes aggregated min/avg/max/skew statistics and per-rank rows for `eventPointId`.
  /// @param eventPointId Target timepoint `EventPointSpec::id`.
  /// @param registry Optional registry override used to resolve target labels.
  /// @returns Aggregated `TimepointSummary`.
  [[nodiscard]] TimepointSummary summary(uint64_t eventPointId,
                                         const EventPointRegistry* registry = nullptr) const;

  /// @brief Returns the chronological `T0 -> T1` hit log for `eventPointId`.
  [[nodiscard]] QVector<TimepointHitEntry> hitLog(uint64_t eventPointId) const;

  /// @brief Returns true when `a` and `b` refer to the same source file (falling back to basename comparison only when one path is bare).
  [[nodiscard]] static bool pathsReferToSameSource(const QString& a, const QString& b);

  /// @brief Formats `elapsedMs` with automatic `ns`, `us`, or `ms` unit scaling.
  [[nodiscard]] static QString formatElapsedDuration(double elapsedMs);

  /// @brief Clears accumulated timing samples and warnings for `eventPointId`.
  void resetStats(uint64_t eventPointId);

  /// @brief Clears all tracked timing state across every timepoint.
  void resetAll();

  /// @brief Clears dangling open `T0` starts at the start of a fresh debug run while keeping timepoint definitions intact.
  void clearPendingRunStarts();

  /// @brief Dispatches a live breakpoint stop at `(rank, filePath, line)` across all enabled `Timepoint` entries and reports suspend/co-location status.
  /// @param rank Triggering MPI rank.
  /// @param filePath Source file path of the stop.
  /// @param line 1-based source line number.
  /// @param ts Monotonic capture timestamp.
  /// @returns Dispatch outcome indicating whether execution should suspend.
  TimepointHitDispatch handleBreakpointHit(int rank,
                                           const QString& filePath,
                                           int line,
                                           TimePoint ts = Clock::now());

  /// @brief Expands `{rank}`, `{file}`, `{line}`, `{id}`, `{point}`, and `{dt}` tokens inside `logTemplate`.
  [[nodiscard]] static QString expandTimepointLogTemplate(const EventPointSpec& spec,
                                                          int rank,
                                                          bool isStart,
                                                          std::optional<double> elapsedMs,
                                                          const QString& logTemplate);

  /// @brief Arms a shared pending `T0` start anchor across editor tabs.
  void setPendingStart(const PendingTimepointStart& pending);

  /// @brief Clears any armed pending `T0` start anchor.
  void clearPendingStart();

  /// @brief Returns the currently armed pending `T0` start anchor, if any.
  [[nodiscard]] const std::optional<PendingTimepointStart>& pendingStart() const noexcept {
    return m_pendingStart;
  }

  /// @brief Formats a compact end-of-line virtual-text lens string from `summary`.
  [[nodiscard]] static QString formatInlineLensSummary(const TimepointSummary& summary);

  /// @brief Attaches an `AnchorStore` virtual-text timing lens at `zeroBasedEndLine` inside `buffer` and returns its anchor handle.
  static core::editor::AnchorId applyInlineLens(core::editor::BufferEngine& buffer,
                                                size_t zeroBasedEndLine,
                                                const TimepointSummary& summary);

  /// @brief Removes all timepoint virtual-text lenses tagged with `kTimepointLensAnchorTag` from `buffer`.
  static void clearInlineLenses(core::editor::BufferEngine& buffer);

 signals:
  /// @brief Emitted whenever summary statistics change for `eventPointId`.
  void statsUpdated(uint64_t eventPointId);
  /// @brief Emitted when a complete `T0 -> T1` interval is recorded.
  void intervalRecorded(uint64_t eventPointId,
                        const gridlock::core::execution::TimepointHitEntry& entry);
  /// @brief Emitted when a `LogMessage` action runs on a `T0` or `T1` probe.
  void logMessageRecorded(uint64_t eventPointId,
                          const gridlock::core::execution::TimepointHitEntry& entry);
  /// @brief Emitted when `pendingStart()` is armed or cleared.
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
