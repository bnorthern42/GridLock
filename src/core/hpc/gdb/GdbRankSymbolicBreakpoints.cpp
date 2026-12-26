/**
 * @file GdbRankSymbolicBreakpoints.cpp
 * @brief Symbolic/pending function breakpoint management and cached breakpoint flush for GdbRankCoordinator.
 */

#include "GdbRankCoordinator.hpp"
#include "../../managers/BreakpointManager.hpp"
#include "../../managers/ConfigManager.hpp"
#include "../../utils/SourcePathMapper.hpp"

#include <algorithm>

#include <QFileInfo>

namespace gridlock {
namespace detail {
QString buildBreakInsertCmd(const QString& file, int line, const QString& condition,
                            int ignoreCount = 0, core::BreakInsertFlags insertFlags = core::BreakInsertFlag::None);
}  // namespace detail

void GdbRankCoordinator::clearBreakpoints() {
  m_pendingBreakpoints.clear();
  m_pendingAddressBreakpoints.clear();
  m_rankBreakpointAddresses.clear();
  m_rankSlidBreakpointIds.clear();
  m_pendingRegexBreakpoints.clear();
  m_regexCreatedBreakpoints.clear();
  m_breakpointExtras.clear();
  m_breakpointsCleared = true;
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    const int r = static_cast<int>(i);
    QSet<int> protectedIds;
    if (m_watchpointIds.contains(r)) {
      for (auto it = m_watchpointIds[r].constBegin(); it != m_watchpointIds[r].constEnd(); ++it) {
        if (it.value() > 0) protectedIds.insert(it.value());
      }
    }
    for (const auto& tc : std::as_const(m_trackedCatchpoints)) {
      const int cid = tc.rankGdbIds.value(r, 0);
      if (cid > 0) protectedIds.insert(cid);
    }
    QList<int> idsToDelete;
    QSet<int> seen;
    auto collectId = [&](int id) {
      if (id > 0 && !protectedIds.contains(id) && !seen.contains(id)) {
        seen.insert(id);
        idsToDelete.append(id);
      }
    };
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it) {
      collectId(it.key());
    }
    if (m_symbolicBreakpointIds.contains(r)) {
      for (auto it = m_symbolicBreakpointIds[r].constBegin(); it != m_symbolicBreakpointIds[r].constEnd(); ++it) {
        for (int id : it.value()) collectId(id);
      }
      m_symbolicBreakpointIds.remove(r);
    }
    for (int id : m_rankTemporaryBkptIds.take(r)) collectId(id);
    m_processes[i]->state.breakpoints.clear();
    if (!idsToDelete.isEmpty()) {
      std::sort(idsToDelete.begin(), idsToDelete.end());
      QStringList idStrs;
      idStrs.reserve(idsToDelete.size());
      for (int id : idsToDelete) idStrs.append(QString::number(id));
      queueOrWriteCmd(r, QStringLiteral("-break-delete %1\n").arg(idStrs.join(QLatin1Char(' '))));
    }
  }
  m_symbolicBreakpointIds.clear();
  m_rankTemporaryBkptIds.clear();
}

void GdbRankCoordinator::setSymbolicBreakpoint(const QString& symbol, const QString& condition, int rankFilter, bool pending) {
  setSymbolicBreakpointForRanks(symbol, condition, {rankFilter}, pending);
}

void GdbRankCoordinator::setSymbolicBreakpointForRanks(const QString& symbol,
                                                       const QString& condition,
                                                       const QVector<int>& rankTargets,
                                                       bool pending) {
  if (rankTargets.isEmpty()) return;
  const bool allRanks = rankTargets.contains(-1);
  QSet<int> targetSet;
  if (!allRanks) {
    for (int rf : rankTargets) {
      if (rf >= 0) targetSet.insert(rf);
    }
    if (targetSet.isEmpty()) return;
  }
  const QString cleanSym = normalizeSymbolicName(symbol);
  const core::BreakInsertFlags symFlags = pending ? core::BreakInsertFlag::Pending : core::BreakInsertFlag::None;
  const QString cmd = core::BreakpointManager::formatSymbolicBreakInsertMi(cleanSym, condition, 0, symFlags);
  if (cmd.isEmpty()) return;
  m_breakpointsCleared = false;
  m_pendingBreakpoints.erase(
      std::remove_if(m_pendingBreakpoints.begin(), m_pendingBreakpoints.end(),
                     [&](const PendingBreakpoint& bp) { return !bp.symbol.isEmpty() && bp.symbol == cleanSym; }),
      m_pendingBreakpoints.end());
  QVector<int> orderedTargets;
  if (allRanks) {
    orderedTargets.append(-1);
  } else {
    orderedTargets = QVector<int>(targetSet.begin(), targetSet.end());
    std::sort(orderedTargets.begin(), orderedTargets.end());
  }
  static constexpr size_t kMaxPendingBreakpoints = 2048;
  for (int rf : orderedTargets) {
    PendingBreakpoint pb;
    pb.condition = condition.trimmed();
    pb.rankFilter = rf;
    pb.enabled = true;
    pb.symbol = cleanSym;
    pb.pending = pending;
    if (m_pendingBreakpoints.size() >= kMaxPendingBreakpoints) {
      m_pendingBreakpoints.erase(m_pendingBreakpoints.begin());
    }
    m_pendingBreakpoints.push_back(std::move(pb));
  }

  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    const int r = static_cast<int>(i);
    QSet<int> existingIds = m_symbolicBreakpointIds[r].take(cleanSym);
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it) {
      if (it.value() == cleanSym) existingIds.insert(it.key());
    }
    for (int id : existingIds) {
      if (!isRankValidForGen(r, sessionGen)) return;
      m_processes[i]->state.breakpoints.remove(id);
      queueOrWriteCmd(r, QStringLiteral("-break-delete %1\n").arg(id));
    }
    if (!allRanks && !targetSet.contains(r)) continue;
    if (isRankValidForGen(r, sessionGen)) queueOrWriteCmd(r, cmd);
  }
}

void GdbRankCoordinator::removeSymbolicBreakpoint(const QString& symbol) {
  const QString cleanSym = normalizeSymbolicName(symbol);
  if (cleanSym.isEmpty()) return;
  m_pendingBreakpoints.erase(
      std::remove_if(m_pendingBreakpoints.begin(), m_pendingBreakpoints.end(),
                     [&](const PendingBreakpoint& bp) { return !bp.symbol.isEmpty() && bp.symbol == cleanSym; }),
      m_pendingBreakpoints.end());
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    const int r = static_cast<int>(i);
    QSet<int> ids = m_symbolicBreakpointIds[r].take(cleanSym);
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it) {
      if (it.value() == cleanSym) ids.insert(it.key());
    }
    for (int id : ids) {
      if (!isRankValidForGen(r, sessionGen)) return;
      m_processes[i]->state.breakpoints.remove(id);
      queueOrWriteCmd(r, QStringLiteral("-break-delete %1\n").arg(id));
    }
  }
}

void GdbRankCoordinator::setSymbolicBreakpointEnabled(const QString& symbol, bool enabled) {
  const QString cleanSym = normalizeSymbolicName(symbol);
  if (cleanSym.isEmpty()) return;
  for (auto& bp : m_pendingBreakpoints) {
    if (!bp.symbol.isEmpty() && normalizeSymbolicName(bp.symbol) == cleanSym) bp.enabled = enabled;
  }
  const QString verb = enabled ? QStringLiteral("-break-enable") : QStringLiteral("-break-disable");
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    const int r = static_cast<int>(i);
    QSet<int> ids = m_symbolicBreakpointIds.value(r).value(cleanSym);
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it) {
      if (normalizeSymbolicName(it.value()) == cleanSym) ids.insert(it.key());
    }
    QList<int> sortedIds = ids.values();
    std::sort(sortedIds.begin(), sortedIds.end());
    for (int id : sortedIds) {
      if (!isRankValidForGen(r, sessionGen)) return;
      queueOrWriteCmd(r, QStringLiteral("%1 %2\n").arg(verb).arg(id));
    }
  }
}

bool GdbRankCoordinator::hasSymbolicBreakpoint(const QString& symbol) const {
  const QString cleanSym = normalizeSymbolicName(symbol);
  if (cleanSym.isEmpty()) return false;
  for (const auto& bp : m_pendingBreakpoints) {
    if (!bp.symbol.isEmpty() && normalizeSymbolicName(bp.symbol) == cleanSym) return true;
  }
  for (auto it = m_symbolicBreakpointIds.constBegin(); it != m_symbolicBreakpointIds.constEnd(); ++it) {
    if (!it.value().value(cleanSym).isEmpty()) return true;
  }
  for (const auto& rp : m_processes) {
    if (!rp) continue;
    for (auto it = rp->state.breakpoints.constBegin(); it != rp->state.breakpoints.constEnd(); ++it) {
      if (normalizeSymbolicName(it.value()) == cleanSym) return true;
    }
  }
  return false;
}

void GdbRankCoordinator::flushCachedBreakpoints(int rankId) {
  const uint64_t sessionGen = m_sessionGeneration;
  auto rankStillAlive = [&]() -> bool {
    return isRankValidForGen(rankId, sessionGen) && !m_processes[rankId]->crashed &&
           !m_processes[rankId]->state.isExited();
  };
  if (!rankStillAlive()) return;
  int count = 0;
  if (!m_breakpointsCleared) {
    QHash<QString, core::BreakpointConfig> metaByKey;
    QList<core::BreakpointConfig> symbolicBps;
    for (const auto& bc : core::ConfigManager::instance().breakpointConfigs(m_currentBinaryPath)) {
      if (!bc.symbol.trimmed().isEmpty()) symbolicBps.append(bc);
      else metaByKey.insert(QStringLiteral("%1:%2").arg(QFileInfo(bc.file).absoluteFilePath()).arg(bc.line), bc);
    }
    for (const auto& pb : m_pendingBreakpoints) {
      if (!pb.symbol.trimmed().isEmpty()) {
        core::BreakpointConfig sbc;
        sbc.symbol = pb.symbol.trimmed();
        sbc.pending = pb.pending;
        sbc.rankFilter = pb.rankFilter;
        sbc.condition = pb.condition;
        sbc.ignoreCount = pb.ignoreCount;
        sbc.enabled = pb.enabled;
        bool replaced = false;
        for (auto& existing : symbolicBps) {
          if (existing.symbol == sbc.symbol) { existing = sbc; replaced = true; break; }
        }
        if (!replaced) symbolicBps.append(std::move(sbc));
        continue;
      }
      core::BreakpointConfig bc;
      bc.file = QFileInfo(pb.file).absoluteFilePath();
      bc.line = pb.line;
      bc.rankFilter = pb.rankFilter;
      bc.condition = pb.condition;
      bc.ignoreCount = pb.ignoreCount;
      bc.logMessage = pb.logMessage;
      bc.enabled = pb.enabled;
      metaByKey.insert(QStringLiteral("%1:%2").arg(bc.file).arg(bc.line), bc);
    }
    for (const auto& sbc : symbolicBps) {
      if (!rankStillAlive()) return;
      if (sbc.rankFilter >= 0 && sbc.rankFilter != rankId) continue;
      bool alreadyInserted = !m_symbolicBreakpointIds.value(rankId).value(sbc.symbol).isEmpty();
      if (!alreadyInserted) {
        for (const QString& ex : m_processes[rankId]->state.breakpoints) {
          if (ex == sbc.symbol) { alreadyInserted = true; break; }
        }
      }
      if (alreadyInserted) continue;
      core::BreakInsertFlags sbcFlags = core::BreakInsertFlag::None;
      if (!sbc.enabled) sbcFlags |= core::BreakInsertFlag::Disabled;
      if (sbc.pending) sbcFlags |= core::BreakInsertFlag::Pending;
      const QString cmd = core::BreakpointManager::formatSymbolicBreakInsertMi(
          sbc.symbol, sbc.condition, sbc.ignoreCount, sbcFlags);
      if (!cmd.isEmpty()) { writeCmd(rankId, cmd); ++count; }
    }
    if (!rankStillAlive()) return;
    auto bps = core::ConfigManager::instance().breakpoints(m_currentBinaryPath);
    for (auto mit = metaByKey.constBegin(); mit != metaByKey.constEnd(); ++mit) {
      bps[mit.value().file].insert(mit.value().line);
    }
    for (auto it = bps.constBegin(); it != bps.constEnd(); ++it) {
      const QString absFile = QFileInfo(it.key()).absoluteFilePath();
      for (int line : *it) {
        if (!rankStillAlive()) return;
        const auto cfg = metaByKey.value(QStringLiteral("%1:%2").arg(absFile).arg(line));
        if (cfg.rankFilter >= 0 && cfg.rankFilter != rankId) continue;
        const QString locFull = QStringLiteral("%1:%2").arg(absFile).arg(line);
        const QString locBase = QStringLiteral("%1:%2").arg(QFileInfo(absFile).fileName()).arg(line);
        bool alreadyInserted = false;
        for (const QString& ex : m_processes[rankId]->state.breakpoints) {
          if (ex == locFull || ex == locBase) { alreadyInserted = true; break; }
        }
        if (alreadyInserted) continue;
        writeCmd(rankId, detail::buildBreakInsertCmd(absFile, line, cfg.condition, cfg.ignoreCount,
                                                     cfg.enabled ? core::BreakInsertFlag::None : core::BreakInsertFlag::Disabled));
        count++;
      }
    }
  }
  if (!rankStillAlive()) return;
  if (count == 0) {
    writeCmd(rankId, "-exec-continue\n");
    if (!rankStillAlive()) return;
    auto* cur = m_processes[rankId].get();
    cur->state.currentState = RankExecutionState::Running;
    cur->state.registers.remove(16);
    cur->state.currentFunction.clear();
    cur->state.currentFile.clear();
    cur->state.currentLine = 0;
    cur->state.userAnchorAddress = 0ULL;
    cur->state.userAnchorFile.clear();
    cur->state.userAnchorLine = 0;
  } else {
    auto* cur = m_processes[rankId].get();
    cur->state.pendingBreakpoints = count;
    cur->state.currentState = RankExecutionState::SyncFlushing;
  }
}

void GdbRankCoordinator::syncSourceSubstitutionsToAllRanks() {
  const QStringList cmds = core::utils::SourcePathMapper::buildGdbSubstitutePathCommands(
      core::ConfigManager::instance().sourceSubstitutions());
  if (cmds.isEmpty()) return;
  for (int i = 0; i < static_cast<int>(m_processes.size()); ++i) {
    if (!m_processes[static_cast<size_t>(i)]) continue;
    for (const QString& cmd : cmds) {
      queueOrWriteCmd(i, cmd);
    }
  }
}

}  // namespace gridlock
