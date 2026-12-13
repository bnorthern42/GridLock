/**
 * @file TimepointTracker.cpp
 * @brief Per-rank `Start -> End` timing tracker, cross-rank skew calculation, and
 *        `AnchorStore` inline timing lens rendering.
 */

#include "TimepointTracker.hpp"
#include "ActionPipeline.hpp"

#include <QDateTime>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <limits>

namespace gridlock::core::execution {

namespace {

constexpr int kMaxWarningsPerTimepoint = 64;
constexpr int kMaxHitLogPerTimepoint = 512;

QString startLabelForSpec(const EventPointSpec& s) {
  if (!s.file.trimmed().isEmpty() && s.line > 0) {
    return QStringLiteral("%1:%2").arg(QFileInfo(s.file).fileName()).arg(s.line);
  }
  return s.symbol.trimmed();
}

QString endLabelForSpec(const EventPointSpec& s) {
  if (!s.endTarget.trimmed().isEmpty()) return s.endTarget.trimmed();
  if (!s.endFile.trimmed().isEmpty() && s.endLine > 0) {
    return QStringLiteral("%1:%2").arg(QFileInfo(s.endFile).fileName()).arg(s.endLine);
  }
  return s.endSymbol.trimmed();
}

}  // namespace

bool TimepointTracker::pathsReferToSameSource(const QString& a, const QString& b) {
  const QString ta = a.trimmed();
  const QString tb = b.trimmed();
  if (ta.isEmpty() || tb.isEmpty()) return false;
  if (ta == tb) return true;
  const QFileInfo fa(ta);
  const QFileInfo fb(tb);
  if (fa.absoluteFilePath() == fb.absoluteFilePath()) return true;
  const QString ca = fa.canonicalFilePath();
  const QString cb = fb.canonicalFilePath();
  if (!ca.isEmpty() && ca == cb) return true;
  const bool aBare = !ta.contains(QLatin1Char('/')) && !ta.contains(QLatin1Char('\\'));
  const bool bBare = !tb.contains(QLatin1Char('/')) && !tb.contains(QLatin1Char('\\'));
  if (aBare || bBare) {
    return !fa.fileName().isEmpty() && fa.fileName() == fb.fileName();
  }
  return false;
}

QString TimepointTracker::expandTimepointLogTemplate(const EventPointSpec& spec,
                                                     int rank,
                                                     bool isStart,
                                                     std::optional<double> elapsedMs,
                                                     const QString& logTemplate) {
  const QString effFile = isStart
                              ? spec.file
                              : (spec.endFile.trimmed().isEmpty() ? spec.file : spec.endFile);
  const int effLine = isStart ? spec.line : spec.endLine;
  const QString fileName =
      effFile.trimmed().isEmpty() ? QStringLiteral("<unknown>") : QFileInfo(effFile).fileName();
  const QString displayCode = !spec.displayCode.trimmed().isEmpty()
                                  ? spec.displayCode.trimmed()
                                  : QStringLiteral("TM-%1").arg(spec.id, 3, 10, QLatin1Char('0'));
  const QString pointTag = isStart ? QStringLiteral("T0") : QStringLiteral("T1");
  const QString dtText = elapsedMs.has_value() ? formatElapsedDuration(*elapsedMs) : QStringLiteral("-");

  QString expanded = logTemplate.trimmed();
  if (expanded.isEmpty()) {
    expanded = QStringLiteral("%1 hit").arg(pointTag);
  }
  expanded.replace(QStringLiteral("{rank}"), QString::number(rank));
  expanded.replace(QStringLiteral("{file}"), fileName);
  expanded.replace(QStringLiteral("{line}"), QString::number(effLine));
  expanded.replace(QStringLiteral("{id}"), displayCode);
  expanded.replace(QStringLiteral("{point}"), pointTag);
  expanded.replace(QStringLiteral("{dt}"), dtText);

  return QStringLiteral("[%1] [Rank %2] %3:%4 (%5): %6")
      .arg(displayCode)
      .arg(rank)
      .arg(fileName)
      .arg(effLine)
      .arg(pointTag, expanded);
}

TimepointTracker::TimepointTracker(QObject* parent) : QObject(parent) {}

TimepointTracker& TimepointTracker::instance() {
  static TimepointTracker s_inst;
  return s_inst;
}

void TimepointTracker::recordStartHit(uint64_t eventPointId, int rank, TimePoint ts) {
  EventPointRegistry* reg = m_registry ? m_registry.data() : &EventPointRegistry::instance();
  const auto optSpec = reg ? reg->eventPoint(eventPointId) : std::nullopt;

  QVector<TimepointHitEntry> pendingLogs;
  QVector<HitHistoryRecord> pendingHist;
  {
    auto& st = m_states[eventPointId];
    auto& slot = st.ranks[rank];
    if (slot.hasActiveStart) {
      slot.unmatchedStartCount++;
      if (st.warnings.size() < kMaxWarningsPerTimepoint) {
        st.warnings.append(QStringLiteral("Rank %1 re-entered Start before End (unmatched start #%2)")
                               .arg(rank)
                               .arg(slot.unmatchedStartCount));
      }
    }
    slot.hasActiveStart = true;
    slot.activeStart = ts;

    if (optSpec && optSpec->isCrossRankTimepoint()) {
      if (st.pendingCrossRankStarts.size() >= kMaxHitLogPerTimepoint) {
        st.pendingCrossRankStarts.removeFirst();
      }
      st.pendingCrossRankStarts.append(PendingCrossRankStart{rank, ++st.nextCrossSeq, ts});
    }

    if (optSpec) {
      const QString displayCode = !optSpec->displayCode.trimmed().isEmpty()
                                      ? optSpec->displayCode
                                      : QStringLiteral("TM-%1").arg(eventPointId, 3, 10, QLatin1Char('0'));
      for (const auto& act : optSpec->actions) {
        if (act.kind != EventActionKind::LogMessage) continue;
        const QString formatted =
            expandTimepointLogTemplate(*optSpec, rank, /*isStart=*/true, std::nullopt, act.payload);
        TimepointHitEntry logEntry;
        logEntry.timestampMs = QDateTime::currentMSecsSinceEpoch();
        logEntry.rank = rank;
        logEntry.startRank = rank;
        logEntry.endRank = rank;
        logEntry.displayCode = displayCode;
        logEntry.targetRange = formatted;
        logEntry.elapsedMs = 0.0;
        logEntry.formattedLine = formatted;
        logEntry.isLogOnly = true;
        if (st.hitLog.size() >= kMaxHitLogPerTimepoint && !st.hitLog.isEmpty()) {
          st.hitLog.removeFirst();
        }
        st.hitLog.append(logEntry);
        pendingLogs.append(logEntry);

        HitHistoryRecord rec;
        rec.eventPointId = eventPointId;
        rec.displayCode = displayCode;
        rec.type = EventPointType::Timepoint;
        rec.target = startLabelForSpec(*optSpec);
        rec.rank = rank;
        rec.hitNumber = optSpec->hitCount;
        rec.timestampMs = logEntry.timestampMs;
        rec.suspended = optSpec->hasSuspendAction();
        rec.formattedLog = formatted;
        pendingHist.append(std::move(rec));
      }
    }
  }

  HitHistoryStore* store = m_historyStore ? m_historyStore : &HitHistoryStore::instance();
  if (store) {
    for (auto& rec : pendingHist) (void)store->append(std::move(rec));
  }
  for (const auto& logEntry : std::as_const(pendingLogs)) {
    emit logMessageRecorded(eventPointId, logEntry);
  }
  emit statsUpdated(eventPointId);
}

std::optional<double> TimepointTracker::recordEndHit(uint64_t eventPointId,
                                                     int rank,
                                                     TimePoint ts) {
  EventPointRegistry* reg = m_registry ? m_registry.data() : &EventPointRegistry::instance();
  const auto optSpec = reg ? reg->eventPoint(eventPointId) : std::nullopt;
  const bool isCrossRank = optSpec && optSpec->isCrossRankTimepoint();

  auto collectEndLogs = [&](TimepointState& st, std::optional<double> elapsedOpt, uint64_t hitNum,
                            QVector<TimepointHitEntry>& outLogs, QVector<HitHistoryRecord>& outHist) {
    if (!optSpec) return;
    const QString displayCode = !optSpec->displayCode.trimmed().isEmpty()
                                    ? optSpec->displayCode
                                    : QStringLiteral("TM-%1").arg(eventPointId, 3, 10, QLatin1Char('0'));
    for (const auto& act : optSpec->actions) {
      if (act.kind != EventActionKind::LogMessage) continue;
      const QString formatted =
          expandTimepointLogTemplate(*optSpec, rank, /*isStart=*/false, elapsedOpt, act.payload);
      TimepointHitEntry logEntry;
      logEntry.timestampMs = QDateTime::currentMSecsSinceEpoch();
      logEntry.rank = rank;
      logEntry.startRank = rank;
      logEntry.endRank = rank;
      logEntry.displayCode = displayCode;
      logEntry.targetRange = formatted;
      logEntry.elapsedMs = elapsedOpt.value_or(0.0);
      logEntry.formattedLine = formatted;
      logEntry.isLogOnly = true;
      if (st.hitLog.size() >= kMaxHitLogPerTimepoint && !st.hitLog.isEmpty()) {
        st.hitLog.removeFirst();
      }
      st.hitLog.append(logEntry);
      outLogs.append(logEntry);

      HitHistoryRecord rec;
      rec.eventPointId = eventPointId;
      rec.displayCode = displayCode;
      rec.type = EventPointType::Timepoint;
      rec.target = endLabelForSpec(*optSpec);
      rec.rank = rank;
      rec.hitNumber = hitNum;
      rec.timestampMs = logEntry.timestampMs;
      rec.suspended = optSpec->hasSuspendAction();
      rec.formattedLog = formatted;
      outHist.append(std::move(rec));
    }
  };

  QVector<TimepointHitEntry> pendingLogs;
  QVector<HitHistoryRecord> pendingHist;
  bool matched = false;
  double elapsedMs = 0.0;
  uint64_t sampleCountAfter = 0;
  TimepointHitEntry intervalEntry;
  QString displayCode;
  QString targetRange;

  {
    auto& st = m_states[eventPointId];
    auto& slot = st.ranks[rank];
    int matchedStartRank = rank;
    TimePoint matchedStartTs = {};
    if (isCrossRank && !st.pendingCrossRankStarts.isEmpty()) {
      const PendingCrossRankStart pending = st.pendingCrossRankStarts.takeFirst();
      matchedStartRank = pending.startRank;
      matchedStartTs = pending.ts;
      st.ranks[matchedStartRank].hasActiveStart = false;
      matched = true;
    } else if (slot.hasActiveStart) {
      matchedStartTs = slot.activeStart;
      slot.hasActiveStart = false;
      matched = true;
    } else {
      if (st.warnings.size() < kMaxWarningsPerTimepoint) {
        st.warnings.append(QStringLiteral("Rank %1 hit End without an active Start").arg(rank));
      }
      collectEndLogs(st, std::nullopt, optSpec ? optSpec->hitCount : 0u, pendingLogs, pendingHist);
    }

    if (matched) {
      elapsedMs =
          (std::max)(0.0, std::chrono::duration<double, std::milli>(ts - matchedStartTs).count());
      slot.lastMs = elapsedMs;
      if (slot.sampleCount == 0) {
        slot.minMs = elapsedMs;
        slot.maxMs = elapsedMs;
      } else {
        slot.minMs = (std::min)(slot.minMs, elapsedMs);
        slot.maxMs = (std::max)(slot.maxMs, elapsedMs);
      }
      slot.totalMs += elapsedMs;
      slot.sampleCount++;
      sampleCountAfter = slot.sampleCount;

      displayCode = (optSpec && !optSpec->displayCode.trimmed().isEmpty())
                        ? optSpec->displayCode
                        : QStringLiteral("TM-%1").arg(eventPointId, 3, 10, QLatin1Char('0'));
      targetRange = optSpec ? optSpec->effectiveTargetLabel()
                            : QStringLiteral("event #%1").arg(eventPointId);
      const QString durText = formatElapsedDuration(elapsedMs);

      intervalEntry.timestampMs = QDateTime::currentMSecsSinceEpoch();
      intervalEntry.rank = rank;
      intervalEntry.startRank = matchedStartRank;
      intervalEntry.endRank = rank;
      intervalEntry.displayCode = displayCode;
      intervalEntry.targetRange = targetRange;
      intervalEntry.elapsedMs = elapsedMs;
      if (isCrossRank && optSpec) {
        const QString sLoc = startLabelForSpec(*optSpec);
        const QString eLoc = endLabelForSpec(*optSpec);
        intervalEntry.formattedLine =
            QStringLiteral("[%1] Rank %2 (%3) -> Rank %4 (%5) | \u0394t = %6")
                .arg(displayCode)
                .arg(matchedStartRank)
                .arg(sLoc)
                .arg(rank)
                .arg(eLoc, durText);
      } else {
        intervalEntry.formattedLine = QStringLiteral("[%1] %2 | dt=%3 | rank=%4")
                                          .arg(displayCode, targetRange, durText)
                                          .arg(rank);
      }

      if (st.hitLog.size() >= kMaxHitLogPerTimepoint && !st.hitLog.isEmpty()) {
        st.hitLog.removeFirst();
      }
      st.hitLog.append(intervalEntry);
      const uint64_t predictedHitNum = optSpec ? (optSpec->hitCount + 1) : sampleCountAfter;
      collectEndLogs(st, elapsedMs, predictedHitNum, pendingLogs, pendingHist);
    }
  }

  HitHistoryStore* store = m_historyStore ? m_historyStore : &HitHistoryStore::instance();
  if (!matched) {
    if (store) {
      for (auto& rec : pendingHist) (void)store->append(std::move(rec));
    }
    for (const auto& logEntry : std::as_const(pendingLogs)) {
      emit logMessageRecorded(eventPointId, logEntry);
    }
    emit statsUpdated(eventPointId);
    return std::nullopt;
  }

  uint64_t hitNum = sampleCountAfter;
  if (optSpec && reg) {
    hitNum = reg->incrementHitCount(eventPointId);
  }
  if (store) {
    HitHistoryRecord rec;
    rec.eventPointId = eventPointId;
    rec.displayCode = displayCode;
    rec.type = EventPointType::Timepoint;
    rec.target = targetRange;
    rec.rank = rank;
    rec.hitNumber = hitNum;
    rec.timestampMs = intervalEntry.timestampMs;
    rec.suspended = false;
    rec.formattedLog = intervalEntry.formattedLine;
    (void)store->append(std::move(rec));
    for (auto& logRec : pendingHist) {
      logRec.hitNumber = hitNum;
      (void)store->append(std::move(logRec));
    }
  }

  emit intervalRecorded(eventPointId, intervalEntry);
  for (const auto& logEntry : std::as_const(pendingLogs)) {
    emit logMessageRecorded(eventPointId, logEntry);
  }
  emit statsUpdated(eventPointId);
  return elapsedMs;
}

QVector<TimepointHitEntry> TimepointTracker::hitLog(uint64_t eventPointId) const {
  const auto it = m_states.find(eventPointId);
  if (it == m_states.end()) return {};
  return it->second.hitLog;
}

QString TimepointTracker::formatElapsedDuration(double elapsedMs) {
  const double ms = (std::max)(0.0, elapsedMs);
  if (ms < 0.001) {
    return QStringLiteral("%1 ns").arg(ms * 1e6, 0, 'f', 0);
  }
  if (ms < 1.0) {
    return QStringLiteral("%1 \u00B5s").arg(ms * 1e3, 0, 'f', 1);
  }
  return QStringLiteral("%1 ms").arg(ms, 0, 'f', 2);
}

TimepointSummary TimepointTracker::summary(uint64_t eventPointId,
                                           const EventPointRegistry* registry) const {
  TimepointSummary out;
  out.eventPointId = eventPointId;
  if (registry) {
    if (const auto spec = registry->eventPoint(eventPointId); spec.has_value()) {
      out.displayCode = spec->displayCode;
      out.startTarget = startLabelForSpec(*spec);
      out.endTarget = endLabelForSpec(*spec);
    }
  }

  const auto it = m_states.find(eventPointId);
  if (it == m_states.end()) return out;

  out.warnings = it->second.warnings;
  double globalMin = std::numeric_limits<double>::infinity();
  double globalMax = 0.0;
  double globalSum = 0.0;
  uint64_t totalSamples = 0;

  for (auto rit = it->second.ranks.constBegin(); rit != it->second.ranks.constEnd(); ++rit) {
    const auto& slot = rit.value();
    RankTimingStats row;
    row.rank = rit.key();
    row.lastMs = slot.lastMs;
    row.minMs = slot.minMs;
    row.maxMs = slot.maxMs;
    row.avgMs = (slot.sampleCount > 0) ? (slot.totalMs / static_cast<double>(slot.sampleCount)) : 0.0;
    row.sampleCount = slot.sampleCount;
    row.unmatchedStartCount = slot.unmatchedStartCount;
    row.hasActiveStart = slot.hasActiveStart;
    out.perRank.append(row);

    if (slot.sampleCount > 0) {
      globalMin = (std::min)(globalMin, slot.minMs);
      globalMax = (std::max)(globalMax, slot.maxMs);
      globalSum += slot.totalMs;
      totalSamples += slot.sampleCount;
    }
  }
  std::sort(out.perRank.begin(), out.perRank.end(),
            [](const RankTimingStats& a, const RankTimingStats& b) { return a.rank < b.rank; });

  out.totalSamples = totalSamples;
  if (totalSamples > 0) {
    out.minMs = std::isfinite(globalMin) ? globalMin : 0.0;
    out.maxMs = globalMax;
    out.avgMs = globalSum / static_cast<double>(totalSamples);
    out.skewPct = (out.avgMs > 0.0) ? ((out.maxMs - out.minMs) / out.avgMs * 100.0) : 0.0;
  }
  return out;
}

void TimepointTracker::resetStats(uint64_t eventPointId) {
  m_states.erase(eventPointId);
  emit statsUpdated(eventPointId);
}

void TimepointTracker::resetAll() {
  const auto keys = [&]() {
    QVector<uint64_t> ids;
    ids.reserve(static_cast<qsizetype>(m_states.size()));
    for (const auto& kv : m_states) ids.append(kv.first);
    return ids;
  }();
  m_states.clear();
  clearPendingStart();
  for (uint64_t id : keys) emit statsUpdated(id);
}

void TimepointTracker::clearPendingRunStarts() {
  for (auto& [id, st] : m_states) {
    (void)id;
    st.pendingCrossRankStarts.clear();
    for (auto& slot : st.ranks) {
      slot.hasActiveStart = false;
    }
  }
}

TimepointHitDispatch TimepointTracker::handleBreakpointHit(int rank,
                                                           const QString& filePath,
                                                           int line,
                                                           TimePoint ts) {
  TimepointHitDispatch res;
  if (line <= 0 || filePath.trimmed().isEmpty()) return res;
  EventPointRegistry* reg = m_registry ? m_registry.data() : &EventPointRegistry::instance();
  if (!reg) return res;

  for (const auto& ep : reg->allEventPoints()) {
    if (!ep.enabled) continue;
    if (ep.type == EventPointType::SourceBreakpoint) {
      if (ep.line == line && pathsReferToSameSource(ep.file, filePath) &&
          ep.scope.matchesRank(rank) && ep.hasSuspendAction()) {
        res.hasCoLocatedSourceBreakpoint = true;
      }
      continue;
    }
    if (ep.type != EventPointType::Timepoint) continue;

    const bool hitStart = (ep.line == line && pathsReferToSameSource(ep.file, filePath) &&
                           ep.effectiveStartScope().matchesRank(rank));
    const QString effEndFile = ep.endFile.trimmed().isEmpty() ? ep.file : ep.endFile;
    const bool hitEnd = (ep.endLine == line && pathsReferToSameSource(effEndFile, filePath) &&
                         ep.effectiveEndScope().matchesRank(rank));
    if (hitStart) {
      recordStartHit(ep.id, rank, ts);
      res.matchedAny = true;
      if (ep.hasSuspendAction()) res.shouldSuspend = true;
    }
    if (hitEnd) {
      (void)recordEndHit(ep.id, rank, ts);
      res.matchedAny = true;
      if (ep.hasSuspendAction()) res.shouldSuspend = true;
    }
  }
  return res;
}

void TimepointTracker::setPendingStart(const PendingTimepointStart& pending) {
  if (!pending.isValid()) {
    clearPendingStart();
    return;
  }
  m_pendingStart = pending;
  emit pendingStartChanged();
}

void TimepointTracker::clearPendingStart() {
  if (!m_pendingStart.has_value()) return;
  m_pendingStart.reset();
  emit pendingStartChanged();
}

QString TimepointTracker::formatInlineLensSummary(const TimepointSummary& summary) {
  if (summary.totalSamples == 0) {
    return QStringLiteral("// time: waiting for samples");
  }
  const RankTimingStats* fastest = nullptr;
  const RankTimingStats* slowest = nullptr;
  for (const auto& r : summary.perRank) {
    if (r.sampleCount == 0) continue;
    if (!fastest || r.avgMs < fastest->avgMs) fastest = &r;
    if (!slowest || r.avgMs > slowest->avgMs) slowest = &r;
  }
  QString text = QStringLiteral("// time: avg %1 ms").arg(summary.avgMs, 0, 'f', 1);
  if (fastest && slowest) {
    if (fastest->rank == slowest->rank) {
      text += QStringLiteral(" | r%1: %2 ms").arg(fastest->rank).arg(fastest->avgMs, 0, 'f', 1);
    } else {
      text += QStringLiteral(" | r%1: %2 ms .. r%3: %4 ms")
                  .arg(fastest->rank)
                  .arg(fastest->avgMs, 0, 'f', 1)
                  .arg(slowest->rank)
                  .arg(slowest->avgMs, 0, 'f', 1);
    }
  }
  if (summary.skewPct >= 15.0) {
    text += QStringLiteral(" (skew %1%)").arg(summary.skewPct, 0, 'f', 0);
  }
  return text;
}

core::editor::AnchorId TimepointTracker::applyInlineLens(core::editor::BufferEngine& buffer,
                                                         size_t zeroBasedEndLine,
                                                         const TimepointSummary& summary) {
  const QString lensText = formatInlineLensSummary(summary);
  const std::string hl = (summary.skewPct >= 25.0) ? "#e5c07b" : "#56b6c2";
  return buffer.set_virtual_text(zeroBasedEndLine, lensText.toStdString(), hl,
                                 kTimepointLensAnchorTag);
}

void TimepointTracker::clearInlineLenses(core::editor::BufferEngine& buffer) {
  buffer.clear_virtual_text(kTimepointLensAnchorTag);
}

}  // namespace gridlock::core::execution
