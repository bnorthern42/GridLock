/**
 * @file GdbRankCommands.cpp
 * @brief Execution control, reverse-debugging, signal disposition, console, watch-variable, and variable/register write MI command builders for GdbRankCoordinator.
 */

#include "GdbRankCoordinator.hpp"

#include <signal.h>

#include <algorithm>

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

}  // namespace detail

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
      if (trimmed.startsWith(QLatin1String("set $"), Qt::CaseInsensitive)) {
        writeCmd(targetRank, QStringLiteral("-data-list-register-values r\n"));
      }
    }
  };
  if (rank < 0) { for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) sendToSingleRank(r); }
  else sendToSingleRank(rank);
}

bool GdbRankCoordinator::setSchedulerLockingMode(const QString& mode, QString* outError) {
  const QString clean = mode.trimmed().toLower();
  if (clean != QLatin1String("off") && clean != QLatin1String("on") &&
      clean != QLatin1String("step") && clean != QLatin1String("replay")) {
    if (outError) {
      *outError = QStringLiteral("Invalid scheduler-locking mode '%1' (expected off, on, step, or replay).")
                      .arg(mode.trimmed());
    }
    return false;
  }
  m_schedulerLockingMode = clean;
  const QString cmd = QStringLiteral("-gdb-set scheduler-locking %1\n").arg(clean);
  for (int r = 0; r < static_cast<int>(m_processes.size()); ++r) {
    if (m_processes[r]) queueOrWriteCmd(r, cmd);
  }
  return true;
}

void GdbRankCoordinator::setReverseRecordingEnabled(int rank, bool enabled) {
  const int start = (rank < 0) ? 0 : rank;
  const int end = (rank < 0) ? static_cast<int>(m_processes.size()) - 1 : rank;
  bool toggledAny = false;
  for (int r = (std::max)(0, start); r <= end; ++r) {
    IBackendCoordinator::setReverseRecordingEnabled(r, enabled);
    if (r < static_cast<int>(m_processes.size()) && m_processes[r]) {
      toggledAny = true;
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
  if (toggledAny) {
    m_schedulerLockingMode = enabled ? QStringLiteral("on") : QStringLiteral("off");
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
