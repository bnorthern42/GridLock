/**
 * @file BreakpointManager.cpp
 * @brief Implementation of symbolic function breakpoint management, MI formatting, and persistence.
 */

#include "BreakpointManager.hpp"

#include "../execution_control/ActionPipeline.hpp"
#include "../execution_control/EventPointRegistry.hpp"
#include "../hpc/IBackendCoordinator.hpp"

#include <QDateTime>
#include <QFileInfo>
#include <algorithm>

namespace gridlock::core {

namespace {

void syncSymbolicToEventRegistry(const QString& sym, int rankFilter, const QString& cond,
                                 bool pending, bool enabled) {
  auto& reg = execution::EventPointRegistry::instance();
  execution::EventPointFilter f;
  f.type = execution::EventPointType::SymbolicBreakpoint;
  for (const auto& existing : reg.query(f)) {
    const QString exSym = BreakpointManager::normalizeSymbolName(
        existing.symbol.trimmed().isEmpty() ? existing.target : existing.symbol);
    if (exSym == sym) {
      auto updated = existing;
      updated.symbol = sym;
      if (BreakpointManager::normalizeSymbolName(updated.target) == sym) updated.target = sym;
      updated.scope = execution::TriggerScope::fromLegacyRankFilter(rankFilter);
      updated.condition = cond;
      updated.pending = pending;
      updated.enabled = enabled;
      (void)reg.updateEventPoint(updated);
      return;
    }
  }
  execution::EventPointSpec spec;
  spec.type = execution::EventPointType::SymbolicBreakpoint;
  spec.target = sym;
  spec.symbol = sym;
  spec.pending = pending;
  spec.enabled = enabled;
  spec.condition = cond;
  spec.scope = execution::TriggerScope::fromLegacyRankFilter(rankFilter);
  spec.actions = {execution::EventAction::suspend()};
  (void)reg.addEventPoint(std::move(spec));
}

void removeSymbolicFromEventRegistry(const QString& sym) {
  auto& reg = execution::EventPointRegistry::instance();
  execution::EventPointFilter f;
  f.type = execution::EventPointType::SymbolicBreakpoint;
  for (const auto& existing : reg.query(f)) {
    const QString exSym = BreakpointManager::normalizeSymbolName(
        existing.symbol.trimmed().isEmpty() ? existing.target : existing.symbol);
    if (exSym == sym) (void)reg.removeEventPoint(existing.id);
  }
}

void syncLogpointToEventRegistry(const BreakpointConfig& bc) {
  auto& reg = execution::EventPointRegistry::instance();
  execution::EventPointFilter f;
  f.type = execution::EventPointType::Tracepoint;
  const QString tpl = !bc.logTemplate.isEmpty() ? bc.logTemplate : bc.logMessage;
  for (const auto& existing : reg.query(f)) {
    const bool same = (!bc.file.isEmpty() && bc.line > 0)
                          ? (existing.file == bc.file && existing.line == bc.line)
                          : (existing.symbol == bc.symbol);
    if (same) {
      auto updated = existing;
      updated.condition = bc.condition;
      updated.enabled = bc.enabled;
      updated.scope = execution::TriggerScope::fromLegacyRankFilter(bc.rankFilter);
      updated.actions = {execution::EventAction::logMessage(tpl)};
      if (!bc.autoContinue) updated.actions.append(execution::EventAction::suspend());
      (void)reg.updateEventPoint(updated);
      return;
    }
  }
  execution::EventPointSpec spec;
  spec.type = execution::EventPointType::Tracepoint;
  spec.file = bc.file;
  spec.line = bc.line;
  spec.symbol = bc.symbol;
  spec.pending = bc.pending;
  spec.enabled = bc.enabled;
  spec.condition = bc.condition;
  spec.scope = execution::TriggerScope::fromLegacyRankFilter(bc.rankFilter);
  spec.actions = {execution::EventAction::logMessage(tpl)};
  if (!bc.autoContinue) spec.actions.append(execution::EventAction::suspend());
  spec.target = spec.effectiveTargetLabel();
  (void)reg.addEventPoint(std::move(spec));
}

QString escapeSingleQuotedGdbSymbol(const QString& symbol) {
  QString out;
  out.reserve(symbol.size() + 4);
  for (qsizetype i = 0; i < symbol.size(); ++i) {
    const char16_t c = symbol.at(i).unicode();
    if (c == u'\0' || c == u'\n' || c == u'\r') continue;
    if (c == u'\\') out += QStringLiteral("\\\\");
    else if (c == u'\'') out += QStringLiteral("\\'");
    else out += QChar(c);
  }
  return out;
}

QString escapeMiDoubleQuoted(const QString& str) {
  QString res;
  res.reserve(str.size() + 4);
  for (qsizetype i = 0; i < str.size(); ++i) {
    const char16_t c = str.at(i).unicode();
    if (c == u'\0') continue;
    if (c == u'\\') res += QStringLiteral("\\\\");
    else if (c == u'"') res += QStringLiteral("\\\"");
    else if (c == u'\n') res += QStringLiteral("\\n");
    else if (c == u'\r') res += QStringLiteral("\\r");
    else if (c == u'\t') res += QStringLiteral("\\t");
    else res += QChar(c);
  }
  return QStringLiteral("\"") + res + QStringLiteral("\"");
}

}  // namespace

BreakpointManager::BreakpointManager(QObject* parent) : QObject(parent) {}

BreakpointManager& BreakpointManager::instance() {
  static BreakpointManager inst;
  return inst;
}

QString BreakpointManager::normalizeSymbolName(const QString& rawSymbol) {
  return IBackendCoordinator::normalizeSymbolicName(rawSymbol);
}

QString BreakpointManager::formatSymbolicBreakInsertMi(const QString& symbol,
                                                       const QString& condition,
                                                       int ignoreCount,
                                                       BreakInsertFlags insertFlags) {
  const QString cleanSym = normalizeSymbolName(symbol);
  if (cleanSym.isEmpty() || cleanSym.contains(QChar('\0')) ||
      cleanSym.contains(QLatin1Char('\n')) || cleanSym.contains(QLatin1Char('\r'))) {
    return QString();
  }
  const QString escaped = escapeSingleQuotedGdbSymbol(cleanSym);
  QString flags;
  if (insertFlags.testFlag(BreakInsertFlag::Temporary)) flags += QStringLiteral("-t ");
  if (insertFlags.testFlag(BreakInsertFlag::Disabled)) flags += QStringLiteral("-d ");
  if (ignoreCount > 0) flags += QStringLiteral("-i %1 ").arg(ignoreCount);
  if (!condition.trimmed().isEmpty()) {
    flags += QStringLiteral("-c %1 ").arg(escapeMiDoubleQuoted(condition.trimmed()));
  }
  if (insertFlags.testFlag(BreakInsertFlag::Pending)) flags += QStringLiteral("-f ");
  return QStringLiteral("-break-insert %1'%2'\n").arg(flags, escaped);
}

bool BreakpointManager::addSymbolicBreakpoint(const QString& symbol,
                                              int rankFilter,
                                              const QString& condition,
                                              bool pending) {
  const QString cleanSym = normalizeSymbolName(symbol);
  if (cleanSym.isEmpty() || cleanSym.contains(QChar('\0')) ||
      cleanSym.contains(QLatin1Char('\n')) || cleanSym.contains(QLatin1Char('\r'))) {
    return false;
  }
  const QString cleanCond = condition.trimmed();
  for (auto& existing : m_symbolicBreakpoints) {
    if (existing.symbol == cleanSym) {
      existing.rankFilter = rankFilter;
      existing.condition = cleanCond;
      existing.pending = pending;
      existing.enabled = true;
      syncSymbolicToEventRegistry(cleanSym, rankFilter, cleanCond, pending, true);
      emit breakpointsChanged();
      return true;
    }
  }
  BreakpointConfig cfg;
  cfg.file = QString();
  cfg.line = 0;
  cfg.rankFilter = rankFilter;
  cfg.condition = cleanCond;
  cfg.enabled = true;
  cfg.symbol = cleanSym;
  cfg.pending = pending;
  m_symbolicBreakpoints.append(std::move(cfg));
  syncSymbolicToEventRegistry(cleanSym, rankFilter, cleanCond, pending, true);
  emit breakpointsChanged();
  return true;
}

bool BreakpointManager::removeSymbolicBreakpoint(const QString& symbol) {
  const QString cleanSym = normalizeSymbolName(symbol);
  if (cleanSym.isEmpty()) return false;
  const auto before = m_symbolicBreakpoints.size();
  m_symbolicBreakpoints.erase(
      std::remove_if(m_symbolicBreakpoints.begin(), m_symbolicBreakpoints.end(),
                     [&](const BreakpointConfig& bc) { return bc.symbol == cleanSym; }),
      m_symbolicBreakpoints.end());
  if (m_symbolicBreakpoints.size() == before) return false;
  removeSymbolicFromEventRegistry(cleanSym);
  emit breakpointsChanged();
  return true;
}

bool BreakpointManager::setSymbolicBreakpointEnabled(const QString& symbol, bool enabled) {
  const QString cleanSym = normalizeSymbolName(symbol);
  for (auto& bc : m_symbolicBreakpoints) {
    if (bc.symbol == cleanSym) {
      if (bc.enabled == enabled) return true;
      bc.enabled = enabled;
      syncSymbolicToEventRegistry(cleanSym, bc.rankFilter, bc.condition, bc.pending, enabled);
      emit breakpointsChanged();
      return true;
    }
  }
  return false;
}

void BreakpointManager::clearSymbolicBreakpoints() {
  if (m_symbolicBreakpoints.isEmpty()) return;
  for (const auto& bc : std::as_const(m_symbolicBreakpoints)) removeSymbolicFromEventRegistry(bc.symbol);
  m_symbolicBreakpoints.clear();
  emit breakpointsChanged();
}

bool BreakpointManager::addLogpoint(const QString& targetOrFile,
                                    int line,
                                    const QString& logTemplate,
                                    int rankFilter,
                                    const QString& condition,
                                    bool autoContinue) {
  const QString cleanTarget = targetOrFile.trimmed();
  const QString cleanTpl = logTemplate.trimmed();
  if (cleanTarget.isEmpty() || cleanTpl.isEmpty()) return false;
  const bool isFileLine = (line > 0);
  const QString absFile = isFileLine ? QFileInfo(cleanTarget).absoluteFilePath() : QString();
  const QString sym = isFileLine ? QString() : cleanTarget;

  for (auto& existing : m_logpoints) {
    if ((isFileLine && existing.file == absFile && existing.line == line) ||
        (!isFileLine && existing.symbol == sym)) {
      existing.logTemplate = cleanTpl;
      existing.logMessage = cleanTpl;
      existing.rankFilter = rankFilter;
      existing.condition = condition.trimmed();
      existing.isLogpoint = true;
      existing.autoContinue = autoContinue;
      existing.enabled = true;
      syncLogpointToEventRegistry(existing);
      emit breakpointsChanged();
      return true;
    }
  }
  BreakpointConfig bc;
  bc.file = absFile;
  bc.line = isFileLine ? line : 0;
  bc.symbol = sym;
  bc.pending = !isFileLine;
  bc.rankFilter = rankFilter;
  bc.condition = condition.trimmed();
  bc.logMessage = cleanTpl;
  bc.logTemplate = cleanTpl;
  bc.isLogpoint = true;
  bc.autoContinue = autoContinue;
  bc.enabled = true;
  syncLogpointToEventRegistry(bc);
  m_logpoints.append(std::move(bc));
  emit breakpointsChanged();
  return true;
}

bool BreakpointManager::removeLogpoint(const QString& targetOrFile, int line) {
  const QString cleanTarget = targetOrFile.trimmed();
  const bool isFileLine = (line > 0);
  const QString absFile = isFileLine ? QFileInfo(cleanTarget).absoluteFilePath() : QString();
  const auto before = m_logpoints.size();
  m_logpoints.erase(
      std::remove_if(m_logpoints.begin(), m_logpoints.end(), [&](const BreakpointConfig& bc) {
        return isFileLine ? (bc.file == absFile && bc.line == line) : (bc.symbol == cleanTarget);
      }),
      m_logpoints.end());
  if (m_logpoints.size() == before) return false;
  auto& reg = execution::EventPointRegistry::instance();
  execution::EventPointFilter f;
  f.type = execution::EventPointType::Tracepoint;
  for (const auto& ep : reg.query(f)) {
    const bool match = isFileLine ? (ep.file == absFile && ep.line == line) : (ep.symbol == cleanTarget);
    if (match) (void)reg.removeEventPoint(ep.id);
  }
  emit breakpointsChanged();
  return true;
}

void BreakpointManager::clearLogpoints() {
  if (m_logpoints.isEmpty()) return;
  auto& reg = execution::EventPointRegistry::instance();
  execution::EventPointFilter f;
  f.type = execution::EventPointType::Tracepoint;
  for (const auto& ep : reg.query(f)) (void)reg.removeEventPoint(ep.id);
  m_logpoints.clear();
  emit breakpointsChanged();
}

QString BreakpointManager::formatDisplayLabel(const BreakpointConfig& bc) {
  const QString loc = !bc.symbol.trimmed().isEmpty()
                          ? bc.symbol.trimmed()
                          : QStringLiteral("%1:%2").arg(QFileInfo(bc.file).fileName()).arg(bc.line);
  if (bc.isLogpoint || !bc.logTemplate.isEmpty() || !bc.logMessage.isEmpty()) {
    const QString tpl = !bc.logTemplate.isEmpty() ? bc.logTemplate : bc.logMessage;
    return QStringLiteral("[log] %1 -> \"%2\"").arg(loc, tpl);
  }
  return loc;
}

void BreakpointManager::recordTraceTelemetry(int rank, const QString& target, const QString& message,
                                             bool syncExecutionControl) {
  TraceTelemetryRecord rec;
  rec.timestampMs = QDateTime::currentMSecsSinceEpoch();
  rec.rank = rank;
  rec.target = target;
  rec.message = message;
  if (m_traceTelemetry.size() >= 4096) m_traceTelemetry.removeFirst();
  m_traceTelemetry.append(rec);

  if (syncExecutionControl) {
    execution::HitHistoryRecord histRec;
    histRec.type = execution::EventPointType::Tracepoint;
    histRec.displayCode = QStringLiteral("TP");
    histRec.target = target;
    histRec.rank = rank;
    histRec.timestampMs = rec.timestampMs;
    histRec.suspended = false;
    histRec.formattedLog = message;
    auto& reg = execution::EventPointRegistry::instance();
    for (const auto& ep : reg.allEventPoints()) {
      if (ep.type == execution::EventPointType::Tracepoint && ep.effectiveTargetLabel() == target) {
        histRec.eventPointId = ep.id;
        histRec.displayCode = ep.displayCode;
        histRec.hitNumber = reg.incrementHitCount(ep.id);
        break;
      }
    }
    (void)execution::HitHistoryStore::instance().append(std::move(histRec));
  }

  emit traceTelemetryRecorded(rec);
}

void BreakpointManager::clearTraceTelemetry() {
  m_traceTelemetry.clear();
}

void BreakpointManager::saveToConfig(const QString& targetExecutable) const {
  auto& cfg = ConfigManager::instance();
  QList<BreakpointConfig> merged;
  for (const auto& existing : cfg.breakpointConfigs(targetExecutable)) {
    if (!existing.isLogpoint && existing.logMessage.isEmpty() &&
        existing.symbol.trimmed().isEmpty() && !existing.file.trimmed().isEmpty() && existing.line > 0) {
      merged.append(existing);
    }
  }
  for (const auto& symBp : m_symbolicBreakpoints) {
    if (!symBp.symbol.trimmed().isEmpty()) merged.append(symBp);
  }
  for (const auto& lp : m_logpoints) {
    merged.append(lp);
  }
  cfg.saveBreakpointConfigs(merged, targetExecutable);
}

void BreakpointManager::loadFromConfig(const QString& targetExecutable) {
  m_symbolicBreakpoints.clear();
  m_logpoints.clear();
  for (const auto& bc : ConfigManager::instance().breakpointConfigs(targetExecutable)) {
    if (bc.isLogpoint || !bc.logMessage.isEmpty()) {
      m_logpoints.append(bc);
      syncLogpointToEventRegistry(bc);
    } else if (!bc.symbol.trimmed().isEmpty()) {
      BreakpointConfig norm = bc;
      norm.symbol = normalizeSymbolName(bc.symbol);
      if (norm.symbol.isEmpty()) continue;
      m_symbolicBreakpoints.append(norm);
      syncSymbolicToEventRegistry(norm.symbol, norm.rankFilter, norm.condition, norm.pending, norm.enabled);
    }
  }
  emit breakpointsChanged();
}

void BreakpointManager::syncToCoordinator(IBackendCoordinator* coordinator) const {
  if (!coordinator) return;
  for (const auto& bc : m_symbolicBreakpoints) {
    if (bc.symbol.trimmed().isEmpty()) continue;
    coordinator->setSymbolicBreakpoint(bc.symbol, bc.condition, bc.rankFilter, bc.pending);
    if (!bc.enabled) {
      coordinator->setSymbolicBreakpointEnabled(bc.symbol, false);
    }
  }
  for (const auto& lp : m_logpoints) {
    const QString tpl = !lp.logTemplate.isEmpty() ? lp.logTemplate : lp.logMessage;
    if (!lp.file.isEmpty() && lp.line > 0) {
      coordinator->setBreakpoint(lp.file, lp.line, lp.condition, lp.rankFilter);
      coordinator->configureBreakpointOptions(lp.file, lp.line, lp.ignoreCount, tpl);
    } else if (!lp.symbol.trimmed().isEmpty()) {
      coordinator->setSymbolicBreakpoint(lp.symbol, lp.condition, lp.rankFilter, lp.pending);
    }
  }
}

}  // namespace gridlock::core
