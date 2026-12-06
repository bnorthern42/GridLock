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
  const QString s = spec.trimmed();
  if (s.isEmpty() || s.compare(QStringLiteral("all"), Qt::CaseInsensitive) == 0 ||
      s.compare(QStringLiteral("all ranks"), Qt::CaseInsensitive) == 0) {
    return allRanks();
  }
  static const QRegularExpression kThreadRe(QStringLiteral(R"(^r(\d+):t(\d+)$)"),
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

QString EventPointSpec::effectiveTargetLabel() const {
  if (!target.trimmed().isEmpty()) return target.trimmed();
  switch (type) {
    case EventPointType::SourceBreakpoint:
    case EventPointType::Tracepoint:
      if (!file.trimmed().isEmpty() && line > 0) {
        return QStringLiteral("%1:%2").arg(QFileInfo(file).fileName()).arg(line);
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
    case EventPointType::Timepoint: {
      QString startLbl = (!file.trimmed().isEmpty() && line > 0)
                             ? QStringLiteral("%1:%2").arg(QFileInfo(file).fileName()).arg(line)
                             : symbol.trimmed();
      QString endLbl = !endTarget.trimmed().isEmpty()
                           ? endTarget.trimmed()
                           : ((!endFile.trimmed().isEmpty() && endLine > 0)
                                  ? QStringLiteral("%1:%2").arg(QFileInfo(endFile).fileName()).arg(endLine)
                                  : endSymbol.trimmed());
      if (!startLbl.isEmpty() && !endLbl.isEmpty()) {
        return QStringLiteral("%1 -> %2").arg(startLbl, endLbl);
      }
      return !startLbl.isEmpty() ? startLbl : endLbl;
    }
  }
  return {};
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
  const auto idx = std::min<size_t>(6, static_cast<size_t>(type));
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

uint64_t EventPointRegistry::addEventPoint(EventPointSpec spec) {
  if (spec.id == 0 || contains(spec.id)) {
    spec.id = m_nextId++;
  } else if (spec.id >= m_nextId) {
    m_nextId = spec.id + 1;
  }
  if (spec.displayCode.trimmed().isEmpty()) {
    spec.displayCode = allocateDisplayCode(spec.type);
  }
  if (spec.target.trimmed().isEmpty()) {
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
      if (item.target.trimmed().isEmpty()) {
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
  const qsizetype before = m_items.size();
  m_items.erase(std::remove_if(m_items.begin(), m_items.end(),
                               [id](const EventPointSpec& s) { return s.id == id; }),
                m_items.end());
  if (m_items.size() == before) return false;
  for (auto& item : m_items) {
    if (item.dependsOnId == id) {
      item.dependsOnId = 0;
    }
  }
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
  m_items.clear();
  m_nextId = 1;
  for (uint32_t& seq : m_nextSeqByType) seq = 1;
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
