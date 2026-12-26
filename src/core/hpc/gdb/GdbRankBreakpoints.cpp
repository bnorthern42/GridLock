/**
 * @file GdbRankBreakpoints.cpp
 * @brief Breakpoint, data watchpoint, and catchpoint MI command builders and state trackers for GdbRankCoordinator.
 */

#include "GdbRankCoordinator.hpp"
#include "GdbMiParser.hpp"
#include "../../managers/BreakpointManager.hpp"

#include <algorithm>

#include <QFileInfo>

namespace gridlock {

namespace detail {

bool validateSafeDebuggerInput(const QString& rawInput);
QString escapeGdbMiString(const QString& str);
QString normalizeBreakpointPathKey(const QString& path);
bool pathsMatchBreakpointFile(const QString& aRaw, const QString& bRaw);

/** @brief Builds a GDB/MI `-break-insert` command string for quoted/escaped `file:line`, optional condition, ignoreCount, `-t`, and `-d`. */
QString buildBreakInsertCmd(const QString& file, int line, const QString& condition,
                            int ignoreCount = 0, core::BreakInsertFlags insertFlags = core::BreakInsertFlag::None) {
  const QString loc = escapeGdbMiString(QStringLiteral("%1:%2").arg(file, QString::number(line)));
  const QString flags = QStringLiteral("%1%2%3")
                            .arg(insertFlags.testFlag(core::BreakInsertFlag::Temporary) ? QStringLiteral("-t ") : QString(),
                                 insertFlags.testFlag(core::BreakInsertFlag::Disabled) ? QStringLiteral("-d ") : QString(),
                                 ignoreCount > 0 ? QStringLiteral("-i %1 ").arg(ignoreCount) : QString());
  if (!condition.trimmed().isEmpty()) {
    return QStringLiteral("-break-insert %1-c %2 %3\n")
        .arg(flags, escapeGdbMiString(condition.trimmed()), loc);
  }
  return QStringLiteral("-break-insert %1-f %2\n").arg(flags, loc);
}

}  // namespace detail

namespace {

bool matchesBkptLocation(const QString& recorded, const QString& locFull, const QString& locBase) {
  if (recorded == locFull) return true;
  const int recColon = recorded.lastIndexOf(QLatin1Char(':'));
  const int tgtColon = locFull.lastIndexOf(QLatin1Char(':'));
  if (recColon <= 0 || tgtColon <= 0) return recorded == locBase;
  const QString recLine = recorded.mid(recColon + 1);
  const QString tgtLine = locFull.mid(tgtColon + 1);
  if (recLine != tgtLine) return false;
  return detail::pathsMatchBreakpointFile(recorded.left(recColon), locFull.left(tgtColon));
}

}  // namespace

bool GdbRankCoordinator::parseBreakpointMiRecord(const QString& line, ResolvedBreakpointInfo* out) {
  if (!out) return false;
  if (!line.startsWith(QLatin1String("^done,bkpt={")) &&
      !line.startsWith(QLatin1String("=breakpoint-created,bkpt={")) &&
      !line.startsWith(QLatin1String("=breakpoint-modified,bkpt={"))) {
    return false;
  }
  static const QRegularExpression idRe(QStringLiteral("number=\"(\\d+)\""));
  static const QRegularExpression addrRe(QStringLiteral("addr=\"0x([0-9a-fA-F]+)\""));
  static const QRegularExpression fullRe(QStringLiteral("fullname=\"((?:\\\\.|[^\"])*)\""));
  static const QRegularExpression fileRe(QStringLiteral("\\bfile=\"((?:\\\\.|[^\"])*)\""));
  static const QRegularExpression lnRe(QStringLiteral("\\bline=\"(\\d+)\""));
  static const QRegularExpression origRe(QStringLiteral("(?:original-location|pending)=\"((?:\\\\.|[^\"])*)\""));
  static const QRegularExpression locRe(QStringLiteral("^(.+):(\\d+)$"));
  static const QRegularExpression starAddrRe(QStringLiteral("^\\*\\s*0x([0-9a-fA-F]+)$"));

  const auto idM = idRe.match(line);
  if (!idM.hasMatch()) return false;

  auto unescapeAndStripQuotes = [](QString s) {
    s.replace(QStringLiteral("\\\""), QStringLiteral("\"")).replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
    s = s.trimmed();
    if (s.size() >= 2 && ((s.startsWith(QLatin1Char('"')) && s.endsWith(QLatin1Char('"'))) ||
                          (s.startsWith(QLatin1Char('\'')) && s.endsWith(QLatin1Char('\''))))) {
      s = s.mid(1, s.size() - 2).trimmed();
    }
    return s;
  };

  ResolvedBreakpointInfo info;
  info.backendId = idM.captured(1).toInt();
  info.isTemporary = line.contains(QStringLiteral("disp=\"del\""));
  info.isModified = line.startsWith(QLatin1String("=breakpoint-modified"));

  if (const auto addrM = addrRe.match(line); addrM.hasMatch()) {
    bool ok = false;
    const uint64_t parsed = addrM.captured(1).toULongLong(&ok, 16);
    if (ok) info.resolvedAddress = parsed;
  }
  if (const auto fm = fullRe.match(line); fm.hasMatch()) {
    info.resolvedFile = unescapeAndStripQuotes(fm.captured(1));
  } else if (const auto fm2 = fileRe.match(line); fm2.hasMatch()) {
    info.resolvedFile = unescapeAndStripQuotes(fm2.captured(1));
  }
  if (const auto lm = lnRe.match(line); lm.hasMatch()) {
    info.resolvedLine = lm.captured(1).toInt();
  }
  if (const auto om = origRe.match(line); om.hasMatch()) {
    const QString orig = unescapeAndStripQuotes(om.captured(1));
    if (const auto sm = starAddrRe.match(orig); sm.hasMatch()) {
      info.isAddressBreakpoint = true;
      if (info.resolvedAddress == 0ULL) {
        bool ok = false;
        const uint64_t parsed = sm.captured(1).toULongLong(&ok, 16);
        if (ok) info.resolvedAddress = parsed;
      }
    } else if (const auto locM = locRe.match(orig); locM.hasMatch()) {
      info.requestedFile = unescapeAndStripQuotes(locM.captured(1));
      info.requestedLine = locM.captured(2).toInt();
    }
  }
  *out = std::move(info);
  return true;
}

void GdbRankCoordinator::setAddressBreakpoint(uint64_t address, bool enabled, int rankFilter) {
  if (address == 0ULL) return;
  if (!enabled) {
    m_pendingAddressBreakpoints.remove(address);
    const QString addrLoc = QStringLiteral("*0x%1").arg(address, 0, 16);
    const uint64_t sessionGen = m_sessionGeneration;
    for (size_t i = 0; i < m_processes.size(); ++i) {
      if (m_sessionGeneration != sessionGen) return;
      if (!m_processes[i]) continue;
      const int r = static_cast<int>(i);
      QSet<int> idsToDelete;
      for (auto it = m_processes[i]->state.breakpoints.constBegin();
           it != m_processes[i]->state.breakpoints.constEnd(); ++it) {
        if (it.value().compare(addrLoc, Qt::CaseInsensitive) == 0) idsToDelete.insert(it.key());
      }
      if (m_rankBreakpointAddresses.contains(r)) {
        const auto& addrMap = m_rankBreakpointAddresses[r];
        for (auto it = addrMap.constBegin(); it != addrMap.constEnd(); ++it) {
          if (it.value() == address) idsToDelete.insert(it.key());
        }
      }
      for (int bkptId : std::as_const(idsToDelete)) {
        if (!isRankValidForGen(r, sessionGen)) return;
        m_processes[i]->state.breakpoints.remove(bkptId);
        m_rankBreakpointAddresses[r].remove(bkptId);
        m_rankTemporaryBkptIds[r].remove(bkptId);
        queueOrWriteCmd(r, QStringLiteral("-break-delete %1\n").arg(bkptId));
      }
    }
    return;
  }

  m_breakpointsCleared = false;
  m_pendingAddressBreakpoints.insert(address, rankFilter);
  const QString cmd = QStringLiteral("-break-insert *0x%1\n").arg(address, 0, 16);
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    const int r = static_cast<int>(i);
    if (rankFilter >= 0 && rankFilter != r) continue;
    if (isRankValidForGen(r, sessionGen)) queueOrWriteCmd(r, cmd);
  }
}

void GdbRankCoordinator::setBreakpoint(const QString& file, int line, const QString& condition, int rankFilter) {
  setBreakpointForRanks(file, line, condition, {rankFilter});
}

void GdbRankCoordinator::setBreakpointForRanks(const QString& file,
                                               int line,
                                               const QString& condition,
                                               const QVector<int>& rankTargets) {
  if (file.isEmpty() || line <= 0 || rankTargets.isEmpty()) return;
  const bool allRanks = rankTargets.contains(-1);
  QSet<int> targetSet;
  if (!allRanks) {
    for (int rf : rankTargets) {
      if (rf >= 0) targetSet.insert(rf);
    }
    if (targetSet.isEmpty()) return;
  }
  m_breakpointsCleared = false;
  const auto extra = m_breakpointExtras.value(QStringLiteral("%1:%2").arg(file).arg(line));
  m_pendingBreakpoints.erase(
      std::remove_if(m_pendingBreakpoints.begin(), m_pendingBreakpoints.end(),
                     [&](const PendingBreakpoint& bp) { return bp.line == line && detail::pathsMatchBreakpointFile(bp.file, file); }),
      m_pendingBreakpoints.end());
  QVector<int> orderedTargets;
  if (allRanks) {
    orderedTargets.append(-1);
  } else {
    orderedTargets = QVector<int>(targetSet.begin(), targetSet.end());
    std::sort(orderedTargets.begin(), orderedTargets.end());
  }
  for (int rf : orderedTargets) {
    QSet<int> tempRanks;
    if (extra.temporary) {
      for (size_t i = 0; i < m_processes.size(); ++i) {
        if (m_processes[i] && (rf < 0 || rf == static_cast<int>(i))) {
          tempRanks.insert(static_cast<int>(i));
        }
      }
    }
    m_pendingBreakpoints.push_back({file, condition.trimmed(), extra.logMessage, extra.commands, tempRanks, QString(),
                                    line, rf, extra.ignoreCount, extra.enabled, extra.temporary, true});
  }
  const QString locFull = QString("%1:%2").arg(file).arg(line);
  const QString locBase = QString("%1:%2").arg(QFileInfo(file).fileName()).arg(line);
  core::BreakInsertFlags insertFlags = core::BreakInsertFlag::None;
  if (extra.temporary) insertFlags |= core::BreakInsertFlag::Temporary;
  if (!extra.enabled) insertFlags |= core::BreakInsertFlag::Disabled;
  const QString cmd = detail::buildBreakInsertCmd(file, line, condition, extra.ignoreCount, insertFlags);
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    QList<int> existingIds;
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it) {
      if (matchesBkptLocation(it.value(), locFull, locBase)) existingIds.append(it.key());
    }
    for (int id : existingIds) {
      if (!isRankValidForGen(static_cast<int>(i), sessionGen)) return;
      m_processes[i]->state.breakpoints.remove(id);
      m_rankTemporaryBkptIds[static_cast<int>(i)].remove(id);
      queueOrWriteCmd(static_cast<int>(i), QStringLiteral("-break-delete %1\n").arg(id));
    }
    if (m_sessionGeneration != sessionGen) return;
    const int r = static_cast<int>(i);
    if (!allRanks && !targetSet.contains(r)) continue;
    if (isRankValidForGen(r, sessionGen)) queueOrWriteCmd(r, cmd);
  }
}

void GdbRankCoordinator::configureBreakpointOptions(const QString& file, int line, int ignoreCount, const QString& logMessage) {
  IBackendCoordinator::configureBreakpointOptions(file, line, ignoreCount, logMessage);
  const int cleanIgn = (std::max)(0, ignoreCount);
  const QString cleanLog = logMessage.trimmed();
  for (auto& bp : m_pendingBreakpoints) {
    if (bp.file == file && bp.line == line) { bp.ignoreCount = cleanIgn; bp.logMessage = cleanLog; }
  }
  const QString locFull = QString("%1:%2").arg(file).arg(line);
  const QString locBase = QString("%1:%2").arg(QFileInfo(file).fileName()).arg(line);
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    QList<int> ids;
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it)
      if (matchesBkptLocation(it.value(), locFull, locBase)) ids.append(it.key());
    for (int id : ids) {
      if (!isRankValidForGen(static_cast<int>(i), sessionGen)) return;
      queueOrWriteCmd(static_cast<int>(i), QString("-break-after %1 %2\n").arg(id).arg(cleanIgn));
    }
  }
}

void GdbRankCoordinator::setBreakpointEnabled(const QString& filePath, int line, bool enabled) {
  if (filePath.trimmed().isEmpty() || line <= 0) return;
  IBackendCoordinator::setBreakpointEnabled(filePath, line, enabled);
  const QString locFull = QStringLiteral("%1:%2").arg(filePath).arg(line), locBase = QStringLiteral("%1:%2").arg(QFileInfo(filePath).fileName()).arg(line);
  for (auto& bp : m_pendingBreakpoints)
    if (bp.line == line && detail::pathsMatchBreakpointFile(bp.file, filePath)) bp.enabled = enabled;
  const QString verb = enabled ? QStringLiteral("-break-enable") : QStringLiteral("-break-disable");
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    QList<int> ids;
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it)
      if (matchesBkptLocation(it.value(), locFull, locBase)) ids.append(it.key());
    for (int id : ids) {
      if (!isRankValidForGen(static_cast<int>(i), sessionGen)) return;
      queueOrWriteCmd(static_cast<int>(i), QStringLiteral("%1 %2\n").arg(verb).arg(id));
    }
  }
}

void GdbRankCoordinator::insertTemporaryBreakpoint(const QString& filePath, int line, const QString& condition, int targetRank) {
  const QString cleanFile = filePath.trimmed(), cleanCond = condition.trimmed();
  if (cleanFile.isEmpty() || line <= 0 || cleanFile.contains(QChar('\0')) || cleanFile.contains(QLatin1Char('\n')) ||
      cleanFile.contains(QLatin1Char('\r')) || cleanCond.contains(QChar('\0')) || cleanCond.contains(QLatin1Char('\n')) ||
      cleanCond.contains(QLatin1Char('\r'))) return;
  m_breakpointsCleared = false;
  IBackendCoordinator::insertTemporaryBreakpoint(cleanFile, line, cleanCond, targetRank);
  m_pendingBreakpoints.erase(std::remove_if(m_pendingBreakpoints.begin(), m_pendingBreakpoints.end(), [&](const PendingBreakpoint& bp) { return bp.file == cleanFile && bp.line == line; }), m_pendingBreakpoints.end());
  QSet<int> remainingRanks;
  for (size_t i = 0; i < m_processes.size(); ++i)
    if (m_processes[i] && (targetRank < 0 || targetRank == static_cast<int>(i))) remainingRanks.insert(static_cast<int>(i));
  PendingBreakpoint tempBp;
  tempBp.file = cleanFile; tempBp.line = line; tempBp.condition = cleanCond;
  tempBp.rankFilter = targetRank; tempBp.enabled = true; tempBp.temporary = true;
  tempBp.remainingRanks = remainingRanks; tempBp.pending = true;
  m_pendingBreakpoints.push_back(std::move(tempBp));
  const QString cmd = detail::buildBreakInsertCmd(cleanFile, line, cleanCond, 0, core::BreakInsertFlag::Temporary);
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (m_processes[i] && (targetRank < 0 || targetRank == static_cast<int>(i))) queueOrWriteCmd(static_cast<int>(i), cmd);
  }
}

void GdbRankCoordinator::insertRegexBreakpoint(const QString& regexPattern) {
  const QString pat = regexPattern.trimmed();
  if (pat.isEmpty() || pat.contains(QLatin1Char('\n')) || pat.contains(QLatin1Char('\r')) || pat.contains(QChar('\0'))) return;
  if (!m_pendingRegexBreakpoints.contains(pat)) m_pendingRegexBreakpoints.append(pat);
  QString esc = pat;
  esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
  const QString cmd = QStringLiteral("-interpreter-exec console \"rbreak %1\"\n").arg(esc);
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (m_processes[i]) queueOrWriteCmd(static_cast<int>(i), cmd);
  }
}

void GdbRankCoordinator::setBreakpointCommands(const QString& filePath, int line, const QStringList& commands) {
  if (filePath.trimmed().isEmpty() || line <= 0) return;
  QStringList cleaned;
  for (const QString& ln : commands) if (const QString t = ln.trimmed(); !t.isEmpty() && !t.contains(QLatin1Char('\n')) && !t.contains(QLatin1Char('\r'))) cleaned.append(t);
  IBackendCoordinator::setBreakpointCommands(filePath, line, cleaned);
  const QString locFull = QStringLiteral("%1:%2").arg(filePath).arg(line), locBase = QStringLiteral("%1:%2").arg(QFileInfo(filePath).fileName()).arg(line);
  for (auto& bp : m_pendingBreakpoints)
    if (bp.line == line && detail::pathsMatchBreakpointFile(bp.file, filePath)) bp.commands = cleaned;
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    QList<int> ids;
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it)
      if (matchesBkptLocation(it.value(), locFull, locBase)) ids.append(it.key());
    for (int id : ids) {
      if (!isRankValidForGen(static_cast<int>(i), sessionGen)) return;
      queueOrWriteCmd(static_cast<int>(i), formatBreakCommandsMi(id, cleaned));
    }
  }
}

void GdbRankCoordinator::insertBreakpoint(const QString& location) {
  QString fileName = QFileInfo(location).fileName();
  if (fileName.isEmpty()) fileName = location;
  if (fileName.contains(QChar('\0')) || fileName.contains(QLatin1Char('\n')) || fileName.contains(QLatin1Char('\r'))) return;
  broadcastCommand(QStringLiteral("-break-insert -f %1\n").arg(detail::escapeGdbMiString(fileName)));
}

void GdbRankCoordinator::broadcastBreakpoint(const QString& file, int line, bool isSet, const QString& condition) {
  int resolvedRank = -1;
  const QString locStr = QString("%1:%2").arg(file).arg(line);
  if (property("gl_pending_bp_rank_key").toString() == locStr) {
    resolvedRank = property("gl_pending_bp_rank_val").toInt();
    setProperty("gl_pending_bp_rank_key", QString());
  }
  if (isSet) { setBreakpoint(file, line, condition, resolvedRank); return; }
  m_breakpointExtras.remove(locStr);
  const QString normLocStr = QStringLiteral("%1:%2").arg(detail::normalizeBreakpointPathKey(file)).arg(line);
  if (normLocStr != locStr) m_breakpointExtras.remove(normLocStr);
  m_pendingBreakpoints.erase(
      std::remove_if(m_pendingBreakpoints.begin(), m_pendingBreakpoints.end(),
                     [&](const PendingBreakpoint& bp) { return bp.line == line && detail::pathsMatchBreakpointFile(bp.file, file); }),
      m_pendingBreakpoints.end());
  const QString locBase = QString("%1:%2").arg(QFileInfo(file).fileName()).arg(line);
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (!m_processes[i]) continue;
    QSet<int> bkptIdsToDelete;
    for (auto it = m_processes[i]->state.breakpoints.constBegin(); it != m_processes[i]->state.breakpoints.constEnd(); ++it)
      if (matchesBkptLocation(it.value(), locStr, locBase)) bkptIdsToDelete.insert(it.key());
    const int r = static_cast<int>(i);
    if (m_rankSlidBreakpointIds.contains(r)) {
      auto& slidMap = m_rankSlidBreakpointIds[r];
      QStringList matchingSlidKeys;
      for (auto sIt = slidMap.constBegin(); sIt != slidMap.constEnd(); ++sIt) {
        if (matchesBkptLocation(sIt.key(), locStr, locBase)) matchingSlidKeys.append(sIt.key());
      }
      for (const QString& key : matchingSlidKeys) {
        for (int id : slidMap.take(key)) bkptIdsToDelete.insert(id);
      }
    }
    for (int bkptId : std::as_const(bkptIdsToDelete)) {
      if (!isRankValidForGen(r, sessionGen)) return;
      m_processes[i]->state.breakpoints.remove(bkptId);
      m_rankBreakpointAddresses[r].remove(bkptId);
      m_rankTemporaryBkptIds[r].remove(bkptId);
      queueOrWriteCmd(r, QStringLiteral("-break-delete %1\n").arg(bkptId));
    }
  }
}

void GdbRankCoordinator::setDataWatchpoint(const QString& expression, WatchpointAccessMode mode, int rankFilter) {
  const QString expr = expression.trimmed();
  if (expr.isEmpty() || !detail::validateSafeDebuggerInput(expr)) return;
  m_pendingWatchpoints.erase(
      std::remove_if(m_pendingWatchpoints.begin(), m_pendingWatchpoints.end(),
                     [&](const PendingWatchpoint& wp) { return wp.expression == expr && wp.rankFilter == rankFilter; }),
      m_pendingWatchpoints.end());
  static constexpr size_t kMaxPendingWatchpoints = 256;
  if (m_pendingWatchpoints.size() >= kMaxPendingWatchpoints) {
    m_pendingWatchpoints.erase(m_pendingWatchpoints.begin());
  }
  m_pendingWatchpoints.push_back({expr, mode, rankFilter});
  const QString modeFlag = (mode == WatchpointAccessMode::Read) ? QStringLiteral("-r ")
                           : (mode == WatchpointAccessMode::ReadWrite ? QStringLiteral("-a ") : QString());
  const QString miCmd = QStringLiteral("206-break-watch %1%2\n").arg(modeFlag, expr);
  for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) {
    if ((rankFilter == -1 || rankFilter == r) && m_processes[r]) queueOrWriteCmd(r, miCmd);
  }
}

void GdbRankCoordinator::removeDataWatchpoint(const QString& expression) {
  const QString expr = expression.trimmed();
  if (expr.isEmpty()) return;
  m_pendingWatchpoints.erase(
      std::remove_if(m_pendingWatchpoints.begin(), m_pendingWatchpoints.end(),
                     [&](const PendingWatchpoint& wp) { return wp.expression == expr; }),
      m_pendingWatchpoints.end());
  for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) {
    if (m_watchpointIds.contains(r) && m_watchpointIds[r].contains(expr)) {
      queueOrWriteCmd(r, QStringLiteral("-break-delete %1\n").arg(m_watchpointIds[r].take(expr)));
    }
  }
}

QString GdbRankCoordinator::buildSanitizedCatchpointCommand(const CatchpointSpec& spec, QString* errorOut) {
  const QString rawFilter = spec.filter.trimmed();
  if (rawFilter.contains(QChar('\0')) || rawFilter.contains(QLatin1Char('\r')) || rawFilter.contains(QLatin1Char('\n'))) {
    if (errorOut) *errorOut = QStringLiteral("Catchpoint filter cannot contain newline or control characters.");
    return QString();
  }
  if (spec.kind == CatchpointSpec::Kind::Fork) {
    return QStringLiteral("-interpreter-exec console \"catch fork\"\n");
  }
  if (spec.kind == CatchpointSpec::Kind::Exec) {
    return QStringLiteral("-interpreter-exec console \"catch exec\"\n");
  }
  if (spec.kind == CatchpointSpec::Kind::Syscall) {
    static const QRegularExpression kSplitRe(QStringLiteral("[,\\s]+"));
    static const QRegularExpression kSyscallTokenRe(QStringLiteral("^[A-Za-z0-9_]+$"));
    const QStringList tokens = rawFilter.split(kSplitRe, Qt::SkipEmptyParts);
    if (tokens.isEmpty()) {
      if (errorOut) {
        *errorOut = QStringLiteral("Enter or select at least one syscall name (empty syscall filters are blocked).");
      }
      return QString();
    }
    QStringList validTokens;
    validTokens.reserve(tokens.size());
    for (const QString& tok : tokens) {
      if (!kSyscallTokenRe.match(tok).hasMatch()) {
        if (errorOut) {
          *errorOut = QStringLiteral("Invalid syscall name '%1' (allowed characters: letters, digits, underscore).").arg(tok);
        }
        return QString();
      }
      if (!validTokens.contains(tok)) validTokens.append(tok);
    }
    return QStringLiteral("-interpreter-exec console \"catch syscall %1\"\n").arg(validTokens.join(QLatin1Char(' ')));
  }

  const QString base =
      (spec.kind == CatchpointSpec::Kind::CppThrow)    ? QStringLiteral("-catch-throw")
      : (spec.kind == CatchpointSpec::Kind::CppRethrow) ? QStringLiteral("-catch-rethrow")
      : (spec.kind == CatchpointSpec::Kind::CppCatch)   ? QStringLiteral("-catch-catch")
      : (spec.kind == CatchpointSpec::Kind::LoadLib)    ? QStringLiteral("-catch-load")
                                                        : QStringLiteral("-catch-unload");
  if (rawFilter.isEmpty()) return base + QLatin1Char('\n');

  const QRegularExpression rx(rawFilter);
  if (!rx.isValid()) {
    if (errorOut) {
      *errorOut = QStringLiteral("Invalid regular expression '%1': %2").arg(rawFilter, rx.errorString());
    }
    return QString();
  }
  QString escaped = rawFilter;
  escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
         .replace(QLatin1Char('"'), QStringLiteral("\\\""));
  return QStringLiteral("%1 -r \"%2\"\n").arg(base, escaped);
}

QVector<CatchpointSpec> GdbRankCoordinator::activeCatchpoints() const {
  QVector<CatchpointSpec> out;
  out.reserve(m_trackedCatchpoints.size());
  for (const auto& tc : m_trackedCatchpoints) out.append(tc.spec);
  return out;
}

int GdbRankCoordinator::catchpointGdbIdForRank(int catchpointId, int rankId) const {
  if (catchpointId == 0) return -1;
  for (const auto& tc : m_trackedCatchpoints) {
    const bool matches = (catchpointId < 0)
                             ? (-tc.handleId == catchpointId)
                             : (tc.spec.gdbId == catchpointId || tc.rankGdbIds.values().contains(catchpointId));
    if (matches) {
      return tc.rankGdbIds.value(rankId, -1);
    }
  }
  return -1;
}

void GdbRankCoordinator::bindCatchpointGdbId(int rankId, int handleId, int gdbBkptId) {
  if (gdbBkptId <= 0) return;
  for (auto& tc : m_trackedCatchpoints) {
    if (tc.handleId == handleId) {
      tc.rankGdbIds.insert(rankId, gdbBkptId);
      if (rankId == 0 || tc.spec.gdbId <= 0) tc.spec.gdbId = gdbBkptId;
      emit catchpointsUpdated(activeCatchpoints());
      return;
    }
  }
}

bool GdbRankCoordinator::handleCatchpointMiTokenRecord(int rankId, int lineTok, const QString& line) {
  if (lineTok <= 0 || !m_pendingCatchpointInstalls.contains(rankId)) return false;
  static const QRegularExpression kIdRe(QStringLiteral("number=\"(\\d+)\""));
  static const QRegularExpression kErrMsgRe(QStringLiteral("msg=\"((?:\\\\.|[^\"])*)\""));
  auto& queue = m_pendingCatchpointInstalls[rankId];
  for (int i = 0; i < queue.size(); ++i) {
    if (queue[i].token != lineTok) continue;
    const PendingCatchpointInstall pending = queue.takeAt(i);
    if (pending.cancelled) {
      if (!pending.resolvedFromCreated && !line.contains(QLatin1String("^error"))) {
        if (const auto m = kIdRe.match(line); m.hasMatch()) {
          const int bkptId = m.captured(1).toInt();
          if (bkptId > 0) queueOrWriteCmd(rankId, QStringLiteral("-break-delete %1\n").arg(bkptId));
        }
      }
      return true;
    }
    if (line.contains(QLatin1String("^error"))) {
      const auto em = kErrMsgRe.match(line);
      const QString errTxt = em.hasMatch() ? mi::unescapeMiString(em.captured(1)) : line;
      emit debuggerConsoleOutput(rankId, QStringLiteral("Catchpoint error: ") + errTxt, true);
      return true;
    }
    if (const auto m = kIdRe.match(line); m.hasMatch()) {
      bindCatchpointGdbId(rankId, pending.handleId, m.captured(1).toInt());
    }
    return true;
  }
  return false;
}

void GdbRankCoordinator::insertCatchpoint(const CatchpointSpec& spec) {
  QString errMsg;
  const QString sanitizedCmd = buildSanitizedCatchpointCommand(spec, &errMsg);
  if (sanitizedCmd.isEmpty()) {
    emit debuggerConsoleOutput(0, errMsg, true);
    return;
  }
  TrackedCatchpoint tracked;
  tracked.handleId = m_nextCatchpointHandleId++;
  tracked.spec = spec;
  tracked.spec.filter = spec.filter.trimmed();
  tracked.spec.gdbId = -tracked.handleId;  // Negative until GDB returns ^done,bkpt={number="N"}.
  tracked.spec.enabled = true;
  static constexpr qsizetype kMaxTrackedCatchpoints = 256;
  if (m_trackedCatchpoints.size() >= kMaxTrackedCatchpoints) {
    emit debuggerConsoleOutput(0, QStringLiteral("Catchpoint limit (%1) reached.").arg(kMaxTrackedCatchpoints), true);
    return;
  }
  m_trackedCatchpoints.append(tracked);

  const uint64_t sessionGen = m_sessionGeneration;
  for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) {
    if (!isRankValidForGen(r, sessionGen)) {
      if (m_sessionGeneration != sessionGen) return;
      continue;
    }
    const int tok = m_nextCatchpointMiToken++;
    m_pendingCatchpointInstalls[r].append(PendingCatchpointInstall{tok, tracked.handleId, false, false});
    queueOrWriteCmd(r, QStringLiteral("%1%2").arg(tok).arg(sanitizedCmd));
    if (m_sessionGeneration != sessionGen) return;
  }
  emit catchpointsUpdated(activeCatchpoints());
}

void GdbRankCoordinator::removeCatchpoint(int gdbId) {
  if (gdbId == 0) return;
  int matchIdx = -1;
  for (int i = 0; i < m_trackedCatchpoints.size(); ++i) {
    const auto& tc = m_trackedCatchpoints[i];
    const bool matches = (gdbId < 0)
                             ? (-tc.handleId == gdbId)
                             : (tc.spec.gdbId == gdbId || tc.rankGdbIds.values().contains(gdbId));
    if (matches) {
      matchIdx = i;
      break;
    }
  }
  if (matchIdx < 0) return;
  const TrackedCatchpoint removed = m_trackedCatchpoints.takeAt(matchIdx);
  for (auto it = m_pendingCatchpointInstalls.begin(); it != m_pendingCatchpointInstalls.end(); ++it) {
    auto& queue = it.value();
    for (auto& pending : queue) {
      if (pending.handleId == removed.handleId) pending.cancelled = true;
    }
  }
  const uint64_t sessionGen = m_sessionGeneration;
  for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) {
    if (!isRankValidForGen(r, sessionGen)) {
      if (m_sessionGeneration != sessionGen) return;
      continue;
    }
    const int realBkptId = removed.rankGdbIds.value(r, -1);
    if (realBkptId > 0) {
      queueOrWriteCmd(r, QStringLiteral("-break-delete %1\n").arg(realBkptId));
      if (m_sessionGeneration != sessionGen) return;
    }
  }
  emit catchpointsUpdated(activeCatchpoints());
}

}  // namespace gridlock
