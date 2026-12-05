/**
 * @file BreakpointManager.cpp
 * @brief Implementation of symbolic function breakpoint management, MI formatting, and persistence.
 */

#include "BreakpointManager.hpp"

#include "../hpc/IBackendCoordinator.hpp"

#include <algorithm>

namespace gridlock::core {

namespace {

QString escapeSingleQuotedGdbSymbol(const QString& symbol) {
  QString out;
  out.reserve(symbol.size() + 4);
  for (const QChar c : symbol) {
    if (c == QChar('\0') || c == QLatin1Char('\n') || c == QLatin1Char('\r')) continue;
    if (c == QLatin1Char('\\')) out += QStringLiteral("\\\\");
    else if (c == QLatin1Char('\'')) out += QStringLiteral("\\'");
    else out += c;
  }
  return out;
}

QString escapeMiDoubleQuoted(const QString& str) {
  QString res;
  res.reserve(str.size() + 4);
  for (const QChar c : str) {
    if (c == QChar('\0')) continue;
    if (c == QLatin1Char('\\')) res += QStringLiteral("\\\\");
    else if (c == QLatin1Char('"')) res += QStringLiteral("\\\"");
    else if (c == QLatin1Char('\n')) res += QStringLiteral("\\n");
    else if (c == QLatin1Char('\r')) res += QStringLiteral("\\r");
    else if (c == QLatin1Char('\t')) res += QStringLiteral("\\t");
    else res += c;
  }
  return QStringLiteral("\"") + res + QStringLiteral("\"");
}

}  // namespace

BreakpointManager::BreakpointManager(QObject* parent) : QObject(parent) {}

BreakpointManager& BreakpointManager::instance() {
  static BreakpointManager inst;
  return inst;
}

QString BreakpointManager::formatSymbolicBreakInsertMi(const QString& symbol,
                                                       const QString& condition,
                                                       int ignoreCount,
                                                       bool temporary,
                                                       bool disabled,
                                                       bool pending) {
  const QString cleanSym = symbol.trimmed();
  if (cleanSym.isEmpty() || cleanSym.contains(QChar('\0')) ||
      cleanSym.contains(QLatin1Char('\n')) || cleanSym.contains(QLatin1Char('\r'))) {
    return QString();
  }
  const QString escaped = escapeSingleQuotedGdbSymbol(cleanSym);
  QString flags;
  if (temporary) flags += QStringLiteral("-t ");
  if (disabled) flags += QStringLiteral("-d ");
  if (ignoreCount > 0) flags += QStringLiteral("-i %1 ").arg(ignoreCount);
  if (!condition.trimmed().isEmpty()) {
    flags += QStringLiteral("-c %1 ").arg(escapeMiDoubleQuoted(condition.trimmed()));
  }
  if (pending) flags += QStringLiteral("-f ");
  return QStringLiteral("-break-insert %1'%2'\n").arg(flags, escaped);
}

bool BreakpointManager::addSymbolicBreakpoint(const QString& symbol,
                                              int rankFilter,
                                              const QString& condition,
                                              bool pending) {
  const QString cleanSym = symbol.trimmed();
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
  emit breakpointsChanged();
  return true;
}

bool BreakpointManager::removeSymbolicBreakpoint(const QString& symbol) {
  const QString cleanSym = symbol.trimmed();
  if (cleanSym.isEmpty()) return false;
  const auto before = m_symbolicBreakpoints.size();
  m_symbolicBreakpoints.erase(
      std::remove_if(m_symbolicBreakpoints.begin(), m_symbolicBreakpoints.end(),
                     [&](const BreakpointConfig& bc) { return bc.symbol == cleanSym; }),
      m_symbolicBreakpoints.end());
  if (m_symbolicBreakpoints.size() == before) return false;
  emit breakpointsChanged();
  return true;
}

bool BreakpointManager::setSymbolicBreakpointEnabled(const QString& symbol, bool enabled) {
  const QString cleanSym = symbol.trimmed();
  for (auto& bc : m_symbolicBreakpoints) {
    if (bc.symbol == cleanSym) {
      if (bc.enabled == enabled) return true;
      bc.enabled = enabled;
      emit breakpointsChanged();
      return true;
    }
  }
  return false;
}

void BreakpointManager::clearSymbolicBreakpoints() {
  if (m_symbolicBreakpoints.isEmpty()) return;
  m_symbolicBreakpoints.clear();
  emit breakpointsChanged();
}

void BreakpointManager::saveToConfig(const QString& targetExecutable) const {
  auto& cfg = ConfigManager::instance();
  QList<BreakpointConfig> merged;
  for (const auto& existing : cfg.breakpointConfigs(targetExecutable)) {
    if (existing.symbol.trimmed().isEmpty() && !existing.file.trimmed().isEmpty() && existing.line > 0) {
      merged.append(existing);
    }
  }
  for (const auto& symBp : m_symbolicBreakpoints) {
    if (!symBp.symbol.trimmed().isEmpty()) merged.append(symBp);
  }
  cfg.saveBreakpointConfigs(merged, targetExecutable);
}

void BreakpointManager::loadFromConfig(const QString& targetExecutable) {
  m_symbolicBreakpoints.clear();
  for (const auto& bc : ConfigManager::instance().breakpointConfigs(targetExecutable)) {
    if (!bc.symbol.trimmed().isEmpty()) {
      m_symbolicBreakpoints.append(bc);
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
}

}  // namespace gridlock::core
