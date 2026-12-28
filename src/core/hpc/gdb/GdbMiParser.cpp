/**
 * @file GdbMiParser.cpp
 * @brief Incremental GDB/MI3 asynchronous/result record parser and evaluation stream routing.
 */

#include "GdbMiParser.hpp"
#include "GdbRankCoordinator.hpp"
#include "../../execution_control/TimepointTracker.hpp"
#include "../../managers/BreakpointManager.hpp"
#include "../../managers/ConfigManager.hpp"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTimer>
#include <algorithm>

namespace gridlock {

namespace detail {
bool validateSafeDebuggerInput(const QString& rawInput);
QString escapeGdbMiString(const QString& str);
QString unescapeMiValue(QString raw);
}  // namespace detail

namespace {

QString x86RegName(int idx) {
  static const char* const kNames[] = {"rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp", "r8",
                                       "r9",  "r10", "r11", "r12", "r13", "r14", "r15", "rip", "eflags"};
  return (idx >= 0 && idx < 18) ? QLatin1String(kNames[idx]) : QString();
}

QString formatMiDisassembly(const QString& miLine) {
  QString prettyAsm;
  static const QRegularExpression instRe("address=\"([^\"]+)\".*?inst=\"([^\"]+)\"");
  for (auto it = instRe.globalMatch(miLine); it.hasNext();) {
    const auto m = it.next();
    prettyAsm += QStringLiteral("%1: %2\n").arg(m.captured(1), m.captured(2));
  }
  return prettyAsm;
}

QByteArray decodeMiMemoryHexBlocks(const QString& line) {
  static const QRegularExpression contentsRe(QStringLiteral("contents=\"([0-9a-fA-F]*)\""));
  QByteArray out;
  for (auto it = contentsRe.globalMatch(line); it.hasNext();) {
    out.append(QByteArray::fromHex(it.next().captured(1).toLatin1()));
  }
  return out;
}

QString extractMiErrorMsg(const QString& line) {
  static const QRegularExpression errMsgRe(QStringLiteral("msg=\"((?:\\\\.|[^\"])*)\""));
  const auto m = errMsgRe.match(line);
  return m.hasMatch() ? mi::unescapeMiString(m.captured(1)) : QStringLiteral("GDB/MI error");
}

}  // namespace

void GdbRankCoordinator::evaluateHoverVariable(int rankId, const QString& varName, QPoint globalPos) {
  if (rankId < 0 || rankId >= static_cast<int>(m_processes.size())) return;
  auto& rp = m_processes[rankId];
  if (!rp || !rp->state.isStopped()) return;
  rp->lastHoverVarName = varName;
  rp->lastHoverPos = globalPos;
  const int tok = 102000 + (++m_hoverSeq % 900);
  m_hoverTokenQueries.insert(tok, PendingHoverQuery{varName, globalPos});
  writeCmd(rankId, QString("%1-data-evaluate-expression %2\n").arg(tok).arg(detail::escapeGdbMiString(varName)));
}

void GdbRankCoordinator::evaluateExpression(int rankId, const QString& expression) {
  if (rankId < 0 || rankId >= static_cast<int>(m_processes.size())) return;
  auto& rp = m_processes[rankId];
  if (!rp || !rp->state.isStopped()) return;
  rp->lastEvalExpression = expression;
  const int tok = 101000 + (++m_evalSeq % 900);
  m_evalTokenExprs.insert(tok, expression);
  writeCmd(rankId, QString("%1-data-evaluate-expression %2\n").arg(tok).arg(detail::escapeGdbMiString(expression)));
}

int GdbRankCoordinator::requestPluginExpressionEval(int rank, const QString& expr, int* outToken) {
  if (outToken != nullptr) *outToken = -1;
  if (rank < 0 || rank >= static_cast<int>(m_processes.size()) || !m_processes[rank] || expr.trimmed().isEmpty()) {
    return -1;
  }
  if (!m_processes[rank]->state.isStopped()) return -1;
  const int tok = allocatePluginMiToken();
  if (outToken != nullptr) *outToken = tok;
  m_pendingPluginEvals.insert(tok);
  writeCmd(rank, QStringLiteral("%1-data-evaluate-expression %2\n").arg(tok).arg(detail::escapeGdbMiString(expr)));
  return tok;
}

int GdbRankCoordinator::requestPluginTypeQuery(int rank, const QString& expr, int* outToken) {
  if (outToken != nullptr) *outToken = -1;
  const QString cleanExpr = expr.trimmed();
  if (rank < 0 || rank >= static_cast<int>(m_processes.size()) || !m_processes[rank] || cleanExpr.isEmpty() ||
      cleanExpr.contains(QChar('\0')) || cleanExpr.contains(QLatin1Char('\n')) ||
      cleanExpr.contains(QLatin1Char('\r'))) {
    return -1;
  }
  if (!m_processes[rank]->state.isStopped()) return -1;
  const int tok = allocatePluginMiToken();
  if (outToken != nullptr) *outToken = tok;
  const QString varName = QStringLiteral("gl_plug_%1").arg(tok);
  m_pendingPluginTypeVars.insert(tok, varName);
  writeCmd(rank, QStringLiteral("%1-var-create \"%2\" @ %3\n")
                     .arg(tok)
                     .arg(varName, detail::escapeGdbMiString(cleanExpr)));
  return tok;
}

void GdbRankCoordinator::readMemory(int rankId, const QString& address, int length) {
  if (rankId < 0 || rankId >= static_cast<int>(m_processes.size())) return;
  if (length <= 0 || length > kMaxMiMemoryReadBytes) {
    emit debuggerConsoleOutput(
        rankId,
        QStringLiteral("Blocked invalid memory read (%1 bytes; allowed range is 1..%2 bytes).")
            .arg(length)
            .arg(kMaxMiMemoryReadBytes),
        true);
    return;
  }
  const QString cleanAddress = address.trimmed();
  if (!detail::validateSafeDebuggerInput(cleanAddress)) {
    emit debuggerConsoleOutput(
        rankId,
        QStringLiteral("Blocked unsafe memory read address expression."),
        true);
    return;
  }
  auto& rp = m_processes[rankId];
  if (!rp || !rp->state.isStopped()) return;
  writeCmd(rankId, QStringLiteral("-data-read-memory-bytes %1 %2\n")
                       .arg(detail::escapeGdbMiString(cleanAddress))
                       .arg(length));
}

void GdbRankCoordinator::handleWatchpointStopRecord(int rankId, const QString& line) {
  QString wptBody = mi::extractMiTupleBody(line, QStringLiteral("wpt={"));
  if (wptBody.isEmpty()) wptBody = mi::extractMiTupleBody(line, QStringLiteral("hw-awpt={"));
  if (wptBody.isEmpty()) wptBody = mi::extractMiTupleBody(line, QStringLiteral("hw-rwpt={"));
  const auto wptFields = mi::parseMiTupleFields(wptBody);
  const auto valFields = mi::parseMiTupleFields(mi::extractMiTupleBody(line, QStringLiteral("value={")));
  const QString expr = wptFields.value(QStringLiteral("exp"), QStringLiteral("watchpoint"));
  const QString oldVal = valFields.value(QStringLiteral("old"));
  const QString newVal = valFields.contains(QStringLiteral("new"))
                             ? valFields.value(QStringLiteral("new"))
                             : valFields.value(QStringLiteral("value"));
  emit watchpointHit(rankId, expr, oldVal, newVal);
}

void GdbRankCoordinator::processGdbOutput(int rankId, const QString& output) {
  const uint64_t sessionGen = m_sessionGeneration;
  auto currentRp = [&]() -> RankProcess* {
    return isRankValidForGen(rankId, sessionGen) ? m_processes[rankId].get() : nullptr;
  };
  RankProcess* rp = currentRp();
  if (!rp) return;
  rp->buffer += output;
  QStringList batchedProgramOut;
  int newlineIdx = -1;
  while ((rp = currentRp()) != nullptr && (newlineIdx = rp->buffer.indexOf('\n')) != -1) {
    const QString line = rp->buffer.left(newlineIdx).trimmed();
    rp->buffer.remove(0, newlineIdx + 1);
    if (line.isEmpty()) continue;
    m_miTranscript.record(rankId, false, line);
    const bool capturedByPendingConsoleCmd =
        m_pendingConsoleCmdCount.value(rankId, 0) > 0 &&
        (line.startsWith(QLatin1Char('~')) || line.startsWith(QLatin1Char('&')));
    if (!capturedByPendingConsoleCmd) {
      emit gdbOutputReceived(rankId, line);
    }
    rp = currentRp();
    if (!rp) return;

    const int caretPos = line[0].isDigit() ? line.indexOf(QLatin1Char('^')) : -1;
    bool tokOk = false;
    const int parsedTok = (caretPos > 0) ? line.left(caretPos).toInt(&tokOk) : -1;
    const int lineTok = tokOk ? parsedTok : -1;
    const QString restAfterCaret = (caretPos > 0) ? line.mid(caretPos + 1) : QString();

    if (lineTok == 214) {
      // Quietly ignore optional `set style enabled on/off` probe results on older GDB versions.
      continue;
    }
    if (handleCatchpointMiTokenRecord(rankId, lineTok, line)) continue;
    if (lineTok > 0 && m_pendingPluginEvals.remove(lineTok)) {
      if (restAfterCaret.startsWith(QLatin1String("done"))) {
        static const QRegularExpression kPluginValRe(QStringLiteral("value=\"((?:\\\\.|[^\"])*)\""));
        const auto m = kPluginValRe.match(restAfterCaret);
        emit pluginExpressionReady(rankId, lineTok, true,
                                   m.hasMatch() ? mi::unescapeMiString(m.captured(1)) : QString());
      } else {
        emit pluginExpressionReady(rankId, lineTok, false, extractMiErrorMsg(line));
      }
      continue;
    }
    if (lineTok > 0 && m_pendingPluginTypeVars.contains(lineTok)) {
      const QString varName = m_pendingPluginTypeVars.take(lineTok);
      if (restAfterCaret.startsWith(QLatin1String("done"))) {
        const auto fields = mi::parseMiTupleFields(
            restAfterCaret.startsWith(QLatin1String("done,")) ? restAfterCaret.mid(5) : QString());
        const QString parsedType = fields.value(QStringLiteral("type")).trimmed();
        writeCmd(rankId, QStringLiteral("%1-var-delete \"%2\"\n").arg(allocatePluginMiToken()).arg(varName));
        emit pluginTypeReady(rankId, lineTok, !parsedType.isEmpty(), parsedType);
      } else {
        emit pluginTypeReady(rankId, lineTok, false, extractMiErrorMsg(line));
      }
      continue;
    }
    if (lineTok > 0 && m_pendingPluginMemReads.contains(rankId) && m_pendingPluginMemReads[rankId].removeOne(lineTok)) {
      if (restAfterCaret.startsWith(QLatin1String("done,memory=["))) {
        emit pluginMemoryChunkReady(rankId, lineTok, decodeMiMemoryHexBlocks(line), QString());
      } else {
        emit pluginMemoryChunkReady(rankId, lineTok, QByteArray(), extractMiErrorMsg(line));
      }
      continue;
    }
    if (lineTok > 0 && m_pendingPluginMemWrites.contains(rankId) && m_pendingPluginMemWrites[rankId].removeOne(lineTok)) {
      const bool ok = restAfterCaret.startsWith(QLatin1String("done"));
      emit pluginMemoryWriteDone(rankId, lineTok, ok ? QString() : extractMiErrorMsg(line));
      continue;
    }

    if (line.startsWith("=thread-group-started") || line.startsWith("^done,groups=[")) {
      static const QRegularExpression pidRe("pid=\"(\\d+)\"");
      if (const auto pm = pidRe.match(line); pm.hasMatch()) {
        const qint64 pid = pm.captured(1).toLongLong();
        rp->inferiorPid = static_cast<pid_t>(pid);
        m_rankPids[rankId] = pid;
        emit rankStateChanged(rankId, rp->state);
      }
      continue;
    }
    if (line.startsWith("=thread-group-exited")) {
      static const QRegularExpression exitCodeRe(QStringLiteral("exit-code=\"([^\"]+)\""));
      const auto ecMatch = exitCodeRe.match(line);
      const QString exitSuffix = ecMatch.hasMatch() ? QStringLiteral(" (exit-code %1)").arg(ecMatch.captured(1)) : QString();
      rp->inferiorPid = 0; m_rankPids.remove(rankId); m_rankLanguage.remove(rankId);
      rp->pendingAttach = false; rp->autoContinueAfterPending = false; rp->pendingAfterStopCmds.clear();
      rp->deferredVarDeletes.clear();
      cancelInFlightVarChildQueries(rankId);
      rp = currentRp();
      if (!rp) return;
      if (rp->state.executionTimer.isValid()) {
        rp->state.totalRuntimeMs += rp->state.executionTimer.elapsed();
        rp->state.executionTimer.invalidate();
      }
      const bool wasExited = rp->state.isExited();
      rp->state.currentState = RankExecutionState::Exited;
      if (!wasExited) {
        emit debuggerConsoleOutput(rankId, QStringLiteral("[Rank %1] Target inferior exited%2.").arg(rankId).arg(exitSuffix), false);
        if ((rp = currentRp()) != nullptr) emit rankStateChanged(rankId, rp->state);
      }
      continue;
    }

    if (line.startsWith("*stopped") || line.startsWith("^connected")) {
      if (line.startsWith("^connected") && !line.contains("frame={")) {
        rp->pendingAttach = false;
        continue;
      }
      const bool wasPendingAttach = rp->pendingAttach;
      rp->pendingAttach = false;
      if (line.contains("reason=\"exited") || line.contains("reason=\"exited-normally\"")) {
        rp->inferiorPid = 0; m_rankPids.remove(rankId); m_rankLanguage.remove(rankId);
        rp->autoContinueAfterPending = false; rp->pendingAfterStopCmds.clear();
        rp->deferredVarDeletes.clear();
        cancelInFlightVarChildQueries(rankId);
        rp = currentRp();
        if (!rp) return;
        if (rp->state.executionTimer.isValid()) {
          rp->state.totalRuntimeMs += rp->state.executionTimer.elapsed();
          rp->state.executionTimer.invalidate();
        }
        const bool wasExited = rp->state.isExited();
        rp->state.currentState = RankExecutionState::Exited;
        if (!wasExited) {
          emit debuggerConsoleOutput(rankId, QStringLiteral("[Rank %1] Target inferior exited.").arg(rankId), false);
          if ((rp = currentRp()) == nullptr) return;
        }
        emit rankStateChanged(rankId, rp->state);
        continue;
      }
      const bool syntheticSigint = line.contains("signal-name=\"SIGINT\"") && rp->pendingInterruptSignals > 0;
      if (syntheticSigint) --rp->pendingInterruptSignals;
      // Transition to "stopped" before draining queued commands so writeCmd() permits
      // queued -data-write-memory-bytes / inspection MI commands on synthetic SIGINT stops.
      rp->state.currentState = RankExecutionState::Stopped;
      if (rp->autoContinueAfterPending || syntheticSigint) {
        static const QRegularExpression rxBkptNo("bkptno=\"(\\d+)\"");
        rp->autoContinueAfterPending = false;
        const QStringList pending = std::move(rp->pendingAfterStopCmds);
        rp->pendingAfterStopCmds.clear();
        for (const QString& c : pending) {
          writeCmd(rankId, c);
          rp = currentRp();
          if (!rp) return;
        }
        const auto mBkpt = rxBkptNo.match(line);
        const bool activeBkptHit = line.contains("breakpoint-hit") &&
                                   (!mBkpt.hasMatch() || rp->state.breakpoints.contains(mBkpt.captured(1).toInt()));
        if (syntheticSigint || (!activeBkptHit && !line.contains("watchpoint-trigger") && !line.contains("end-stepping-range"))) {
          writeCmd(rankId, "-exec-continue\n");
          if ((rp = currentRp()) != nullptr) rp->state.currentState = RankExecutionState::Running;
          continue;
        }
      }
      if (!rp->deferredVarDeletes.isEmpty()) {
        const QStringList deletes = std::move(rp->deferredVarDeletes);
        rp->deferredVarDeletes.clear();
        for (const QString& delCmd : deletes) {
          writeCmd(rankId, delCmd);
          rp = currentRp();
          if (!rp) return;
        }
      }
      if (rp->state.executionTimer.isValid()) {
        rp->state.totalRuntimeMs += rp->state.executionTimer.elapsed();
        rp->state.executionTimer.invalidate();
      }
      const bool isInitialAttachStop = wasPendingAttach || (rp->isAttached && !line.contains("reason="));
      const mi::StopFrameEvaluation stopEval = mi::evaluateStoppedMiRecord(line, isInitialAttachStop, true);
      if (stopEval.hasFrameTuple) {
        rp->state.currentFile = stopEval.resolvedFile;
        rp->state.currentLine = stopEval.line;
        rp->state.currentFunction = stopEval.func;
      } else {
        if (!stopEval.resolvedFile.isEmpty()) rp->state.currentFile = stopEval.resolvedFile;
        if (stopEval.line > 0) rp->state.currentLine = stopEval.line;
        else if (rp->state.currentLine <= 0) rp->state.currentLine = -1;
        if (!stopEval.func.isEmpty()) rp->state.currentFunction = stopEval.func;
      }
      const QString frameArch = !stopEval.arch.isEmpty() ? stopEval.arch : m_rankArch.value(rankId);
      if (!frameArch.isEmpty()) m_rankArch[rankId] = frameArch;
      m_activeLaneIds[rankId] = stopEval.laneId;
      const QString rawFrameAddr = stopEval.addr;
      const QString stopAddress = !rawFrameAddr.isEmpty() ? rawFrameAddr : QStringLiteral("$pc");
      if (!rawFrameAddr.isEmpty()) rp->state.registers[16] = stopAddress;
      const bool isWatchTrigger = line.contains("watchpoint-trigger");
      if (isWatchTrigger) {
        handleWatchpointStopRecord(rankId, line);
        rp = currentRp();
        if (!rp) return;
      }
      if (!isWatchTrigger && !line.contains("breakpoint-hit") && rp->state.lastFiredTimestamp.isEmpty()) {
        rp->state.lastFiredTimestamp = "synced";
        flushCachedBreakpoints(rankId);
        continue;
      }
      if (line.contains("breakpoint-hit")) {
        const auto tpDisp = core::execution::TimepointTracker::instance().handleBreakpointHit(
            rankId, rp->state.currentFile, rp->state.currentLine);
        if ((rp = currentRp()) == nullptr) return;
        bool handledLogpoint = false;
        static const QRegularExpression rxArg(QStringLiteral("\\{name=\"([^\"]+)\",value=\"((?:\\\\.|[^\"])*)\"\\}")),
            rxPh(QStringLiteral("\\{([A-Za-z_][A-Za-z0-9_]*)\\}"));
        const QString curBase = QFileInfo(rp->state.currentFile).fileName();
        for (const auto& bp : m_pendingBreakpoints) {
          if (!bp.logMessage.isEmpty() && bp.line == rp->state.currentLine &&
              (bp.file == rp->state.currentFile || QFileInfo(bp.file).fileName() == curBase)) {
            QHash<QString, QString> vals;
            for (auto it = rxArg.globalMatch(line); it.hasNext();) {
              const auto m = it.next(); vals.insert(m.captured(1), mi::unescapeMiString(m.captured(2)));
            }
            bool needLocals = false;
            for (auto phIt = rxPh.globalMatch(bp.logMessage); phIt.hasNext();)
              if (!vals.contains(phIt.next().captured(1))) { needLocals = true; break; }
            if (needLocals) {
              rp->pendingLogpointMessage = bp.logMessage; rp->pendingLogpointArgs = vals;
              writeCmd(rankId, "209-stack-list-variables --simple-values\n");
            } else {
              QString msg = bp.logMessage;
              for (auto vIt = vals.constBegin(); vIt != vals.constEnd(); ++vIt) msg.replace(QStringLiteral("{%1}").arg(vIt.key()), vIt.value());
              core::BreakpointManager::instance().recordTraceTelemetry(
                  rankId, QStringLiteral("%1:%2").arg(QFileInfo(bp.file).fileName()).arg(bp.line), msg);
              emit programOutputReceived(rankId, QStringLiteral("[LOGPOINT Rank %1] %2\n").arg(rankId).arg(msg), false);
              if ((rp = currentRp()) != nullptr) {
                writeCmd(rankId, "-exec-continue\n");
                if ((rp = currentRp()) != nullptr) rp->state.currentState = RankExecutionState::Running;
              }
            }
            handledLogpoint = true; break;
          }
        }
        if (handledLogpoint) continue;
        if (tpDisp.matchedAny && !tpDisp.shouldSuspend && !tpDisp.hasCoLocatedSourceBreakpoint) {
          if ((rp = currentRp()) != nullptr) {
            writeCmd(rankId, "-exec-continue\n");
            if ((rp = currentRp()) != nullptr) rp->state.currentState = RankExecutionState::Running;
          }
          continue;
        }
      }
      if (stopEval.shouldAutoContinue) {
        writeCmd(rankId, "-exec-continue\n");
        if ((rp = currentRp()) != nullptr) rp->state.currentState = RankExecutionState::Running;
      } else {
        if (line.contains("breakpoint-hit") && m_processes.size() > 1) {
          scheduleSiblingFinalizeProbe(rankId);
        }
        writeCmd(rankId, QString("200-data-disassemble -s %1 -e \"%1 + 64\" -- 0\n").arg(stopAddress));
        const QString regArchKey = frameArch.isEmpty() ? QStringLiteral("default") : frameArch;
        if (!m_archRegisterNames.contains(regArchKey)) {
          writeCmd(rankId, QStringLiteral("214-data-list-register-names\n"));
        }
        writeCmd(rankId, QStringLiteral("-data-list-register-values r\n"));
        writeCmd(rankId, QStringLiteral("216-data-list-changed-registers\n"));
        writeCmd(rankId, "201-stack-list-variables --simple-values\n");
        if ((rp = currentRp()) == nullptr) return;
        if (const SourceLanguage fileLang = detectSourceLanguageFromFile(rp->state.currentFile);
            fileLang != SourceLanguage::Unknown) {
          updateRankLanguage(rankId, fileLang);
        }
        writeCmd(rankId, QStringLiteral("215-gdb-show language\n"));
        writeCmd(rankId, stopEval.threadId > 0 ? QString("-thread-select %1\n").arg(stopEval.threadId) : QStringLiteral("-thread-info\n"));
        const auto watchVarsCopy = m_watchVariables;
        for (const QString& varName : watchVarsCopy) {
          if (!m_varNameMap[rankId].contains(varName) && detail::validateSafeDebuggerInput(varName)) {
            const int tok = allocateWatchCreateToken(varName);
            writeCmd(rankId, QStringLiteral("%1-var-create - * %2\n")
                                 .arg(tok)
                                 .arg(detail::escapeGdbMiString(varName.trimmed())));
          }
          if (!currentRp()) return;
        }
        const auto pendingWpsCopy = m_pendingWatchpoints;
        for (const auto& wp : pendingWpsCopy) {
          if ((wp.rankFilter == -1 || wp.rankFilter == rankId) && !m_watchpointIds[rankId].contains(wp.expression)) {
            const QString modeFlag = (wp.mode == WatchpointAccessMode::Read) ? QStringLiteral("-r ")
                                     : (wp.mode == WatchpointAccessMode::ReadWrite ? QStringLiteral("-a ") : QString());
            writeCmd(rankId, QStringLiteral("206-break-watch %1%2\n").arg(modeFlag, wp.expression));
            if (!currentRp()) return;
          }
        }
        const int stopTid = stopEval.threadId > 0 ? stopEval.threadId : m_activeThreadIds.value(rankId, rankId + 1);
        if (stopEval.threadId > 0) m_activeThreadIds[rankId] = stopTid;
        const uint64_t parsedPc = stopEval.hasPc ? stopEval.pc : 0u;
        const QString stopReason = !stopEval.reason.isEmpty() ? stopEval.reason : QStringLiteral("stopped");
        requestStackAndThreads(rankId);
        rp = currentRp();
        if (!rp) return;
        const QString stopFile = rp->state.currentFile;
        const int stopLine = rp->state.currentLine;
        const QString stopFunc = rp->state.currentFunction;
        emit rankStateChanged(rankId, rp->state);
        if (!currentRp()) return;
        if (stopLine > 0 && !mi::isMissingSourceFile(stopFile)) {
          emit locationChanged(rankId, stopFile, stopLine);
          if (!currentRp()) return;
        }
        emit rankStopped(rankId, stopTid, stopReason, stopFile, stopLine, stopFunc, parsedPc);
      }
    } else if (line.startsWith("=thread-selected,") || line.startsWith("^done,new-thread-id=")) {
      static const QRegularExpression tidRe("(?:^=thread-selected,id|\\bnew-thread-id)=\"(\\d+)\""),
          laneRe("lane-id=\"(\\d+)\""), archRe("arch=\"([^\"]+)\""), fullRe("fullname=\"([^\"]+)\""),
          lnRe("line=\"(\\d+)\""), fnRe("func=\"([^\"]+)\"");
      const bool isAsyncSwitch = line.startsWith("=thread-selected,");
      const QString prevArch = m_rankArch.value(rankId);
      if (const auto tm = tidRe.match(line); tm.hasMatch()) {
        const int tid = tm.captured(1).toInt();
        m_activeThreadIds[rankId] = tid;
        if (m_rankThreads.contains(rankId)) {
          auto& list = m_rankThreads[rankId];
          for (auto& th : list) th.isCurrent = (th.threadId == tid);
          if (isAsyncSwitch) {
            emit threadsUpdated(rankId, list);
            if ((rp = currentRp()) == nullptr) return;
          }
        }
      }
      m_activeLaneIds[rankId] = laneRe.match(line).hasMatch() ? laneRe.match(line).captured(1).toInt() : -1;
      const QString nextArch = archRe.match(line).hasMatch() ? archRe.match(line).captured(1) : prevArch;
      if (!nextArch.isEmpty()) m_rankArch[rankId] = nextArch;
      const bool archChanged = (!nextArch.isEmpty() && nextArch != prevArch);
      if (isAsyncSwitch && rp->state.isStopped()) {
        if (const auto fm = fullRe.match(line); fm.hasMatch()) rp->state.currentFile = fm.captured(1);
        if (const auto lm = lnRe.match(line); lm.hasMatch()) rp->state.currentLine = lm.captured(1).toInt();
        if (const auto fnm = fnRe.match(line); fnm.hasMatch()) rp->state.currentFunction = fnm.captured(1);
        const QString regArchKey = nextArch.isEmpty() ? QStringLiteral("default") : nextArch;
        if (!m_archRegisterNames.contains(regArchKey)) {
          writeCmd(rankId, QStringLiteral("214-data-list-register-names\n"));
        }
        writeCmd(rankId, QStringLiteral("201-stack-list-variables --simple-values\n"));
        writeCmd(rankId, QStringLiteral("-data-list-register-values r\n"));
        if ((rp = currentRp()) != nullptr) emit rankStateChanged(rankId, rp->state);
      } else if (archChanged && rp->state.isStopped()) {
        const QString regArchKey = nextArch.isEmpty() ? QStringLiteral("default") : nextArch;
        if (!m_archRegisterNames.contains(regArchKey)) {
          writeCmd(rankId, QStringLiteral("214-data-list-register-names\n"));
        }
        writeCmd(rankId, QStringLiteral("-data-list-register-values r\n"));
      }
    } else if (line.startsWith("*running")) {
      m_rankLanguage.remove(rankId);
      if (rp->probingSiblingFinalize) {
        rp->probingSiblingFinalize = false;
        if (rp->state.isFinalizing()) {
          rp->resumedInFinalize = true;
          rp->state.executionTimer.start();
          if ((rp = currentRp()) != nullptr) emit rankStateChanged(rankId, rp->state);
          continue;
        }
      }
      rp->resumedInFinalize = false;
      m_rankFrames.remove(rankId);
      rp->state.currentState = RankExecutionState::Running;
      rp->state.registers.remove(16);
      rp->state.currentFunction.clear();
      rp->state.currentFile.clear();
      rp->state.currentLine = 0;
      rp->state.userAnchorAddress = 0ULL;
      rp->state.userAnchorFile.clear();
      rp->state.userAnchorLine = 0;
      rp->state.executionTimer.start();
      cancelInFlightVarChildQueries(rankId);
      if ((rp = currentRp()) != nullptr) emit rankStateChanged(rankId, rp->state);
    } else if (lineTok == 215 && restAfterCaret.startsWith(QLatin1String("done"))) {
      static const QRegularExpression langValRe(QStringLiteral("value=\"((?:\\\\.|[^\"])*)\""));
      const auto lm = langValRe.match(line);
      const QString rawVal = lm.hasMatch() ? mi::unescapeMiString(lm.captured(1)) : QString();
      updateRankLanguage(rankId, detectSourceLanguageFromGdbShow(rawVal, rp->state.currentFile));
    } else if (m_pendingWatchCreateTokenToName.contains(lineTok) ||
               (caretPos >= 3 && line.startsWith(QLatin1String("30")) && lineTok >= 300 && lineTok < 4000)) {
      QString varName;
      if (m_pendingWatchCreateTokenToName.contains(lineTok)) {
        varName = m_pendingWatchCreateTokenToName.take(lineTok);
      } else {
        static const QRegularExpression legacyIdxRe(QStringLiteral("^30(\\d+)\\^"));
        if (const auto im = legacyIdxRe.match(line); im.hasMatch()) {
          const int varIdx = im.captured(1).toInt();
          if (varIdx >= 0 && varIdx < static_cast<int>(m_watchVariables.size())) varName = m_watchVariables[varIdx];
        }
      }
      if (!varName.isEmpty()) {
        if (restAfterCaret.startsWith(QLatin1String("done"))) {
          static const QRegularExpression evalRe(QStringLiteral("name=\"([^\"]+)\".*?value=\"((?:\\\\.|[^\"])*)\""));
          if (const auto match = evalRe.match(restAfterCaret); match.hasMatch()) {
            const QString varId = match.captured(1);
            m_varNameMap[rankId][varName] = varId; m_varNameRevMap[rankId][varId] = varName;
            rp->state.variableWatches[varName] = mi::unescapeMiString(match.captured(2));
            emit rankStateChanged(rankId, rp->state);
          }
        } else if (restAfterCaret.startsWith(QLatin1String("error"))) {
          rp->state.variableWatches[varName] = "<Out of Scope>";
          m_varNameMap[rankId].remove(varName);
          emit rankStateChanged(rankId, rp->state);
        }
      }
    } else if (line.contains("^done,changelist=")) {
      bool hasList = false;
      const QString listBody = mi::extractMiListBody(line, QStringLiteral("changelist=["), &hasList);
      bool updated = false;
      if (hasList) {
        for (const QString& objStr : mi::extractTopLevelMiTuples(listBody)) {
          const auto fields = mi::parseMiTupleFields(objStr);
          const QString varId = fields.value(QStringLiteral("name"));
          if (varId.isEmpty() || !m_varNameRevMap.contains(rankId) || !m_varNameRevMap[rankId].contains(varId)) continue;
          const QString varName = m_varNameRevMap[rankId][varId];
          const QString inScope = fields.value(QStringLiteral("in_scope"));
          if (inScope.isEmpty() || inScope == QLatin1String("true")) {
            if (fields.contains(QStringLiteral("value"))) {
              rp->state.variableWatches[varName] = fields.value(QStringLiteral("value"));
              updated = true;
            }
          } else {
            rp->state.variableWatches[varName] = "Out of scope";
            writeCmd(rankId, QString("-var-delete %1\n").arg(varId));
            m_varNameMap[rankId].remove(varName);
            m_varNameRevMap[rankId].remove(varId);
            updated = true;
            if ((rp = currentRp()) == nullptr) return;
          }
        }
      }
      if (updated && (rp = currentRp()) != nullptr) emit rankStateChanged(rankId, rp->state);
    } else if (line.startsWith("^done,memory=[")) {
      if (isMockRank(rankId) && m_pendingPluginMemReads.contains(rankId) && !m_pendingPluginMemReads[rankId].isEmpty()) {
        const int tok = m_pendingPluginMemReads[rankId].takeFirst();
        emit pluginMemoryChunkReady(rankId, tok, decodeMiMemoryHexBlocks(line), QString());
        continue;
      }
      static const QRegularExpression memRe("begin=\"([^\"]+)\".*?contents=\"([^\"]+)\"");
      if (const auto match = memRe.match(line); match.hasMatch()) {
        bool ok = false;
        const qint64 beginAddress = match.captured(1).toULongLong(&ok, 16);
        const QString hex = match.captured(2);
        emit memoryDataReady(rankId, beginAddress, hex);
        if (!currentRp()) return;
        emit memoryRead(rankId, match.captured(1), QByteArray::fromHex(hex.toLatin1()));
      }
    } else if ((lineTok == 214 && restAfterCaret.startsWith(QLatin1String("done,register-names=["))) ||
               line.startsWith("^done,register-names=[")) {
      const int lb = line.indexOf(QLatin1Char('[')), rb = line.lastIndexOf(QLatin1Char(']'));
      if (lb >= 0 && rb > lb) {
        static const QRegularExpression quotedNameRe(QStringLiteral("\"((?:\\\\.|[^\"])*)\""));
        const QString rawArch = m_rankArch.value(rankId);
        const QString archKey = rawArch.isEmpty() ? QStringLiteral("default") : rawArch;
        QHash<int, QString>& nameTable = m_archRegisterNames[archKey];
        int regIdx = 0;
        for (auto it = quotedNameRe.globalMatch(line.mid(lb + 1, rb - lb - 1)); it.hasNext(); ++regIdx) {
          const QString rn = mi::unescapeMiString(it.next().captured(1)).trimmed();
          if (!rn.isEmpty()) nameTable.insert(regIdx, rn);
        }
      }
    } else if ((lineTok == 216 && restAfterCaret.startsWith(QLatin1String("done,changed-registers=["))) ||
               line.startsWith("^done,changed-registers=[")) {
      // Consumed cleanly so -data-list-changed-registers never produces unknown-record noise.
    } else if (line.startsWith("^done,register-values=[")) {
      static const QRegularExpression regRe("number=\"(\\d+)\".*?value=\"((?:\\\\.|[^\"])*)\"");
      QJsonArray jsonRegs;
      bool updated = false;
      const QString rawArch = m_rankArch.value(rankId);
      const QString archKey = rawArch.isEmpty() ? QStringLiteral("default") : rawArch;
      const bool useArchTable = m_archRegisterNames.contains(archKey);
      const bool useDefaultTable = (!useArchTable && m_archRegisterNames.contains(QStringLiteral("default")));
      const bool useFallbackGpuTable = (!useArchTable && !useDefaultTable && m_archRegisterNames.contains(QStringLiteral("gpu")));
      for (auto it = regRe.globalMatch(line); it.hasNext();) {
        const auto m = it.next();
        const int regNum = m.captured(1).toInt();
        const QString regVal = mi::unescapeMiString(m.captured(2));
        rp->state.registers[regNum] = regVal;
        QString name = useArchTable
                           ? m_archRegisterNames[archKey].value(regNum)
                           : (useDefaultTable
                                  ? m_archRegisterNames[QStringLiteral("default")].value(regNum)
                                  : ((useFallbackGpuTable && regNum >= 18)
                                         ? m_archRegisterNames[QStringLiteral("gpu")].value(regNum)
                                         : x86RegName(regNum)));
        if (name == QLatin1String("pc")) rp->state.registers[16] = regVal;
        if (!name.isEmpty()) jsonRegs.append(QJsonObject{{"name", name}, {"value", regVal}});
        updated = true;
      }
      if (updated) {
        if (!jsonRegs.isEmpty()) emit registersUpdated(rankId, jsonRegs);
        if ((rp = currentRp()) != nullptr) emit rankStateChanged(rankId, rp->state);
      }
    } else if (handleBreakpointMiRecord(rankId, line)) {
    } else if (lineTok == 100 || (lineTok >= 102000 && lineTok < 102900)) {
      const PendingHoverQuery hq = m_hoverTokenQueries.contains(lineTok)
                                       ? m_hoverTokenQueries.take(lineTok)
                                       : PendingHoverQuery{rp->lastHoverVarName, rp->lastHoverPos};
      static const QRegularExpression valHoverRe("\\^done,value=\"((?:\\\\.|[^\"])*)\""),
          errHoverRe("msg=\"((?:\\\\.|[^\"])*)\"");
      if (restAfterCaret.startsWith(QLatin1String("done"))) {
        if (const auto match = valHoverRe.match(line); match.hasMatch()) {
          emit hoverEvaluationComplete(hq.varName, mi::unescapeMiString(match.captured(1)), hq.globalPos);
        }
      } else if (const auto match = errHoverRe.match(line); match.hasMatch()) {
        emit hoverEvaluationUnavailable(hq.varName, mi::unescapeMiString(match.captured(1)), hq.globalPos);
      }
    } else if (lineTok == 101 || (lineTok >= 101000 && lineTok < 101900)) {
      const QString resolvedExpr = m_evalTokenExprs.contains(lineTok)
                                       ? m_evalTokenExprs.take(lineTok)
                                       : rp->lastEvalExpression;
      if (restAfterCaret.startsWith(QLatin1String("done"))) {
        static const QRegularExpression valRe("\\^done,value=\"((?:\\\\.|[^\"])*)\"");
        if (const auto m = valRe.match(line); m.hasMatch()) {
          emit expressionEvaluated(rankId, resolvedExpr, mi::unescapeMiString(m.captured(1)));
        }
      } else if (restAfterCaret.startsWith(QLatin1String("error"))) {
        static const QRegularExpression errRe("msg=\"((?:\\\\.|[^\"])*)\"");
        if (const auto m = errRe.match(line); m.hasMatch()) {
          emit expressionEvaluated(rankId, resolvedExpr, QStringLiteral("Error: ") + mi::unescapeMiString(m.captured(1)));
        }
      }
    } else if (lineTok == 200) {
      if (line.contains("asm_insns=")) {
        if (const QString prettyAsm = formatMiDisassembly(line); !prettyAsm.isEmpty()) {
          rp->state.disassemblyText = prettyAsm;
          emit rankStateChanged(rankId, rp->state);
          if (!currentRp()) return;
        }
      }
      writeCmd(rankId, "-var-update 1 *\n");
    } else if (lineTok == 201 &&
               (restAfterCaret.startsWith(QLatin1String("done,variables=[")) ||
                restAfterCaret.startsWith(QLatin1String("done,locals=[")))) {
      const QString listKey = restAfterCaret.startsWith(QLatin1String("done,variables=["))
                                  ? QStringLiteral("variables=[")
                                  : QStringLiteral("locals=[");
      bool hasList = false;
      const QString listBody = mi::extractMiListBody(line, listKey, &hasList);
      QJsonArray locals;
      QHash<QString, int> idxByName;
      if (hasList) {
        for (const QString& tuple : mi::extractTopLevelMiTuples(listBody)) {
          const auto fields = mi::parseMiTupleFields(tuple);
          const QString varName = fields.value(QStringLiteral("name"));
          if (varName.isEmpty() || varName.endsWith(QStringLiteral("@entry"))) continue;
          const QString varVal = fields.contains(QStringLiteral("value"))
                                     ? fields.value(QStringLiteral("value"))
                                     : QStringLiteral("{...}");
          const QString varType = !fields.value(QStringLiteral("type")).isEmpty()
                                      ? fields.value(QStringLiteral("type"))
                                      : QStringLiteral("compound");
          const QJsonObject entry{{"name", varName}, {"type", varType}, {"value", varVal}, {"variablesReference", 0}};
          if (idxByName.contains(varName)) {
            const int prevIdx = idxByName.value(varName);
            const QString prevVal = locals.at(prevIdx).toObject().value("value").toString();
            if ((prevVal == QLatin1String("{...}") || prevVal.isEmpty()) && varVal != QLatin1String("{...}") && !varVal.isEmpty()) locals[prevIdx] = entry;
            continue;
          }
          idxByName.insert(varName, locals.size());
          locals.append(entry);
        }
      }
      emit localsUpdated(rankId, locals);
    } else if (line.startsWith("^done,variables=[")) {
      emit stackVariableNamesListed(rankId, mi::parseStackListVariableNames(line));
    } else if (line.startsWith("^done,name=\"var_")) {
      mi::MiVarCreateRecord rec;
      if (mi::parseVarCreateRecord(line, &rec)) {
        emit variableObjectCreated(rankId, rec.varobjName, rec.symbolName, rec.type, rec.value, rec.numChildren);
      }
    } else if (line.startsWith("^done,numchild=") && line.contains("children=[")) {
      QString parentVarobj;
      QVariantList children;
      if (mi::parseVarListChildrenRecord(line, &parentVarobj, &children)) {
        emit variableObjectChildrenListed(rankId, parentVarobj, children);
      }
    } else if (handleMiStackOrThreadRecord(rankId, line)) {
    } else if (line.contains("^done,value=\"")) {
      int evalTok = 0;
      QString evalAddr;
      if (mi::parseTokenizedEvalAddressRecord(line, &evalTok, &evalAddr)) {
        emit tokenizedAddressEvaluated(rankId, evalTok, evalAddr);
      }
    } else if (line.startsWith("^error")) {
      QString msg = extractMiErrorMsg(line);
      msg.replace(QLatin1Char('\n'), QLatin1Char(' '));
      if (isMockRank(rankId) && m_pendingPluginMemReads.contains(rankId) && !m_pendingPluginMemReads[rankId].isEmpty()) {
        const int tok = m_pendingPluginMemReads[rankId].takeFirst();
        emit pluginMemoryChunkReady(rankId, tok, QByteArray(), msg);
        continue;
      }
      if (!rp->state.isStopped() &&
          (msg.contains(QStringLiteral("No registers"), Qt::CaseInsensitive) ||
           msg.contains(QStringLiteral("The program is not being run"), Qt::CaseInsensitive) ||
           msg.contains(QStringLiteral("Selected thread is running"), Qt::CaseInsensitive))) {
        continue;
      }
      const int retryWindowSec = static_cast<int>(
          core::ConfigManager::instance().hpcSettings().attachRetryTimeout / std::chrono::seconds(1));
      const int maxAttachRetries = (std::max)(4, retryWindowSec * 4);
      if (rp->pendingAttach && rp->isRemoteAttach && !rp->remoteTargetSelectCmd.isEmpty() &&
          rp->remoteAttachRetries < maxAttachRetries &&
          (msg.contains(QStringLiteral("Connection refused"), Qt::CaseInsensitive) ||
           msg.contains(QStringLiteral("Connection reset"), Qt::CaseInsensitive) ||
           msg.contains(QStringLiteral("Remote communication error"), Qt::CaseInsensitive) ||
           msg.contains(QStringLiteral("End of file"), Qt::CaseInsensitive) ||
           msg.contains(QStringLiteral("Timed out"), Qt::CaseInsensitive))) {
        ++rp->remoteAttachRetries;
        QTimer::singleShot(250, this, [this, rankId, sessionGen]() {
          if (isRankValidForGen(rankId, sessionGen) && m_processes[rankId]->pendingAttach) {
            writeCmd(rankId, m_processes[rankId]->remoteTargetSelectCmd);
          }
        });
        continue;
      }
      const bool wasPendingAttachErr = rp->pendingAttach;
      emit debuggerConsoleOutput(rankId, QStringLiteral("Error: ") + msg, true);
      if (wasPendingAttachErr || msg.contains(QStringLiteral("ptrace"), Qt::CaseInsensitive) ||
          msg.contains(QStringLiteral("Operation not permitted"), Qt::CaseInsensitive) ||
          msg.contains(QStringLiteral("Cannot attach"), Qt::CaseInsensitive)) {
        terminateAllSessions();
        emit sessionErrorOccurred(msg);
        return;
      }
    } else if (line.startsWith("rocgdb execution Failed:")) {
      emit debuggerConsoleOutput(rankId, line, true);
      terminateAllSessions();
      emit sessionErrorOccurred(line);
      return;
    } else if (line.contains("asm_insns=")) {
      if (const QString prettyAsm = formatMiDisassembly(line); !prettyAsm.isEmpty()) {
        rp->state.disassemblyText = prettyAsm;
        emit rankStateChanged(rankId, rp->state);
      }
    } else if (line.startsWith("@\"")) {
      const QString rawTxt = line.mid(2, line.endsWith('"') ? line.size() - 3 : line.size() - 2);
      const QString txt = mi::unescapeMiString(rawTxt);
      if (const QString cleaned = txt.trimmed(); !cleaned.isEmpty()) batchedProgramOut << cleaned;
    } else {
      static const QRegularExpression miPrefRe("^\\d*[\\^*+=~&@]|^\\(gdb\\)");
      if (!miPrefRe.match(line).hasMatch() && !line.startsWith("[New ") && !line.startsWith("[Thread ") &&
          !line.startsWith("[Inferior ") && !line.startsWith("[Detaching") && !line.startsWith("Reading symbols") &&
          !line.startsWith("warning:") && !line.startsWith("Not successful in running rocgdb") &&
          !line.startsWith("Checking for working Python Version"))
        batchedProgramOut << line;
    }
  }
  if (!batchedProgramOut.isEmpty()) emit programOutputReceived(rankId, batchedProgramOut.join(QLatin1Char('\n')), false);
}

}  // namespace gridlock
