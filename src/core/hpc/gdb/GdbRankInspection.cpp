/**
 * @file GdbRankInspection.cpp
 * @brief GDB/MI3 64-frame backtrace, OS/OpenMP thread list, lazy varobj expansion, and caller frame switching handlers.
 *
 * Implements `GdbRankCoordinator::requestStackAndThreads`, `selectStackFrame`,
 * `requestVariableChildren`, and brace-balanced GDB/MI3 `stack=[...]` / `threads=[...]` /
 * `children=[...]` record parsers. Watchpoint, catchpoint, breakpoint, signal, and
 * execution MI command builders reside in `GdbRankCommands.cpp`.
 */

#include "GdbRankCoordinator.hpp"
#include "GdbMiParser.hpp"
#include "MiSanitizer.hpp"
#include "../analysis/DeadlockAnalyzer.hpp"
#include "../system/HpcIpcCleaner.hpp"

#include <signal.h>
#include <unistd.h>
#include <algorithm>

#include <QFileInfo>
#include <QRegularExpression>

namespace gridlock {

namespace detail {

QString escapeGdbMiString(const QString& str);

/** @brief Validates interactive GDB input via `MiSanitizer`, blocking shell escapes while permitting `$reg` / `&var`. */
bool validateSafeDebuggerInput(const QString& rawInput) {
  if (rawInput.contains(QChar('\0')) || rawInput.contains(QLatin1Char('\n')) || rawInput.contains(QLatin1Char('\r'))) return false;
  const QString trimmed = rawInput.trimmed();
  if (trimmed.isEmpty()) return false;
  static const QRegularExpression shellPrefixRe(
      QStringLiteral("^(?:!|\\||shell(?:\\s|$)|pipe(?:\\s|\\||$)|make(?:\\s|$))"),
      QRegularExpression::CaseInsensitiveOption);
  if (shellPrefixRe.match(trimmed).hasMatch() || trimmed.contains(QStringLiteral("$(")) ||
      trimmed.contains(QStringLiteral("${")) || trimmed.contains(QStringLiteral("&&")) ||
      trimmed.contains(QStringLiteral("||"))) {
    return false;
  }
  QString masked = trimmed;
  static const QRegularExpression benignRegAddrRe(
      QStringLiteral("\\$(?=[A-Za-z0-9_])|&(?=\\s*[A-Za-z0-9_(~$])|(?<=[A-Za-z0-9_)])\\s*\\|\\s*(?=[A-Za-z0-9_(~$])"));
  masked.replace(benignRegAddrRe, QStringLiteral(" _GL_OP_ "));
  const auto res = core::MiSanitizer::sanitize(masked.toStdString());
  return !res.dropped && !res.depthExceeded && !res.wasTruncated;
}

/** @brief Unescapes GDB/MI C-style string escapes in a single pass via `mi::unescapeMiString`. */
QString unescapeMiValue(QString raw) {
  return mi::unescapeMiString(raw);
}

}  // namespace detail

namespace {

QString extractQuotedStreamPayload(const QString& line) {
  QString payload = line.mid(1).trimmed();
  if (payload.startsWith(QLatin1Char('"')) && payload.endsWith(QLatin1Char('"')) && payload.size() >= 2) {
    payload = mi::unescapeMiString(payload.mid(1, payload.size() - 2));
  }
  return payload;
}

bool isValidVarObjName(const QString& name) {
  static const QRegularExpression kVarObjRe(QStringLiteral("^[A-Za-z0-9_.-]+$"));
  return !name.isEmpty() && name.size() <= 256 && kVarObjRe.match(name).hasMatch();
}

}  // namespace

void GdbRankCoordinator::createVariableObject(int rankId, const QString& varobjName, const QString& expression) {
  const QString cleanName = varobjName.trimmed();
  const QString cleanExpr = expression.trimmed();
  if (!isValidVarObjName(cleanName) || cleanExpr.isEmpty() || !detail::validateSafeDebuggerInput(cleanExpr)) return;
  writeCmd(rankId, QStringLiteral("-var-create %1 * %2\n").arg(cleanName, detail::escapeGdbMiString(cleanExpr)));
}

void GdbRankCoordinator::listVariableObjectChildren(int rankId, const QString& varobjName) {
  const QString cleanName = varobjName.trimmed();
  if (!isValidVarObjName(cleanName)) return;
  writeCmd(rankId, QStringLiteral("-var-list-children --all-values %1\n").arg(cleanName));
}

void GdbRankCoordinator::deleteVariableObject(int rankId, const QString& varobjName) {
  const QString cleanName = varobjName.trimmed();
  if (!isValidVarObjName(cleanName)) return;
  writeCmd(rankId, QStringLiteral("-var-delete %1\n").arg(cleanName));
}

void GdbRankCoordinator::evaluateTokenizedAddress(int rankId, int token, const QString& symbolName) {
  const QString cleanSym = symbolName.trimmed();
  if (token <= 0 || cleanSym.isEmpty() || !detail::validateSafeDebuggerInput(cleanSym)) return;
  writeCmd(rankId, QStringLiteral("%1-data-evaluate-expression %2\n")
                       .arg(token)
                       .arg(detail::escapeGdbMiString(QStringLiteral("&(%1)").arg(cleanSym))));
}

void GdbRankCoordinator::cancelInFlightVarChildQueries(int rankId) {
  QList<int> cancelledIds;
  for (auto it = m_varChildQueries.constBegin(); it != m_varChildQueries.constEnd(); ++it) {
    if (it.value().rankId == rankId) cancelledIds.append(it.key());
  }
  if (cancelledIds.isEmpty()) return;
  const QSet<int> cancelledSet(cancelledIds.cbegin(), cancelledIds.cend());
  for (auto it = m_tokenToVarCreateQuery.begin(); it != m_tokenToVarCreateQuery.end();) {
    it = cancelledSet.contains(it.value()) ? m_tokenToVarCreateQuery.erase(it) : std::next(it);
  }
  for (auto it = m_tokenToVarListQuery.begin(); it != m_tokenToVarListQuery.end();) {
    it = cancelledSet.contains(it.value()) ? m_tokenToVarListQuery.erase(it) : std::next(it);
  }
  const uint64_t sessionGen = m_sessionGeneration;
  for (int qId : cancelledIds) {
    const auto q = m_varChildQueries.take(qId);
    if (!q.rootVarObj.isEmpty() && isRankValidForGen(rankId, sessionGen)) {
      m_processes[rankId]->deferredVarDeletes.append(QStringLiteral("-var-delete \"%1\"\n").arg(q.rootVarObj));
    }
    emit variableChildrenUpdated(rankId, q.parentExpression, {});
    if (m_sessionGeneration != sessionGen) return;
  }
}

/** @brief Queries up to 64 call-stack frames (`-stack-list-frames 0 63`) and live threads (`-thread-info`) on @p rank. */
void GdbRankCoordinator::requestStackAndThreads(int rank) {
  if (rank < 0 || rank >= static_cast<int>(m_processes.size())) return;
  auto& rp = m_processes[rank];
  if (!rp || !rp->state.isStopped()) return;
  if (m_rankThreads.contains(rank)) emit threadsUpdated(rank, m_rankThreads.value(rank));
  if (m_rankFrames.contains(rank)) emit stackTraceUpdated(rank, m_rankFrames.value(rank));
  writeCmd(rank, QStringLiteral("202-stack-list-frames 0 63\n"));
  writeCmd(rank, QStringLiteral("203-thread-info\n"));
}

/** @brief Parses MI `202..213` stack, thread, console REPL, watchpoint, signal, completion, and `>= 4000` varobj records. */
bool GdbRankCoordinator::handleMiStackOrThreadRecord(int rankId, const QString& line) {
  if (handleCheckpointMiRecord(rankId, line)) return true;

  if (m_pendingCompletePrefix.contains(rankId) && (line.startsWith(QLatin1Char('~')) || line.startsWith(QLatin1Char('&')))) {
    const QString payload = extractQuotedStreamPayload(line);
    if (!payload.isEmpty()) m_completeBuffer[rankId] += payload;
    return true;
  }
  if (line.startsWith(QLatin1String("211^done")) || line.startsWith(QLatin1String("211^error"))) {
    const QString prefix = m_pendingCompletePrefix.take(rankId), buffered = m_completeBuffer.take(rankId);
    QStringList completions;
    if (line.startsWith(QLatin1String("211^done"))) {
      for (const QString& rawLn : buffered.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString item = rawLn.trimmed();
        if (!item.isEmpty() && !completions.contains(item)) {
          completions.append(item);
          if (completions.size() >= 100) break;
        }
      }
    }
    emit consoleCompletionsReady(prefix, completions);
    return true;
  }

  if (m_pendingInfoHandle.value(rankId, false) && (line.startsWith(QLatin1Char('~')) || line.startsWith(QLatin1Char('&')))) {
    const QString payload = extractQuotedStreamPayload(line);
    if (!payload.isEmpty()) m_infoHandleBuffer[rankId] += payload;
    return true;
  }
  if (line.startsWith(QLatin1String("210^done")) || line.startsWith(QLatin1String("210^error"))) {
    m_pendingInfoHandle[rankId] = false;
    const QString buffered = m_infoHandleBuffer.take(rankId);
    if (line.startsWith(QLatin1String("210^done"))) {
      static const QRegularExpression sigRowRe(
          QStringLiteral("^\\s*(SIG[A-Z0-9+-]+)\\s+(Yes|No)\\s+(Yes|No)\\s+(Yes|No)\\s*(.*)$"),
          QRegularExpression::CaseInsensitiveOption);
      QVector<SignalDisposition> rows;
      for (const QString& rawLn : buffered.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        if (const auto m = sigRowRe.match(rawLn); m.hasMatch()) {
          SignalDisposition disp = {m.captured(1).toUpper(),
                                 m.captured(2).compare(QStringLiteral("Yes"), Qt::CaseInsensitive) == 0,
                                 m.captured(3).compare(QStringLiteral("Yes"), Qt::CaseInsensitive) == 0,
                                 m.captured(4).compare(QStringLiteral("Yes"), Qt::CaseInsensitive) == 0,
                                 m.captured(5).trimmed()};
          m_signalDispositions[disp.signal] = disp;
          rows.append(disp);
        }
      }
      if (!rows.isEmpty()) emit signalDispositionsReady(rankId, rows);
    }
    return true;
  }

  if (m_pendingConsoleCmdCount.value(rankId, 0) > 0 && (line.startsWith(QLatin1Char('~')) || line.startsWith(QLatin1Char('&')))) {
    const QString payload = extractQuotedStreamPayload(line);
    if (!payload.trimmed().isEmpty()) m_consoleReplyBuffer[rankId] += payload;
    return true;
  }
  if (line.startsWith(QLatin1String("204^done")) || line.startsWith(QLatin1String("204^error"))) {
    m_pendingConsoleCmdCount[rankId] = (std::max)(0, m_pendingConsoleCmdCount.value(rankId, 0) - 1);
    const QString buffered = m_consoleReplyBuffer.take(rankId).trimmed();
    if (line.startsWith(QLatin1String("204^error"))) {
      static const QRegularExpression msgRe(QStringLiteral("msg=\"((?:\\\\.|[^\"])*)\""));
      const auto mm = msgRe.match(line);
      emit debuggerConsoleOutput(rankId, QStringLiteral("Error: %1").arg(mm.hasMatch() ? detail::unescapeMiValue(mm.captured(1)) : buffered), true);
    } else if (!buffered.isEmpty()) {
      emit debuggerConsoleOutput(rankId, buffered, false);
    }
    return true;
  }

  if (line.startsWith(QLatin1String("205^done")) || line.startsWith(QLatin1String("205^error"))) {
    static const QRegularExpression valRe(QStringLiteral("value=\"((?:\\\\.|[^\"])*)\""));
    static const QRegularExpression msgRe(QStringLiteral("msg=\"((?:\\\\.|[^\"])*)\""));
    if (line.startsWith(QLatin1String("205^error"))) {
      const auto mm = msgRe.match(line);
      emit debuggerConsoleOutput(rankId, QStringLiteral("Error: %1").arg(mm.hasMatch() ? detail::unescapeMiValue(mm.captured(1)) : line), true);
    } else {
      const auto vm = valRe.match(line);
      const QString out = vm.hasMatch() ? detail::unescapeMiValue(vm.captured(1)) : line.mid(QStringLiteral("205^done").size()).trimmed();
      emit debuggerConsoleOutput(rankId, out.isEmpty() ? QStringLiteral("OK") : out, false);
    }
    return true;
  }

  if (line.startsWith(QLatin1String("209^done")) || line.startsWith(QLatin1String("209^error"))) {
    const uint64_t sessionGen = m_sessionGeneration;
    if (isRankValidForGen(rankId, sessionGen) && !m_processes[rankId]->pendingLogpointMessage.isEmpty()) {
      auto& rp = m_processes[rankId];
      static const QRegularExpression rxLv(QStringLiteral("\\{name=\"([^\"]+)\",(?:type=\"[^\"]*\",)?value=\"((?:\\\\.|[^\"])*)\"\\}"));
      for (auto it = rxLv.globalMatch(line); it.hasNext();) {
        const auto m = it.next();
        rp->pendingLogpointArgs.insert(m.captured(1), detail::unescapeMiValue(m.captured(2)));
      }
      QString msg = rp->pendingLogpointMessage;
      for (auto vIt = rp->pendingLogpointArgs.constBegin(); vIt != rp->pendingLogpointArgs.constEnd(); ++vIt) {
        msg.replace(QStringLiteral("{%1}").arg(vIt.key()), vIt.value());
      }
      rp->pendingLogpointMessage.clear();
      rp->pendingLogpointArgs.clear();
      emit programOutputReceived(rankId, QStringLiteral("[LOGPOINT Rank %1] %2\n").arg(rankId).arg(msg), false);
      if (!isRankValidForGen(rankId, sessionGen)) return true;
      writeCmd(rankId, "-exec-continue\n");
      if (isRankValidForGen(rankId, sessionGen)) m_processes[rankId]->state.currentState = RankExecutionState::Running;
    }
    return true;
  }

  if (line.startsWith(QLatin1String("206^done")) || line.startsWith(QLatin1String("206^error"))) {
    if (line.startsWith(QLatin1String("206^done"))) {
      static const QRegularExpression wpRe(QStringLiteral("(?:wpt|hw-awpt|hw-rwpt)=\\{number=\"(\\d+)\",exp=\"((?:\\\\.|[^\"])*)\""));
      if (const auto wm = wpRe.match(line); wm.hasMatch()) m_watchpointIds[rankId][detail::unescapeMiValue(wm.captured(2))] = wm.captured(1).toInt();
    } else {
      static const QRegularExpression msgRe(QStringLiteral("msg=\"((?:\\\\.|[^\"])*)\""));
      if (const auto mm = msgRe.match(line); mm.hasMatch()) emit debuggerConsoleOutput(rankId, QStringLiteral("Watchpoint error: %1").arg(detail::unescapeMiValue(mm.captured(1))), true);
    }
    return true;
  }

  // 1. Parse 64-frame backtrace response (`202^done,stack=[frame={...},...]`).
  if (line.startsWith(QLatin1String("202^done,stack=["))) {
    const uint64_t sessionGen = m_sessionGeneration;
    static const QRegularExpression levelRe(QStringLiteral("level=\"(\\d+)\"")), addrRe(QStringLiteral("addr=\"(0x[0-9a-fA-F]+)\"")),
        funcRe(QStringLiteral("func=\"((?:\\\\.|[^\"])*)\"")), fullRe(QStringLiteral("fullname=\"((?:\\\\.|[^\"])*)\"")),
        fileRe(QStringLiteral("file=\"((?:\\\\.|[^\"])*)\"")), lineRe(QStringLiteral("line=\"(\\d+)\""));
    const QVector<QString> tuples = mi::extractTopLevelMiTuples(mi::extractMiListBody(line, QStringLiteral("stack=[")));
    QVector<StackFrameEntry> frames;
    frames.reserve(tuples.size());
    for (int idx = 0; idx < tuples.size(); ++idx) {
      const QString& t = tuples.at(idx);
      StackFrameEntry entry;
      const auto lm = levelRe.match(t);
      entry.level = lm.hasMatch() ? lm.captured(1).toInt() : idx;
      entry.frameId = entry.level;
      if (const auto am = addrRe.match(t); am.hasMatch()) { bool ok = false; entry.address = am.captured(1).mid(2).toULongLong(&ok, 16); }
      const auto fnm = funcRe.match(t);
      entry.function = fnm.hasMatch() ? detail::unescapeMiValue(fnm.captured(1)) : QStringLiteral("??");
      const auto flm = fullRe.match(t), fim = fileRe.match(t);
      entry.file = (flm.hasMatch() && !flm.captured(1).isEmpty()) ? detail::unescapeMiValue(flm.captured(1))
                                                                  : (fim.hasMatch() ? detail::unescapeMiValue(fim.captured(1)) : QString());
      const auto lnm = lineRe.match(t);
      entry.line = lnm.hasMatch() ? lnm.captured(1).toInt() : 0;
      frames.append(entry);
    }
    m_rankFrames[rankId] = frames;
    emit stackTraceUpdated(rankId, frames);
    if (!isRankValidForGen(rankId, sessionGen)) return true;

    if (auto& rp = m_processes[rankId]; !rp->state.isExited() && gridlock::core::DeadlockAnalyzer::hasFinalizeFrame(frames)) {
      const auto anchor = gridlock::core::DeadlockAnalyzer::findFinalizeUserAnchorFrame(frames);
      rp->state.setExecutionState(RankExecutionState::Finalizing);
      rp->state.currentFunction = QStringLiteral("MPI_Finalize");
      if (anchor.has_value()) {
        rp->state.userAnchorAddress = anchor->address;
        rp->state.userAnchorFile = anchor->file;
        rp->state.userAnchorLine = anchor->line;
        if (anchor->address != 0ULL) {
          rp->state.registers[16] = QStringLiteral("0x%1").arg(anchor->address, 8, 16, QChar('0'));
        } else {
          rp->state.registers[16] = QStringLiteral("MPI_Finalize");
        }
      } else {
        rp->state.registers[16] = QStringLiteral("MPI_Finalize");
      }
      emit rankStateChanged(rankId, rp->state);
      if (!isRankValidForGen(rankId, sessionGen)) return true;
    }

    if (m_pendingFrameSelect.contains(rankId)) {
      const int targetLevel = m_pendingFrameSelect.take(rankId);
      for (const auto& f : frames) {
        if (f.level == targetLevel && isRankValidForGen(rankId, sessionGen)) {
          auto& rp = m_processes[rankId];
          rp->state.currentFunction = f.function;
          if (!f.file.isEmpty() && f.line > 0) {
            rp->state.currentFile = f.file;
            rp->state.currentLine = f.line;
          }
          if (const SourceLanguage fileLang = detectSourceLanguageFromFile(f.file);
              fileLang != SourceLanguage::Unknown) {
            updateRankLanguage(rankId, fileLang);
            if (!isRankValidForGen(rankId, sessionGen)) return true;
          }
          if (f.address != 0ULL) {
            const QString hexAddr = QStringLiteral("0x%1").arg(f.address, 0, 16);
            m_processes[rankId]->state.registers[16] = hexAddr;
            writeCmd(rankId, QStringLiteral("200-data-disassemble -s %1 -e \"%1 + 64\" -- 0\n").arg(hexAddr));
            if (!isRankValidForGen(rankId, sessionGen)) return true;
          }
          if (!f.file.isEmpty() && f.line > 0) {
            emit locationChanged(rankId, f.file, f.line);
            if (!isRankValidForGen(rankId, sessionGen)) return true;
          }
          emit rankStateChanged(rankId, m_processes[rankId]->state);
          break;
        }
      }
      if (isRankValidForGen(rankId, sessionGen)) {
        writeCmd(rankId, QStringLiteral("215-gdb-show language\n"));
      }
    }
    return true;
  }

  // 2. Parse OS / OpenMP / GPU wavefront thread list response (`203^done,threads=[...]` or `^done,threads=[...]`).
  if (line.startsWith(QLatin1String("203^done,threads=[")) || line.startsWith(QLatin1String("^done,threads=["))) {
    static const QRegularExpression curThreadRe(QStringLiteral("current-thread-id=\"(\\d+)\"")), idRe(QStringLiteral("\\bid=\"(\\d+)\"")),
        nameRe(QStringLiteral("\\bname=\"((?:\\\\.|[^\"])*)\"")), targetIdRe(QStringLiteral("target-id=\"((?:\\\\.|[^\"])*)\"")),
        stateRe(QStringLiteral("\\bstate=\"([^\"]+)\"")), funcRe(QStringLiteral("func=\"((?:\\\\.|[^\"])*)\"")),
        fileRe(QStringLiteral("file=\"((?:\\\\.|[^\"])*)\"")), lineRe(QStringLiteral("line=\"(\\d+)\"")),
        archRe(QStringLiteral("arch=\"([^\"]+)\""));
    const auto curMatch = curThreadRe.match(line);
    const int currentThreadId = curMatch.hasMatch() ? curMatch.captured(1).toInt() : m_activeThreadIds.value(rankId, 1);
    if (currentThreadId > 0) m_activeThreadIds[rankId] = currentThreadId;
    const QVector<QString> tuples = mi::extractTopLevelMiTuples(mi::extractMiListBody(line, QStringLiteral("threads=[")));
    QVector<ThreadEntry> threads;
    threads.reserve(tuples.size());
    for (int idx = 0; idx < tuples.size(); ++idx) {
      const QString& t = tuples.at(idx);
      const int framePos = t.indexOf(QStringLiteral("frame={"));
      const QString headerPart = (framePos >= 0) ? t.left(framePos) : t;
      const QString framePart = (framePos >= 0) ? t.mid(framePos) : QString();
      ThreadEntry entry;
      const auto idm = idRe.match(headerPart);
      entry.threadId = idm.hasMatch() ? idm.captured(1).toInt() : (idx + 1);
      const auto nm = nameRe.match(headerPart), tm = targetIdRe.match(headerPart);
      const QString rawName = (nm.hasMatch() && !nm.captured(1).isEmpty()) ? detail::unescapeMiValue(nm.captured(1)) : QString();
      const QString targetId = (tm.hasMatch() && !tm.captured(1).isEmpty()) ? detail::unescapeMiValue(tm.captured(1)) : QString();
      entry.targetId = targetId;
      entry.osTid = parseOsTidFromTargetId(targetId);
      if (entry.osTid <= 0 && !rawName.isEmpty()) entry.osTid = parseOsTidFromTargetId(rawName);
      const QString frameArch = archRe.match(framePart).hasMatch() ? archRe.match(framePart).captured(1) : QString();
      const bool isGpuWave = targetId.startsWith(QStringLiteral("AMDGPU ")) || targetId.startsWith(QStringLiteral("CUDA ")) ||
                             frameArch.startsWith(QStringLiteral("amdgcn"));
      if (isGpuWave && !targetId.isEmpty()) {
        entry.name = (!rawName.isEmpty() && !targetId.contains(rawName)) ? QStringLiteral("%1 [%2]").arg(targetId, rawName) : targetId;
      } else {
        entry.name = !rawName.isEmpty() ? rawName : (!targetId.isEmpty() ? targetId : QStringLiteral("main"));
      }
      const auto sm = stateRe.match(t);
      entry.state = sm.hasMatch() ? sm.captured(1) : QStringLiteral("stopped");
      const auto fnm = funcRe.match(framePart), fim = fileRe.match(framePart), lnm = lineRe.match(framePart);
      if (fnm.hasMatch()) {
        entry.topFrameSummary = detail::unescapeMiValue(fnm.captured(1));
        if (fim.hasMatch() && lnm.hasMatch()) {
          entry.topFrameSummary += QStringLiteral(" @ %1:%2").arg(QFileInfo(detail::unescapeMiValue(fim.captured(1))).fileName(), lnm.captured(1));
        }
      }
      entry.isCurrent = (entry.threadId == currentThreadId);
      if (entry.isCurrent && !frameArch.isEmpty()) m_rankArch[rankId] = frameArch;
      threads.append(entry);
    }
    m_rankThreads[rankId] = threads;
    emit threadsUpdated(rankId, threads);
    return true;
  }

  // 3. Route tokenized varobj child expansion (`>= 4000`) for lazy `{...}` struct inspection.
  static const QRegularExpression varTokRe(QStringLiteral("^(\\d+)\\^(done|error)(.*)$"));
  if (const auto tm = varTokRe.match(line); tm.hasMatch()) {
    const uint64_t sessionGen = m_sessionGeneration;
    const auto isRankStopped = [&]() {
      return isRankValidForGen(rankId, sessionGen) && m_processes[rankId]->state.isStopped();
    };
    const int tok = tm.captured(1).toInt();
    const bool isErr = (tm.captured(2) == QLatin1String("error"));
    if (m_tokenToVarCreateQuery.contains(tok)) {
      const int qId = m_tokenToVarCreateQuery.take(tok);
      if (!m_varChildQueries.contains(qId)) return true;
      static const QRegularExpression nameRe(QStringLiteral("\\bname=\"((?:\\\\.|[^\"])*)\"")), numRe(QStringLiteral("\\bnumchild=\"(\\d+)\""));
      const auto nm = nameRe.match(line);
      if (isErr || !nm.hasMatch()) {
        const auto q = m_varChildQueries.take(qId);
        emit variableChildrenUpdated(rankId, q.parentExpression, {});
        return true;
      }
      const QString rootVarObj = detail::unescapeMiValue(nm.captured(1));
      if (!isRankStopped()) {
        const auto doneQ = m_varChildQueries.take(qId);
        if (!rootVarObj.isEmpty() && isRankValidForGen(rankId, sessionGen)) {
          m_processes[rankId]->deferredVarDeletes.append(QStringLiteral("-var-delete \"%1\"\n").arg(rootVarObj));
        }
        emit variableChildrenUpdated(rankId, doneQ.parentExpression, {});
        return true;
      }
      auto& q = m_varChildQueries[qId];
      q.rootVarObj = rootVarObj;
      const int nCh = numRe.match(line).hasMatch() ? numRe.match(line).captured(1).toInt() : 1;
      if (nCh <= 0) {
        const auto doneQ = m_varChildQueries.take(qId);
        writeCmd(rankId, QStringLiteral("-var-delete \"%1\"\n").arg(doneQ.rootVarObj));
        emit variableChildrenUpdated(rankId, doneQ.parentExpression, {});
        return true;
      }
      const int listTok = m_nextVarQueryToken++;
      m_tokenToVarListQuery[listTok] = qId;
      q.inFlightLists = 1;
      writeCmd(rankId, QStringLiteral("%1-var-list-children --all-values \"%2\"\n").arg(listTok).arg(q.rootVarObj));
      return true;
    }
    if (m_tokenToVarListQuery.contains(tok)) {
      const int qId = m_tokenToVarListQuery.take(tok);
      if (!m_varChildQueries.contains(qId)) return true;
      if (!isRankStopped()) {
        const auto doneQ = m_varChildQueries.take(qId);
        for (auto it = m_tokenToVarListQuery.begin(); it != m_tokenToVarListQuery.end();) {
          it = (it.value() == qId) ? m_tokenToVarListQuery.erase(it) : std::next(it);
        }
        if (!doneQ.rootVarObj.isEmpty() && isRankValidForGen(rankId, sessionGen)) {
          m_processes[rankId]->deferredVarDeletes.append(QStringLiteral("-var-delete \"%1\"\n").arg(doneQ.rootVarObj));
        }
        emit variableChildrenUpdated(rankId, doneQ.parentExpression, {});
        return true;
      }
      if (auto qIt = m_varChildQueries.find(qId); qIt != m_varChildQueries.end()) {
        qIt->inFlightLists = (std::max)(0, qIt->inFlightLists - 1);
      } else {
        return true;
      }
      QStringList subObjsToList;
      QVariantList newlyResolved;
      if (!isErr && line.contains(QLatin1String("children=["))) {
        const QVector<QString> tuples = mi::extractTopLevelMiTuples(mi::extractMiListBody(line, QStringLiteral("children=[")));
        static const QRegularExpression nameRe(QStringLiteral("\\bname=\"((?:\\\\.|[^\"])*)\"")), expRe(QStringLiteral("\\bexp=\"((?:\\\\.|[^\"])*)\"")),
            numRe(QStringLiteral("\\bnumchild=\"(\\d+)\"")), valRe(QStringLiteral("\\bvalue=\"((?:\\\\.|[^\"])*)\"")),
            typeRe(QStringLiteral("\\btype=\"((?:\\\\.|[^\"])*)\""));
        for (const QString& t : tuples) {
          const QString childObj = nameRe.match(t).hasMatch() ? detail::unescapeMiValue(nameRe.match(t).captured(1)) : QString();
          const QString exp = expRe.match(t).hasMatch() ? detail::unescapeMiValue(expRe.match(t).captured(1)) : QString();
          const int numCh = numRe.match(t).hasMatch() ? numRe.match(t).captured(1).toInt() : 0;
          QString val = valRe.match(t).hasMatch() ? detail::unescapeMiValue(valRe.match(t).captured(1)) : QString();
          const QString typeStr = typeRe.match(t).hasMatch() ? detail::unescapeMiValue(typeRe.match(t).captured(1)) : QString();
          const bool isAccess = (exp == QLatin1String("public") || exp == QLatin1String("private") || exp == QLatin1String("protected"));
          const bool isBase = (!typeStr.isEmpty() && exp == typeStr && numCh > 0);
          if (isAccess || isBase) {
            if (!childObj.isEmpty() && numCh > 0) subObjsToList.append(childObj);
          } else if (!exp.isEmpty()) {
            if (val.isEmpty() && numCh > 0) val = QStringLiteral("{...}");
            const bool hasCh = (numCh > 0) || val.trimmed() == QLatin1String("{...}") || val.trimmed().startsWith(QLatin1Char('{'));
            newlyResolved.append(QVariantMap{{QStringLiteral("name"), exp}, {QStringLiteral("value"), val},
                                             {QStringLiteral("type"), typeStr}, {QStringLiteral("hasChildren"), hasCh},
                                             {QStringLiteral("variablesReference"), 0}});
          }
        }
      }
      if (!newlyResolved.isEmpty()) {
        if (auto qIt = m_varChildQueries.find(qId); qIt != m_varChildQueries.end()) {
          qIt->resolved.append(newlyResolved);
        } else {
          return true;
        }
      }
      for (const QString& childObj : subObjsToList) {
        if (!isRankStopped()) break;
        auto qIt = m_varChildQueries.find(qId);
        if (qIt == m_varChildQueries.end()) return true;
        const int subTok = m_nextVarQueryToken++;
        m_tokenToVarListQuery[subTok] = qId;
        qIt->inFlightLists++;
        writeCmd(rankId, QStringLiteral("%1-var-list-children --all-values \"%2\"\n").arg(subTok).arg(childObj));
        if (!isRankValidForGen(rankId, sessionGen) || !m_varChildQueries.contains(qId)) return true;
      }
      const auto doneIt = m_varChildQueries.find(qId);
      if (doneIt == m_varChildQueries.end()) return true;
      if (doneIt->inFlightLists <= 0) {
        auto doneQ = m_varChildQueries.take(qId);
        if (!doneQ.rootVarObj.isEmpty()) {
          if (isRankStopped()) {
            writeCmd(rankId, QStringLiteral("-var-delete \"%1\"\n").arg(doneQ.rootVarObj));
          } else if (isRankValidForGen(rankId, sessionGen)) {
            m_processes[rankId]->deferredVarDeletes.append(QStringLiteral("-var-delete \"%1\"\n").arg(doneQ.rootVarObj));
          }
        }
        QVariantList deduped;
        QSet<QString> seenNames;
        for (const QVariant& entry : doneQ.resolved) {
          const QString n = entry.toMap().value(QStringLiteral("name")).toString();
          if (!n.isEmpty() && !seenNames.contains(n)) { seenNames.insert(n); deduped.append(entry); }
        }
        emit variableChildrenUpdated(rankId, doneQ.parentExpression, deduped);
      }
      return true;
    }
  }
  return false;
}

/** @brief Creates a temporary GDB varobj for @p parentExpression and lists unwrapped child fields on @p rank. */
void GdbRankCoordinator::requestVariableChildren(int rank, const QString& parentExpression) {
  const QString expr = parentExpression.trimmed();
  if (rank < 0 || rank >= static_cast<int>(m_processes.size()) || !m_processes[rank] ||
      !m_processes[rank]->state.isStopped() ||
      expr.isEmpty() || !detail::validateSafeDebuggerInput(expr)) {
    emit variableChildrenUpdated(rank, parentExpression, {});
    return;
  }
  const int qId = m_nextVarQueryId++;
  const int tok = m_nextVarQueryToken++;
  m_varChildQueries[qId] = PendingVarChildQuery{expr, QString(), {}, rank, 0};
  m_tokenToVarCreateQuery[tok] = qId;
  writeCmd(rank, QStringLiteral("%1-var-create - * %2\n").arg(tok).arg(detail::escapeGdbMiString(expr)));
}

/** @brief Switches @p rank to @p threadId and @p frameLevel, refreshing locals, registers, disassembly, and source line. */
void GdbRankCoordinator::selectStackFrame(int rank, int threadId, int frameLevel) {
  const uint64_t sessionGen = m_sessionGeneration;
  if (!isRankValidForGen(rank, sessionGen) || !m_processes[rank]->state.isStopped()) return;
  const int clampedFrame = (std::max)(0, frameLevel);
  const int prevThread = m_activeThreadIds.value(rank, 1);
  const bool threadChanged = (threadId > 0 && threadId != prevThread);

  if (threadId > 0) {
    m_activeThreadIds[rank] = threadId;
    writeCmd(rank, QStringLiteral("-thread-select %1\n").arg(threadId));
    if (!isRankValidForGen(rank, sessionGen)) return;
    if (m_rankThreads.contains(rank)) {
      auto& list = m_rankThreads[rank];
      for (auto& th : list) th.isCurrent = (th.threadId == threadId);
      emit threadsUpdated(rank, list);
      if (!isRankValidForGen(rank, sessionGen)) return;
    }
  }
  writeCmd(rank, QStringLiteral("-stack-select-frame %1\n").arg(clampedFrame));
  if (!isRankValidForGen(rank, sessionGen)) return;
  m_rankLanguage.remove(rank);
  writeCmd(rank, QStringLiteral("201-stack-list-variables --simple-values\n"));
  if (!isRankValidForGen(rank, sessionGen)) return;
  writeCmd(rank, QStringLiteral("-data-list-register-values r\n"));
  if (!isRankValidForGen(rank, sessionGen)) return;

  if (threadChanged) {
    m_pendingFrameSelect[rank] = clampedFrame;
    writeCmd(rank, QStringLiteral("202-stack-list-frames 0 63\n"));
    return;
  }
  const auto framesCopy = m_rankFrames.value(rank);
  for (const auto& frame : framesCopy) {
    if (frame.level == clampedFrame && isRankValidForGen(rank, sessionGen)) {
      m_processes[rank]->state.currentFunction = frame.function;
      if (!frame.file.isEmpty() && frame.line > 0) {
        m_processes[rank]->state.currentFile = frame.file;
        m_processes[rank]->state.currentLine = frame.line;
      }
      if (const SourceLanguage fileLang = detectSourceLanguageFromFile(frame.file);
          fileLang != SourceLanguage::Unknown) {
        updateRankLanguage(rank, fileLang);
        if (!isRankValidForGen(rank, sessionGen)) return;
      }
      if (frame.address != 0ULL) {
        const QString hexAddr = QStringLiteral("0x%1").arg(frame.address, 0, 16);
        m_processes[rank]->state.registers[16] = hexAddr;
        writeCmd(rank, QStringLiteral("200-data-disassemble -s %1 -e \"%1 + 64\" -- 0\n").arg(hexAddr));
        if (!isRankValidForGen(rank, sessionGen)) return;
      }
      if (!frame.file.isEmpty() && frame.line > 0) {
        emit locationChanged(rank, frame.file, frame.line);
        if (!isRankValidForGen(rank, sessionGen)) return;
      }
      emit rankStateChanged(rank, m_processes[rank]->state);
      break;
    }
  }
  if (isRankValidForGen(rank, sessionGen)) {
    writeCmd(rank, QStringLiteral("215-gdb-show language\n"));
  }
}

void GdbRankCoordinator::failAllPendingCommandsForRank(int rankId, const QString& reason) {
  const QString err = reason.trimmed().isEmpty() ? QStringLiteral("GDB process terminated unexpectedly") : reason.trimmed();
  for (int tok : m_pendingPluginMemReads.take(rankId)) {
    emit pluginMemoryChunkReady(rankId, tok, QByteArray{}, err);
  }
  for (int tok : m_pendingPluginMemWrites.take(rankId)) {
    emit pluginMemoryWriteDone(rankId, tok, err);
  }
  cancelInFlightVarChildQueries(rankId);
  m_pendingCatchpointInstalls.remove(rankId);
  m_pendingConsoleCmdCount.remove(rankId);
  m_pendingFrameSelect.remove(rankId);
  m_pendingInfoHandle.remove(rankId);
  m_pendingCheckpointCreate.remove(rankId);
  m_pendingInfoCheckpoints.remove(rankId);
  m_consoleReplyBuffer.remove(rankId);
  m_infoHandleBuffer.remove(rankId);
  m_checkpointCreateBuffer.remove(rankId);
  m_infoCheckpointsBuffer.remove(rankId);
  m_pendingCompletePrefix.remove(rankId);
  m_completeBuffer.remove(rankId);
  for (auto& pb : m_pendingBreakpoints) pb.remainingRanks.remove(rankId);
  if (rankId >= 0 && rankId < static_cast<int>(m_processes.size()) && m_processes[rankId]) {
    auto& rp = m_processes[rankId];
    rp->pendingAfterStopCmds.clear();
    rp->autoContinueAfterPending = false;
    rp->pendingInterruptSignals = 0;
    rp->state.pendingBreakpoints = 0;
  }
}

void GdbRankCoordinator::onRankProcessCrashed(int rankId, const QString& reason) {
  if (m_shuttingDown || rankId < 0 || rankId >= static_cast<int>(m_processes.size()) || !m_processes[rankId]) return;
  const uint64_t sessionGen = m_sessionGeneration;
  auto& rp = m_processes[rankId];
  if (rp->crashed) return;
  rp->crashed = true;

  if (rp->fifoNotifier) {
    rp->fifoNotifier->setEnabled(false);
    rp->fifoNotifier->disconnect();
    rp->fifoNotifier->deleteLater();
    rp->fifoNotifier = nullptr;
  }
  if (rp->fifoInFd >= 0) { ::close(rp->fifoInFd); rp->fifoInFd = -1; }
  if (rp->fifoOutFd >= 0) { ::close(rp->fifoOutFd); rp->fifoOutFd = -1; }

  const QString msg = reason.trimmed().isEmpty() ? QStringLiteral("GDB process terminated unexpectedly") : reason.trimmed();
  rp->inferiorPid = 0;
  m_rankPids.remove(rankId);
  rp->state.setExecutionState(RankExecutionState::Exited);
  rp->state.currentFunction = QStringLiteral("CRASHED");
  rp->state.lastFiredTimestamp = QStringLiteral("crashed");
  const RankState finalState = rp->state;

  failAllPendingCommandsForRank(rankId, msg);
  if (!isRankValidForGen(rankId, sessionGen)) return;

  bool anyActive = false;
  for (int i = 0; i < static_cast<int>(m_processes.size()); ++i) {
    if (isRankActiveForCoordination(i)) { anyActive = true; break; }
  }
  if (!anyActive) {
    (void)core::HpcIpcCleaner::cleanHpcFabricRemnants();
  }

  emit debuggerConsoleOutput(rankId, QStringLiteral("[Rank %1] %2").arg(rankId).arg(msg), true);
  if (!isRankValidForGen(rankId, sessionGen)) return;
  emit rankProcessCrashed(rankId, msg);
  if (!isRankValidForGen(rankId, sessionGen)) return;
  emit rankStateChanged(rankId, finalState);
}

void GdbRankCoordinator::pollFifoWorkerHealth() {
  if (m_shuttingDown || m_processes.empty() || m_fifoTempDir.isEmpty()) {
    if (m_workerWatchdog) m_workerWatchdog->stop();
    return;
  }
  bool anyFifoActive = false;
  for (int i = 0; i < static_cast<int>(m_processes.size()); ++i) {
    if (!isRankActiveForCoordination(i)) continue;
    auto& rp = m_processes[i];
    if (rp->process || rp->fifoOutFd < 0) continue;
    anyFifoActive = true;
    if (rp->workerPid <= 0) {
      QFile pf(QStringLiteral("%1/r%2.pid").arg(m_fifoTempDir).arg(i));
      if (pf.open(QIODevice::ReadOnly)) {
        bool ok = false;
        const qint64 pid = QString::fromUtf8(pf.readAll()).trimmed().toLongLong(&ok);
        if (ok && pid > 0) rp->workerPid = static_cast<pid_t>(pid);
      }
    }
    if (rp->workerPid <= 0) continue;
    bool dead = (::kill(rp->workerPid, 0) == -1 && errno == ESRCH);
    if (!dead) {
      QFile statFile(QStringLiteral("/proc/%1/stat").arg(static_cast<qint64>(rp->workerPid)));
      if (!statFile.open(QIODevice::ReadOnly)) {
        dead = true;
      } else {
        const QByteArray raw = statFile.readAll();
        const qsizetype rparen = raw.lastIndexOf(')');
        if (rparen > 0 && rparen + 2 < raw.size()) {
          const char st = raw[rparen + 2];
          if (st == 'Z' || st == 'X' || st == 'x') dead = true;
        }
      }
    }
    if (dead) {
      onRankProcessCrashed(
          i, QStringLiteral("GDB worker process (PID %1) terminated unexpectedly").arg(static_cast<qint64>(rp->workerPid)));
    }
  }
  if (!anyFifoActive && m_workerWatchdog) m_workerWatchdog->stop();
}

void GdbRankCoordinator::scheduleSiblingFinalizeProbe(int stoppedRankId) {
  if (m_shuttingDown || m_processes.size() <= 1) return;
  m_pendingSiblingProbeRank = stoppedRankId;
  if (!m_siblingFinalizeProbeTimer) {
    m_siblingFinalizeProbeTimer = new QTimer(this);
    m_siblingFinalizeProbeTimer->setSingleShot(true);
    connect(m_siblingFinalizeProbeTimer, &QTimer::timeout, this, [this]() {
      if (!m_shuttingDown && m_pendingSiblingProbeRank >= 0) {
        probeRunningSiblingRanks(m_pendingSiblingProbeRank);
      }
    });
  }
  m_siblingFinalizeProbeTimer->start(50);
}

void GdbRankCoordinator::probeRunningSiblingRanks(int stoppedRankId) {
  if (m_shuttingDown || m_processes.size() <= 1) return;
  for (int i = 0; i < static_cast<int>(m_processes.size()); ++i) {
    if (i == stoppedRankId || !isRankActiveForCoordination(i)) continue;
    auto& rp = m_processes[i];
    if (!rp->state.isRunning()) continue;
    if (isMockRank(i)) {
      writeCmd(i, QStringLiteral("202-stack-list-frames 0 47\n"));
      continue;
    }
    if (rp->pendingInterruptSignals > 0 || rp->probingSiblingFinalize) continue;
    rp->probingSiblingFinalize = true;
    ++rp->pendingInterruptSignals;
    rp->pendingAfterStopCmds.append(QStringLiteral("202-stack-list-frames 0 47\n"));
    if (rp->inferiorPid > 0 && !rp->isRemoteAttach) {
      ::kill(rp->inferiorPid, SIGINT);
    } else {
      writeCmd(i, QStringLiteral("-exec-interrupt\n"));
    }
  }
}

}  // namespace gridlock
