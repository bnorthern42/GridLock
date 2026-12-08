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

void GdbRankCoordinator::setSymbolicBreakpoint(const QString& symbol, const QString& condition, int rankFilter, bool pending) {
  const QString cleanSym = symbol.trimmed();
  const core::BreakInsertFlags symFlags = pending ? core::BreakInsertFlag::Pending : core::BreakInsertFlag::None;
  const QString cmd = core::BreakpointManager::formatSymbolicBreakInsertMi(cleanSym, condition, 0, symFlags);
  if (cmd.isEmpty()) return;
  m_breakpointsCleared = false;
  m_pendingBreakpoints.erase(
      std::remove_if(m_pendingBreakpoints.begin(), m_pendingBreakpoints.end(),
                     [&](const PendingBreakpoint& bp) { return !bp.symbol.isEmpty() && bp.symbol == cleanSym; }),
      m_pendingBreakpoints.end());
  PendingBreakpoint pb;
  pb.condition = condition.trimmed();
  pb.rankFilter = rankFilter;
  pb.enabled = true;
  pb.symbol = cleanSym;
  pb.pending = pending;
  static constexpr size_t kMaxPendingBreakpoints = 2048;
  if (m_pendingBreakpoints.size() >= kMaxPendingBreakpoints) {
    m_pendingBreakpoints.erase(m_pendingBreakpoints.begin());
  }
  m_pendingBreakpoints.push_back(std::move(pb));

  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    QList<int> existingIds;
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it) {
      if (it.value() == cleanSym) existingIds.append(it.key());
    }
    for (int id : existingIds) {
      if (!isRankValidForGen(static_cast<int>(i), sessionGen)) return;
      m_processes[i]->state.breakpoints.remove(id);
      queueOrWriteCmd(static_cast<int>(i), QStringLiteral("-break-delete %1\n").arg(id));
    }
    if (rankFilter >= 0 && rankFilter != static_cast<int>(i)) continue;
    if (isRankValidForGen(static_cast<int>(i), sessionGen)) queueOrWriteCmd(static_cast<int>(i), cmd);
  }
}

void GdbRankCoordinator::removeSymbolicBreakpoint(const QString& symbol) {
  const QString cleanSym = symbol.trimmed();
  if (cleanSym.isEmpty()) return;
  m_pendingBreakpoints.erase(
      std::remove_if(m_pendingBreakpoints.begin(), m_pendingBreakpoints.end(),
                     [&](const PendingBreakpoint& bp) { return !bp.symbol.isEmpty() && bp.symbol == cleanSym; }),
      m_pendingBreakpoints.end());
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    QList<int> ids;
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it) {
      if (it.value() == cleanSym) ids.append(it.key());
    }
    for (int id : ids) {
      if (!isRankValidForGen(static_cast<int>(i), sessionGen)) return;
      m_processes[i]->state.breakpoints.remove(id);
      queueOrWriteCmd(static_cast<int>(i), QStringLiteral("-break-delete %1\n").arg(id));
    }
  }
}

void GdbRankCoordinator::setSymbolicBreakpointEnabled(const QString& symbol, bool enabled) {
  const QString cleanSym = symbol.trimmed();
  if (cleanSym.isEmpty()) return;
  for (auto& bp : m_pendingBreakpoints) {
    if (!bp.symbol.isEmpty() && bp.symbol == cleanSym) bp.enabled = enabled;
  }
  const QString verb = enabled ? QStringLiteral("-break-enable") : QStringLiteral("-break-disable");
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    QList<int> ids;
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it) {
      if (it.value() == cleanSym) ids.append(it.key());
    }
    for (int id : ids) {
      if (!isRankValidForGen(static_cast<int>(i), sessionGen)) return;
      queueOrWriteCmd(static_cast<int>(i), QStringLiteral("%1 %2\n").arg(verb).arg(id));
    }
  }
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
      bool alreadyInserted = false;
      for (const QString& ex : m_processes[rankId]->state.breakpoints) {
        if (ex == sbc.symbol) { alreadyInserted = true; break; }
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
