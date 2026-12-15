/**
 * @file GdbRankCommands.cpp
 * @brief Execution control, breakpoint, watchpoint, catchpoint, signal, reverse-debugging, and variable/register write MI command builders for GdbRankCoordinator.
 */

#include "GdbRankCoordinator.hpp"
#include "GdbMiParser.hpp"
#include "../../managers/BreakpointManager.hpp"
#include "../../managers/ConfigManager.hpp"

#include <signal.h>

#include <algorithm>

#include <QFileInfo>

namespace gridlock {

namespace detail {

bool validateSafeDebuggerInput(const QString& rawInput);

/** @brief Escapes backslashes, quotes, and control characters for GDB/MI string literals. */
QString escapeGdbMiString(const QString& str) {
  QString res;
  for (int i = 0; i < str.size(); ++i) {
    const char16_t c = str[i].unicode();
    if (c == u'\\') res += "\\\\";
    else if (c == u'"') res += "\\\"";
    else if (c == u'\n') res += "\\n";
    else if (c == u'\r') res += "\\r";
    else if (c == u'\t') res += "\\t";
    else res += QChar(c);
  }
  return "\"" + res + "\"";
}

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
  if (recorded == locFull || recorded == locBase) return true;
  const int colonPos = recorded.lastIndexOf(QLatin1Char(':'));
  if (colonPos <= 0) return false;
  return QStringLiteral("%1:%2").arg(QFileInfo(recorded.left(colonPos)).fileName(), recorded.mid(colonPos + 1)) == locBase;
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
  if (file.isEmpty() || line <= 0) return;
  m_breakpointsCleared = false;
  const auto extra = m_breakpointExtras.value(QStringLiteral("%1:%2").arg(file).arg(line));
  m_pendingBreakpoints.erase(
      std::remove_if(m_pendingBreakpoints.begin(), m_pendingBreakpoints.end(),
                     [&](const PendingBreakpoint& bp) { return bp.file == file && bp.line == line; }),
      m_pendingBreakpoints.end());
  QSet<int> tempRanks;
  if (extra.temporary) {
    for (size_t i = 0; i < m_processes.size(); ++i) {
      if (m_processes[i] && (rankFilter < 0 || rankFilter == static_cast<int>(i))) {
        tempRanks.insert(static_cast<int>(i));
      }
    }
  }
  m_pendingBreakpoints.push_back({file, condition.trimmed(), extra.logMessage, extra.commands, tempRanks, QString(),
                                  line, rankFilter, extra.ignoreCount, extra.enabled, extra.temporary, true});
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
    if (rankFilter >= 0 && rankFilter != static_cast<int>(i)) continue;
    if (isRankValidForGen(static_cast<int>(i), sessionGen)) queueOrWriteCmd(static_cast<int>(i), cmd);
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
    if (bp.line == line && (bp.file == filePath || QFileInfo(bp.file).fileName() == QFileInfo(filePath).fileName())) bp.enabled = enabled;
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
    if (bp.line == line && (bp.file == filePath || QFileInfo(bp.file).fileName() == QFileInfo(filePath).fileName())) bp.commands = cleaned;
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

void GdbRankCoordinator::registerWatchVariable(const QString& name) {
  static constexpr size_t kMaxWatchVariables = 512;
  const QString cleanName = name.trimmed();
  if (cleanName.isEmpty() || !detail::validateSafeDebuggerInput(cleanName)) return;
  if (std::find(m_watchVariables.begin(), m_watchVariables.end(), cleanName) == m_watchVariables.end()) {
    if (m_watchVariables.size() >= kMaxWatchVariables) return;
    m_watchVariables.push_back(cleanName);
  }
  const QString quotedName = detail::escapeGdbMiString(cleanName);
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    auto& rp = m_processes[i];
    const bool stoppedActive = rp && rp->state.isStopped() &&
                               ((rp->fifoInFd >= 0) || !rp->process || rp->process->state() == QProcess::Running);
    if (stoppedActive && !m_varNameMap[static_cast<int>(i)].contains(cleanName)) {
      const int tok = allocateWatchCreateToken(cleanName);
      writeCmd(static_cast<int>(i), QStringLiteral("%1-var-create - * %2\n").arg(tok).arg(quotedName));
    }
  }
}

void GdbRankCoordinator::insertBreakpoint(const QString& location) {
  QString fileName = QFileInfo(location).fileName();
  if (fileName.isEmpty()) fileName = location;
  if (fileName.contains(QChar('\0')) || fileName.contains(QLatin1Char('\n')) || fileName.contains(QLatin1Char('\r'))) return;
  broadcastCommand(QStringLiteral("-break-insert -f %1\n").arg(detail::escapeGdbMiString(fileName)));
}

void GdbRankCoordinator::broadcastCommand(const QString& cmd) {
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (m_processes[i]) writeCmd(static_cast<int>(i), cmd);
  }
}

void GdbRankCoordinator::sendCommand(int rankId, const QString& cmd) {
  if (rankId == -1) broadcastCommand(cmd + "\n"); else writeCmd(rankId, cmd + "\n");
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
  m_pendingBreakpoints.erase(
      std::remove_if(m_pendingBreakpoints.begin(), m_pendingBreakpoints.end(),
                     [&](const PendingBreakpoint& bp) { return bp.file == file && bp.line == line; }),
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
    if (m_rankSlidBreakpointIds.contains(r) && m_rankSlidBreakpointIds[r].contains(locBase)) {
      const QSet<int> slid = m_rankSlidBreakpointIds[r].take(locBase);
      for (int id : slid) bkptIdsToDelete.insert(id);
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

void GdbRankCoordinator::stepAll() {
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (m_processes[i] && !m_processes[i]->state.isRunning() && !m_processes[i]->state.isExited())
      writeCmd(static_cast<int>(i), "-exec-next\n");
  }
}

void GdbRankCoordinator::stepInto(int threadId) {
  if (m_processes.empty()) { stepAll(); return; }
  dispatchStoppedExecCmd((threadId > 0) ? (threadId - 1) : -1, QStringLiteral("-exec-step\n"));
}

void GdbRankCoordinator::stepInstruction(int threadId) {
  if (m_processes.empty()) return;
  dispatchStoppedExecCmd((threadId > 0) ? (threadId - 1) : -1, QStringLiteral("-exec-step-instruction\n"));
}

void GdbRankCoordinator::dispatchStoppedExecCmd(int rank, const QString& cmd) {
  if (m_processes.empty()) return;
  const int lo = (rank < 0) ? 0 : (std::max)(0, rank);
  const int hi = (rank < 0) ? static_cast<int>(m_processes.size()) - 1 : (std::min)(rank, static_cast<int>(m_processes.size()) - 1);
  const uint64_t sessionGen = m_sessionGeneration;
  for (int r = lo; r <= hi; ++r) {
    if (m_sessionGeneration != sessionGen) return;
    if (r < static_cast<int>(m_processes.size()) && m_processes[r] &&
        !m_processes[r]->state.isRunning() && !m_processes[r]->state.isExited())
      writeCmd(r, cmd);
  }
}

void GdbRankCoordinator::stepOut(int threadId) { dispatchStoppedExecCmd((threadId > 0) ? (threadId - 1) : -1, QStringLiteral("-exec-finish\n")); }
void GdbRankCoordinator::nextInstruction(int rank) { dispatchStoppedExecCmd(rank, QStringLiteral("-exec-next-instruction\n")); }
void GdbRankCoordinator::runToCursor(const QString& filePath, int line, int rank) {
  if (!filePath.trimmed().isEmpty() && line > 0) dispatchStoppedExecCmd(rank, QStringLiteral("-exec-until %1\n").arg(detail::escapeGdbMiString(QStringLiteral("%1:%2").arg(filePath.trimmed()).arg(line))));
}
void GdbRankCoordinator::runToAddress(uint64_t address, int rank) { if (address != 0ULL) dispatchStoppedExecCmd(rank, QStringLiteral("-exec-until *0x%1\n").arg(address, 0, 16)); }
void GdbRankCoordinator::jumpToLocation(const QString& filePath, int line, int rank) {
  if (!filePath.trimmed().isEmpty() && line > 0) dispatchStoppedExecCmd(rank, QStringLiteral("-exec-jump %1\n").arg(detail::escapeGdbMiString(QStringLiteral("%1:%2").arg(filePath.trimmed()).arg(line))));
}
void GdbRankCoordinator::jumpToAddress(uint64_t address, int rank) { if (address != 0ULL) dispatchStoppedExecCmd(rank, QStringLiteral("-exec-jump *0x%1\n").arg(address, 0, 16)); }
void GdbRankCoordinator::forceEarlyReturn(const QString& returnExpr, int rank) {
  const QString expr = returnExpr.trimmed();
  if (!expr.contains(QLatin1Char('\n')) && !expr.contains(QLatin1Char('\r')) && !expr.contains(QChar('\0'))) {
    dispatchStoppedExecCmd(rank, expr.isEmpty() ? QStringLiteral("-exec-return\n") : QStringLiteral("-exec-return %1\n").arg(expr));
  }
}

void GdbRankCoordinator::continueAll() {
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    auto& rp = m_processes[i];
    if (!rp || rp->state.isExited() || rp->state.isRunning()) continue;
    if (rp->resumedInFinalize && rp->state.isFinalizing()) continue;
    rp->probingSiblingFinalize = false;
    rp->resumedInFinalize = false;
    rp->state.currentState = RankExecutionState::Running;
    rp->state.registers.remove(16);
    rp->state.currentFunction.clear();
    rp->state.currentFile.clear();
    rp->state.currentLine = 0;
    rp->state.userAnchorAddress = 0ULL;
    rp->state.executionTimer.start();
    writeCmd(static_cast<int>(i), "-exec-continue\n");
  }
}

void GdbRankCoordinator::continueExecution(int threadId) {
  const QVariant scoped = property("gl_scoped_continue_rank");
  const int targetRank = (threadId > 0) ? (threadId - 1) : (scoped.isValid() ? scoped.toInt() : -1);
  if (targetRank < 0 || m_processes.empty()) { continueAll(); return; }
  if (targetRank < static_cast<int>(m_processes.size()) && m_processes[targetRank]) {
    auto& rp = m_processes[targetRank];
    if (!rp->state.isRunning() && !rp->state.isExited() && !(rp->resumedInFinalize && rp->state.isFinalizing())) {
      rp->probingSiblingFinalize = false;
      rp->resumedInFinalize = false;
      rp->state.currentState = RankExecutionState::Running;
      rp->state.registers.remove(16);
      rp->state.currentFunction.clear();
      rp->state.currentFile.clear();
      rp->state.currentLine = 0;
      rp->state.userAnchorAddress = 0ULL;
      rp->state.executionTimer.start();
      writeCmd(targetRank, "-exec-continue\n");
    }
  }
}

void GdbRankCoordinator::runAll() { broadcastCommand("-exec-run\n"); }
void GdbRankCoordinator::haltAll() {
  const uint64_t sessionGen = m_sessionGeneration;
  for (size_t i = 0; i < m_processes.size(); ++i) {
    if (m_sessionGeneration != sessionGen) return;
    if (m_processes[i]) pauseFocusedRank(static_cast<int>(i));
  }
}

void GdbRankCoordinator::pauseFocusedRank(int rankId) {
  if (rankId >= 0 && rankId < static_cast<int>(m_processes.size()) && m_processes[rankId] &&
      m_processes[rankId]->inferiorPid > 0 && m_processes[rankId]->state.isRunning()) {
    ::kill(m_processes[rankId]->inferiorPid, SIGINT);
  }
  writeCmd(rankId, "-exec-interrupt\n");
}

void GdbRankCoordinator::requestDisassemblyFallback(int rankId) {
  const uint64_t sessionGen = m_sessionGeneration;
  if (!isRankValidForGen(rankId, sessionGen)) return;
  if (!m_processes[rankId]->state.isStopped()) return;
  const QString currentFile = m_processes[rankId]->state.currentFile;
  const int currentLine = m_processes[rankId]->state.currentLine;
  writeCmd(rankId, "-thread-info\n");
  if (!isRankValidForGen(rankId, sessionGen)) return;
  if (!currentFile.isEmpty() && currentLine > 0 &&
      !currentFile.contains(QChar('\0')) && !currentFile.contains(QLatin1Char('\n')) && !currentFile.contains(QLatin1Char('\r'))) {
    writeCmd(rankId, QStringLiteral("200-data-disassemble -f %1 -l %2 -n 30 -- 0\n")
                         .arg(detail::escapeGdbMiString(currentFile))
                         .arg(currentLine));
  } else {
    writeCmd(rankId, "200-data-disassemble -s $pc -e \"$pc + 64\" -- 0\n");
  }
}

void GdbRankCoordinator::sendDebuggerCommand(int rank, const QString& command) {
  const QString trimmed = command.trimmed();
  if (trimmed.isEmpty()) return;
  if (!detail::validateSafeDebuggerInput(command)) {
    emit debuggerConsoleOutput(rank < 0 ? 0 : rank, QStringLiteral("Error: Command blocked by MiSanitizer security policy."), true);
    return;
  }
  auto sendToSingleRank = [&](int targetRank) {
    if (targetRank < 0 || targetRank >= static_cast<int>(m_processes.size()) || !m_processes[targetRank]) return;
    const bool isInterrupt = (trimmed == QLatin1String("-exec-interrupt") || trimmed == QLatin1String("interrupt"));
    if (!isInterrupt && !m_processes[targetRank]->state.isStopped()) {
      const QString st = m_processes[targetRank]->state.stateString();
      emit debuggerConsoleOutput(
          targetRank,
          st == QLatin1String("exited")
              ? QStringLiteral("Rank %1 has exited; reconnect or restart before inspecting state.").arg(targetRank)
              : QStringLiteral("Rank %1 is running; pause execution before inspecting state.").arg(targetRank),
          true);
      return;
    }
    if (trimmed.startsWith(QLatin1Char('-'))) {
      writeCmd(targetRank, QStringLiteral("205%1\n").arg(trimmed));
    } else {
      QString escaped = trimmed;
      escaped.replace(QStringLiteral("\\"), QStringLiteral("\\\\")).replace(QStringLiteral("\""), QStringLiteral("\\\""));
      m_pendingConsoleCmdCount[targetRank] = m_pendingConsoleCmdCount.value(targetRank, 0) + 1;
      writeCmd(targetRank, QStringLiteral("204-interpreter-exec console \"%1\"\n").arg(escaped));
    }
  };
  if (rank < 0) { for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) sendToSingleRank(r); }
  else sendToSingleRank(rank);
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

void GdbRankCoordinator::setReverseRecordingEnabled(int rank, bool enabled) {
  const int start = (rank < 0) ? 0 : rank;
  const int end = (rank < 0) ? static_cast<int>(m_processes.size()) - 1 : rank;
  for (int r = (std::max)(0, start); r <= end; ++r) {
    IBackendCoordinator::setReverseRecordingEnabled(r, enabled);
    if (r < static_cast<int>(m_processes.size()) && m_processes[r]) {
      if (enabled) {
        queueOrWriteCmd(r, QStringLiteral("-gdb-set confirm off\n"));
        queueOrWriteCmd(r, QStringLiteral("-gdb-set scheduler-locking on\n"));
        queueOrWriteCmd(r, QStringLiteral("-gdb-set record full stop-at-limit off\n"));
        queueOrWriteCmd(r, QStringLiteral("-gdb-set record full insn-number-max 200000\n"));
        queueOrWriteCmd(r, QStringLiteral("-interpreter-exec console \"record full\"\n"));
      } else {
        queueOrWriteCmd(r, QStringLiteral("-interpreter-exec console \"record stop\"\n"));
        queueOrWriteCmd(r, QStringLiteral("-gdb-set scheduler-locking off\n"));
      }
    }
  }
}

bool GdbRankCoordinator::isReverseRecordingEnabled(int rank) const { return IBackendCoordinator::isReverseRecordingEnabled(rank); }

void GdbRankCoordinator::reverseContinue(int rank) {
  const int r = (std::max)(0, rank); if (r >= static_cast<int>(m_processes.size()) || !m_processes[r]) return;
  if (!isReverseRecordingEnabled(r)) setReverseRecordingEnabled(r, true);
  writeCmd(r, QStringLiteral("-exec-continue --reverse\n"));
}
void GdbRankCoordinator::reverseStepOver(int rank) {
  const int r = (std::max)(0, rank); if (r >= static_cast<int>(m_processes.size()) || !m_processes[r]) return;
  if (!isReverseRecordingEnabled(r)) setReverseRecordingEnabled(r, true);
  writeCmd(r, QStringLiteral("-exec-next --reverse\n"));
}
void GdbRankCoordinator::reverseStepInto(int rank) {
  const int r = (std::max)(0, rank); if (r >= static_cast<int>(m_processes.size()) || !m_processes[r]) return;
  if (!isReverseRecordingEnabled(r)) setReverseRecordingEnabled(r, true);
  writeCmd(r, QStringLiteral("-exec-step --reverse\n"));
}
void GdbRankCoordinator::reverseStepInstruction(int rank) {
  const int r = (std::max)(0, rank); if (r >= static_cast<int>(m_processes.size()) || !m_processes[r]) return;
  if (!isReverseRecordingEnabled(r)) setReverseRecordingEnabled(r, true);
  writeCmd(r, QStringLiteral("-exec-step-instruction --reverse\n"));
}

bool GdbRankCoordinator::isValidSignalName(const QString& signalName) {
  static const QRegularExpression kSignalRe(QStringLiteral("^[A-Za-z0-9_+-]+$"));
  const QString trimmed = signalName.trimmed();
  return !trimmed.isEmpty() && trimmed.size() <= 32 && kSignalRe.match(trimmed).hasMatch();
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

void GdbRankCoordinator::setSignalDisposition(const QString& signalName, SignalDispositionFlags flags) {
  const QString sig = signalName.trimmed().toUpper();
  if (!isValidSignalName(sig)) {
    emit debuggerConsoleOutput(0, QStringLiteral("Rejected invalid signal name: %1").arg(signalName), true);
    return;
  }
  const bool stop = flags.testFlag(SignalDispositionFlag::Stop);
  const bool print = flags.testFlag(SignalDispositionFlag::Print);
  const bool pass = flags.testFlag(SignalDispositionFlag::Pass);
  SignalDisposition disp = m_signalDispositions.value(sig, SignalDisposition::fromFlags(sig, flags));
  disp.signal = sig; disp.stop = stop; disp.print = print; disp.pass = pass; m_signalDispositions.insert(sig, disp);
  const QString cmd = QStringLiteral("-interpreter-exec console \"handle %1 %2 %3 %4\"\n").arg(sig, stop ? QStringLiteral("stop") : QStringLiteral("nostop"), print ? QStringLiteral("print") : QStringLiteral("noprint"), pass ? QStringLiteral("pass") : QStringLiteral("nopass"));
  for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) if (m_processes[r]) queueOrWriteCmd(r, cmd);
}

void GdbRankCoordinator::requestSignalDispositions() {
  for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) {
    if (m_processes[r]) { m_pendingInfoHandle[r] = true; m_infoHandleBuffer[r].clear(); queueOrWriteCmd(r, QStringLiteral("210-interpreter-exec console \"info handle\"\n")); return; }
  }
  if (!m_signalDispositions.isEmpty()) {
    QVector<SignalDisposition> rows; for (auto it = m_signalDispositions.constBegin(); it != m_signalDispositions.constEnd(); ++it) rows.append(it.value());
    emit signalDispositionsReady(0, rows);
  }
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

void GdbRankCoordinator::requestConsoleCompletions(const QString& prefix) {
  if (prefix.contains(QChar('\0')) || prefix.contains(QLatin1Char('\n')) || prefix.contains(QLatin1Char('\r'))) return;
  QString escaped = prefix; escaped.replace(QStringLiteral("\\"), QStringLiteral("\\\\")).replace(QStringLiteral("\""), QStringLiteral("\\\""));
  for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) {
    if (m_processes[r]) { m_pendingCompletePrefix[r] = prefix; m_completeBuffer[r].clear(); queueOrWriteCmd(r, QStringLiteral("211-interpreter-exec console \"complete %1\"\n").arg(escaped)); return; }
  }
}

void GdbRankCoordinator::writeVariableValue(int rank, const QString& expression, const QString& newValue) {
  const QString expr = expression.trimmed(), val = newValue.trimmed();
  if (expr.isEmpty() || val.isEmpty() || !detail::validateSafeDebuggerInput(expr) || !detail::validateSafeDebuggerInput(val)) return;
  const int r = (std::max)(0, rank);
  const uint64_t sessionGen = m_sessionGeneration;
  if (!isRankValidForGen(r, sessionGen)) return;
  queueOrWriteCmd(r, QStringLiteral("-gdb-set var %1=%2\n").arg(expr, val));
  if (isRankValidForGen(r, sessionGen) && m_processes[r]->state.isStopped()) {
    writeCmd(r, QStringLiteral("201-stack-list-variables --simple-values\n"));
    const auto watchesCopy = m_watchVariables;
    for (const QString& w : watchesCopy) {
      if (!isRankValidForGen(r, sessionGen)) return;
      evaluateExpression(r, w);
    }
  }
}

void GdbRankCoordinator::writeRegisterValue(int rank, const QString& regName, const QString& newValue) {
  QString reg = regName.trimmed().toLower(); if (reg.startsWith(QLatin1Char('$'))) reg = reg.mid(1).trimmed();
  const QString val = newValue.trimmed();
  if (reg.isEmpty() || val.isEmpty() || !detail::validateSafeDebuggerInput(reg) || !detail::validateSafeDebuggerInput(val)) return;
  const int r = (std::max)(0, rank);
  const uint64_t sessionGen = m_sessionGeneration;
  if (!isRankValidForGen(r, sessionGen)) return;
  queueOrWriteCmd(r, QStringLiteral("-gdb-set $%1=%2\n").arg(reg, val));
  if (isRankValidForGen(r, sessionGen) && m_processes[r]->state.isStopped())
    writeCmd(r, QStringLiteral("-data-list-register-values r\n"));
}

}  // namespace gridlock
