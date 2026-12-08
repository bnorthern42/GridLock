/**
 * @file EventPointRegistry.cpp
 * @brief Unified CRUD, multi-axis filtering, dependency chaining (`depends_on_id`),
 *        and hit-counter management for `EventPointRegistry`.
 */

#include "EventPointRegistry.hpp"
#include "TriggerEvaluator.hpp"

#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>

namespace gridlock::core::execution {

QString TriggerScope::toDisplayString() const {
  switch (kind) {
    case TriggerScopeKind::AllRanks:
      return QStringLiteral("All");
    case TriggerScopeKind::RankRange:
      return QStringLiteral("%1-%2").arg(rangeStart).arg(rangeEnd);
    case TriggerScopeKind::RankList: {
      QStringList parts;
      for (int r : ranks) parts.append(QString::number(r));
      return parts.isEmpty() ? QStringLiteral("All") : parts.join(QLatin1Char(','));
    }
    case TriggerScopeKind::CurrentThread:
      return QStringLiteral("r%1:t%2").arg(targetRank).arg(targetThreadId);
  }
  return QStringLiteral("All");
}

TriggerScope TriggerScope::parseSpec(const QString& spec) {
  QString s = spec.trimmed();
  if (s.isEmpty() || s.compare(QStringLiteral("all"), Qt::CaseInsensitive) == 0 ||
      s.compare(QStringLiteral("all ranks"), Qt::CaseInsensitive) == 0) {
    return allRanks();
  }
  static const QRegularExpression kRankWordPrefix(QStringLiteral(R"(^ranks?\s+)"),
                                                  QRegularExpression::CaseInsensitiveOption);
  s.remove(kRankWordPrefix);
  s = s.trimmed();
  static const QRegularExpression kThreadRe(QStringLiteral(R"(^r?(\d+):t(\d+)$)"),
                                            QRegularExpression::CaseInsensitiveOption);
  if (const auto tm = kThreadRe.match(s); tm.hasMatch()) {
    return currentThread(tm.captured(1).toInt(), tm.captured(2).toInt());
  }
  static const QRegularExpression kRangeRe(QStringLiteral(R"(^(\d+)\s*[-–]\s*(\d+)$)"));
  if (const auto rm = kRangeRe.match(s); rm.hasMatch()) {
    return rankRange(rm.captured(1).toInt(), rm.captured(2).toInt());
  }
  QVector<int> parsed;
  for (const QString& tok : s.split(QRegularExpression(QStringLiteral(R"([,\s]+)")), Qt::SkipEmptyParts)) {
    bool ok = false;
    const int val = tok.toInt(&ok);
    if (ok && val >= 0 && !parsed.contains(val)) parsed.append(val);
  }
  return parsed.isEmpty() ? allRanks() : rankList(std::move(parsed));
}

TriggerScope EventPointSpec::effectiveStartScope() const {
  if (type == EventPointType::Timepoint && startScope.kind != TriggerScopeKind::AllRanks) {
    return startScope;
  }
  return scope;
}

TriggerScope EventPointSpec::effectiveEndScope() const {
  if (type == EventPointType::Timepoint && endScope.kind != TriggerScopeKind::AllRanks) {
    return endScope;
  }
  return effectiveStartScope();
}

bool EventPointSpec::isCrossRankTimepoint() const {
  if (type != EventPointType::Timepoint) return false;
  return effectiveStartScope().toDisplayString() != effectiveEndScope().toDisplayString();
}

QString EventPointSpec::formatScopePrefix(const TriggerScope& s) {
  switch (s.kind) {
    case TriggerScopeKind::AllRanks:
      return QStringLiteral("All");
    case TriggerScopeKind::RankList:
      if (s.ranks.isEmpty()) return QStringLiteral("All");
      if (s.ranks.size() == 1) return QStringLiteral("Rank %1").arg(s.ranks.front());
      return QStringLiteral("Ranks %1").arg(s.toDisplayString());
    case TriggerScopeKind::RankRange:
      if (s.rangeStart == s.rangeEnd) return QStringLiteral("Rank %1").arg(s.rangeStart);
      return QStringLiteral("Ranks %1-%2").arg(s.rangeStart).arg(s.rangeEnd);
    case TriggerScopeKind::CurrentThread:
      return QStringLiteral("Rank %1:t%2").arg(s.targetRank).arg(s.targetThreadId);
  }
  return QStringLiteral("All");
}

QString EventPointSpec::effectiveTargetLabel() const {
  if (type == EventPointType::Timepoint) {
    const QString startPath = file.trimmed();
    const QString endPath = endFile.trimmed().isEmpty() ? startPath : endFile.trimmed();
    const TriggerScope sScope = effectiveStartScope();
    const TriggerScope eScope = effectiveEndScope();
    const QString sPrefix = formatScopePrefix(sScope);
    const QString ePrefix = formatScopePrefix(eScope);
    const bool crossRank = (sScope.toDisplayString() != eScope.toDisplayString());
    auto baseFor = [](const QString& p) -> QString {
      if (p == QStringLiteral("<buffer>")) return p;
      const QString fn = QFileInfo(p).fileName();
      return fn.isEmpty() ? p : fn;
    };
    if (!startPath.isEmpty() && line > 0 && !endPath.isEmpty() && endLine > 0) {
      const QString startBase = baseFor(startPath);
      const QString endBase = baseFor(endPath);
      const bool sameFile =
          endFile.trimmed().isEmpty() || startPath == endPath ||
          (startPath != QStringLiteral("<buffer>") && endPath != QStringLiteral("<buffer>") &&
           QFileInfo(startPath).absoluteFilePath() == QFileInfo(endPath).absoluteFilePath());
      if (crossRank) {
        return QStringLiteral("%1 \u2022 %2:%3 -> %4 \u2022 %5:%6")
            .arg(sPrefix, startBase, QString::number(line), ePrefix, endBase, QString::number(endLine));
      }
      if (sameFile) {
        return QStringLiteral("%1 \u2022 %2:%3 -> :%4")
            .arg(sPrefix, startBase, QString::number(line), QString::number(endLine));
      }
      return QStringLiteral("%1 \u2022 %2:%3 -> %4:%5")
          .arg(sPrefix, startBase, QString::number(line), endBase, QString::number(endLine));
    }
    QString startLbl;
    if (!startPath.isEmpty() && line > 0) {
      startLbl = QStringLiteral("%1 \u2022 %2:%3").arg(sPrefix, baseFor(startPath), QString::number(line));
    } else if (!symbol.trimmed().isEmpty()) {
      startLbl = QStringLiteral("%1 \u2022 %2").arg(sPrefix, symbol.trimmed());
    } else {
      startLbl = target.trimmed();
    }
    QString endLbl;
    if (!endPath.isEmpty() && endLine > 0) {
      endLbl = crossRank
                   ? QStringLiteral("%1 \u2022 %2:%3").arg(ePrefix, baseFor(endPath), QString::number(endLine))
                   : QStringLiteral("%1:%2").arg(baseFor(endPath), QString::number(endLine));
    } else if (!endSymbol.trimmed().isEmpty()) {
      endLbl = crossRank
                   ? QStringLiteral("%1 \u2022 %2").arg(ePrefix, endSymbol.trimmed())
                   : endSymbol.trimmed();
    } else {
      endLbl = endTarget.trimmed();
    }
    if (!startLbl.isEmpty() && !endLbl.isEmpty()) {
      if (startLbl.contains(QStringLiteral("->"))) return startLbl;
      return QStringLiteral("%1 -> %2").arg(startLbl, endLbl);
    }
    if (!startLbl.isEmpty()) {
      if (startLbl.contains(QStringLiteral("->"))) return startLbl;
      return QStringLiteral("%1 -> (pending T1)").arg(startLbl);
    }
    return endLbl;
  }
  if (!target.trimmed().isEmpty()) return target.trimmed();
  switch (type) {
    case EventPointType::SourceBreakpoint:
    case EventPointType::Tracepoint:
      if (!file.trimmed().isEmpty() && line > 0) {
        return QStringLiteral("%1:%2").arg(QFileInfo(file).fileName(), QString::number(line));
      }
      return symbol.trimmed();
    case EventPointType::SymbolicBreakpoint:
      return symbol.trimmed();
    case EventPointType::Watchpoint:
      return watchExpression.trimmed();
    case EventPointType::Catchpoint:
      return catchFilter.trimmed().isEmpty() ? QStringLiteral("catchpoint") : catchFilter.trimmed();
    case EventPointType::MpiEvent:
      return mpiSymbolFilter.trimmed().isEmpty() ? QStringLiteral("MPI") : mpiSymbolFilter.trimmed();
    case EventPointType::Timepoint:
      break;
  }
  return {};
}

QString EventPointSpec::effectiveTargetTooltip() const {
  if (type == EventPointType::Timepoint) {
    const QString startPath = file.trimmed();
    const QString endPath = endFile.trimmed().isEmpty() ? startPath : endFile.trimmed();
    const QString sPrefix = formatScopePrefix(effectiveStartScope());
    const QString ePrefix = formatScopePrefix(effectiveEndScope());
    if (!startPath.isEmpty() && line > 0) {
      if (!endPath.isEmpty() && endLine > 0) {
        return QStringLiteral("%1 \u2022 %2:%3 -> %4 \u2022 %5:%6")
            .arg(sPrefix, startPath, QString::number(line), ePrefix, endPath, QString::number(endLine));
      }
      return QStringLiteral("%1 \u2022 %2:%3 -> (pending T1)").arg(sPrefix, startPath, QString::number(line));
    }
  }
  if (!file.trimmed().isEmpty() && line > 0) {
    return QStringLiteral("%1:%2").arg(file.trimmed(), QString::number(line));
  }
  return effectiveTargetLabel();
}

QString eventPointTypeToString(EventPointType type) {
  switch (type) {
    case EventPointType::SourceBreakpoint: return QStringLiteral("source_breakpoint");
    case EventPointType::SymbolicBreakpoint: return QStringLiteral("symbolic_breakpoint");
    case EventPointType::Watchpoint: return QStringLiteral("watchpoint");
    case EventPointType::Catchpoint: return QStringLiteral("catchpoint");
    case EventPointType::Tracepoint: return QStringLiteral("tracepoint");
    case EventPointType::MpiEvent: return QStringLiteral("mpi_event");
    case EventPointType::Timepoint: return QStringLiteral("timepoint");
  }
  return QStringLiteral("source_breakpoint");
}

EventPointType eventPointTypeFromString(const QString& str, bool* ok) {
  const QString s = str.trimmed().toLower();
  if (ok) *ok = true;
  if (s == QStringLiteral("source_breakpoint") || s == QStringLiteral("source")) {
    return EventPointType::SourceBreakpoint;
  }
  if (s == QStringLiteral("symbolic_breakpoint") || s == QStringLiteral("symbolic")) {
    return EventPointType::SymbolicBreakpoint;
  }
  if (s == QStringLiteral("watchpoint")) return EventPointType::Watchpoint;
  if (s == QStringLiteral("catchpoint")) return EventPointType::Catchpoint;
  if (s == QStringLiteral("tracepoint") || s == QStringLiteral("logpoint")) {
    return EventPointType::Tracepoint;
  }
  if (s == QStringLiteral("mpi_event") || s == QStringLiteral("mpi")) {
    return EventPointType::MpiEvent;
  }
  if (s == QStringLiteral("timepoint") || s == QStringLiteral("timer")) {
    return EventPointType::Timepoint;
  }
  if (ok) *ok = false;
  return EventPointType::SourceBreakpoint;
}

EventPointRegistry::EventPointRegistry(QObject* parent) : QObject(parent) {}

EventPointRegistry& EventPointRegistry::instance() {
  static EventPointRegistry s_inst;
  return s_inst;
}

QString EventPointRegistry::allocateDisplayCode(EventPointType type) {
  // Share a single BP- sequence counter across SourceBreakpoint and SymbolicBreakpoint so BP-001 never collides.
  const size_t idx = (type == EventPointType::SymbolicBreakpoint)
                         ? 0u
                         : std::min<size_t>(6, static_cast<size_t>(type));
  const uint32_t seq = m_nextSeqByType[idx]++;
  const char* prefix = "BP";
  switch (type) {
    case EventPointType::SourceBreakpoint:
    case EventPointType::SymbolicBreakpoint: prefix = "BP"; break;
    case EventPointType::Watchpoint: prefix = "WP"; break;
    case EventPointType::Catchpoint: prefix = "CP"; break;
    case EventPointType::Tracepoint: prefix = "TP"; break;
    case EventPointType::MpiEvent: prefix = "MPI"; break;
    case EventPointType::Timepoint: prefix = "TM"; break;
  }
  return QStringLiteral("%1-%2").arg(QLatin1String(prefix)).arg(seq, 3, 10, QLatin1Char('0'));
}

void EventPointRegistry::advanceDisplayCodeCounter(EventPointType type, const QString& displayCode) {
  const QString trimmed = displayCode.trimmed();
  const qsizetype dash = trimmed.lastIndexOf(QLatin1Char('-'));
  if (dash < 0 || dash + 1 >= trimmed.size()) return;
  bool ok = false;
  const uint32_t seq = trimmed.mid(dash + 1).toUInt(&ok);
  if (!ok) return;
  const size_t idx = (type == EventPointType::SymbolicBreakpoint)
                         ? 0u
                         : std::min<size_t>(6, static_cast<size_t>(type));
  if (seq >= m_nextSeqByType[idx]) {
    m_nextSeqByType[idx] = seq + 1;
  }
}

uint64_t EventPointRegistry::addEventPoint(EventPointSpec spec) {
  if (spec.id == 0 || contains(spec.id)) {
    spec.id = m_nextId++;
  } else if (spec.id >= m_nextId) {
    m_nextId = spec.id + 1;
  }
  if (spec.displayCode.trimmed().isEmpty()) {
    spec.displayCode = allocateDisplayCode(spec.type);
  } else {
    advanceDisplayCodeCounter(spec.type, spec.displayCode);
  }
  if (spec.type == EventPointType::Timepoint || spec.target.trimmed().isEmpty()) {
    spec.target = spec.effectiveTargetLabel();
  }
  const uint64_t assigned = spec.id;
  m_items.append(std::move(spec));
  emit eventPointAdded(assigned);
  emit registryChanged();
  return assigned;
}

bool EventPointRegistry::updateEventPoint(const EventPointSpec& spec) {
  if (spec.id == 0) return false;
  for (auto& item : m_items) {
    if (item.id == spec.id) {
      item = spec;
      if (item.displayCode.trimmed().isEmpty()) {
        item.displayCode = allocateDisplayCode(item.type);
      }
      if (item.type == EventPointType::Timepoint || item.target.trimmed().isEmpty()) {
        item.target = item.effectiveTargetLabel();
      }
      emit eventPointUpdated(spec.id);
      emit registryChanged();
      return true;
    }
  }
  return false;
}

bool EventPointRegistry::removeEventPoint(uint64_t id) {
  if (id == 0) return false;
  std::optional<EventPointSpec> removedSpec = std::nullopt;
  for (const auto& s : std::as_const(m_items)) {
    if (s.id == id) {
      removedSpec = s;
      break;
    }
  }
  if (!removedSpec.has_value()) return false;
  m_items.erase(std::remove_if(m_items.begin(), m_items.end(),
                               [id](const EventPointSpec& s) { return s.id == id; }),
                m_items.end());
  for (auto& item : m_items) {
    if (item.dependsOnId == id) {
      item.dependsOnId = 0;
    }
  }
  emit eventPointSpecRemoved(*removedSpec);
  emit eventPointRemoved(id);
  emit registryChanged();
  return true;
}

bool EventPointRegistry::setEventPointEnabled(uint64_t id, bool enabled) {
  for (auto& item : m_items) {
    if (item.id == id) {
      if (item.enabled == enabled) return true;
      item.enabled = enabled;
      emit eventPointUpdated(id);
      emit registryChanged();
      return true;
    }
  }
  return false;
}

void EventPointRegistry::clear() {
  if (m_items.isEmpty()) return;
  const QVector<EventPointSpec> removed = m_items;
  m_items.clear();
  m_nextId = 1;
  for (uint32_t& seq : m_nextSeqByType) seq = 1;
  for (const auto& spec : removed) {
    emit eventPointSpecRemoved(spec);
    emit eventPointRemoved(spec.id);
  }
  emit registryChanged();
}

bool EventPointRegistry::contains(uint64_t id) const noexcept {
  for (const auto& item : m_items) {
    if (item.id == id) return true;
  }
  return false;
}

std::optional<EventPointSpec> EventPointRegistry::eventPoint(uint64_t id) const {
  for (const auto& item : m_items) {
    if (item.id == id) return item;
  }
  return std::nullopt;
}

QVector<EventPointSpec> EventPointRegistry::query(const EventPointFilter& filter) const {
  QVector<EventPointSpec> out;
  const QString needle = filter.targetSubstring.trimmed();
  const QString grp = filter.groupName.trimmed();

  for (const auto& item : m_items) {
    if (filter.type.has_value() && item.type != *filter.type) continue;
    if (filter.enabledOnly.has_value() && item.enabled != *filter.enabledOnly) continue;
    if (filter.dependentOnly && item.dependsOnId == 0) continue;
    if (!grp.isEmpty() && item.groupName.compare(grp, Qt::CaseInsensitive) != 0) continue;
    if (!needle.isEmpty()) {
      const QString label = item.effectiveTargetLabel();
      const bool hit = label.contains(needle, Qt::CaseInsensitive) ||
                       item.file.contains(needle, Qt::CaseInsensitive) ||
                       item.symbol.contains(needle, Qt::CaseInsensitive) ||
                       item.watchExpression.contains(needle, Qt::CaseInsensitive) ||
                       item.catchFilter.contains(needle, Qt::CaseInsensitive) ||
                       item.mpiSymbolFilter.contains(needle, Qt::CaseInsensitive) ||
                       item.displayCode.contains(needle, Qt::CaseInsensitive);
      if (!hit) continue;
    }
    if (filter.matchingRank.has_value()) {
      if (!TriggerEvaluator::matchesScope(item.scope, *filter.matchingRank, item.scope.targetThreadId)) {
        continue;
      }
    }
    out.append(item);
  }
  return out;
}

uint64_t EventPointRegistry::incrementHitCount(uint64_t id) {
  for (auto& item : m_items) {
    if (item.id == id) {
      ++item.hitCount;
      const uint64_t cur = item.hitCount;
      emit eventPointUpdated(id);
      return cur;
    }
  }
  return 0;
}

void EventPointRegistry::resetHitCounts(uint64_t id) {
  bool changed = false;
  for (auto& item : m_items) {
    if ((id == 0 || item.id == id) && item.hitCount != 0) {
      item.hitCount = 0;
      changed = true;
    }
  }
  if (changed) emit registryChanged();
}

QVector<uint64_t> EventPointRegistry::activateDependentsOf(uint64_t upstreamId) {
  if (upstreamId == 0) return {};
  QVector<uint64_t> activated;
  for (auto& item : m_items) {
    if (item.dependsOnId == upstreamId && !item.enabled) {
      item.enabled = true;
      activated.append(item.id);
      emit eventPointUpdated(item.id);
    }
  }
  if (!activated.isEmpty()) emit registryChanged();
  return activated;
}

}  // namespace gridlock::core::execution
