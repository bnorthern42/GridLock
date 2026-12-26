/**
 * @file GdbRankMiRecords.cpp
 * @brief Out-of-line GDB/MI breakpoint and checkpoint record handlers for `GdbRankCoordinator`.
 */

#include "GdbRankCoordinator.hpp"
#include "GdbMiParser.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

namespace gridlock {

namespace detail {

bool hasDirectoryComponent(const QString& path) {
  return path.contains(QLatin1Char('/')) || path.contains(QLatin1Char('\\'));
}

QString normalizeBreakpointPathKey(const QString& path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) return {};
  return QDir::cleanPath(trimmed);
}

bool pathsMatchBreakpointFile(const QString& aRaw, const QString& bRaw) {
  const QString a = normalizeBreakpointPathKey(aRaw);
  const QString b = normalizeBreakpointPathKey(bRaw);
  if (a.isEmpty() || b.isEmpty()) return false;
  if (a == b) return true;
  const bool aHasDir = hasDirectoryComponent(a);
  const bool bHasDir = hasDirectoryComponent(b);
  if (aHasDir && bHasDir) {
    const QFileInfo fa(a);
    const QFileInfo fb(b);
    if (fa.isAbsolute() && fb.isAbsolute()) {
      return fa.absoluteFilePath() == fb.absoluteFilePath();
    }
    // Allow matching a relative path against an absolute path only on a clean directory boundary.
    const QString& absSide = fa.isAbsolute() ? a : (fb.isAbsolute() ? b : QString());
    const QString& relSide = fa.isAbsolute() ? b : (fb.isAbsolute() ? a : QString());
    if (!absSide.isEmpty() && !relSide.isEmpty()) {
      QString cleanRel = relSide;
      while (cleanRel.startsWith(QStringLiteral("./"))) cleanRel = cleanRel.mid(2);
      if (absSide.endsWith(QLatin1Char('/') + cleanRel)) return true;
    }
    return false;
  }
  // Fall back to basename only when at least one side lacks a directory component.
  return QFileInfo(a).fileName() == QFileInfo(b).fileName();
}

}  // namespace detail

bool GdbRankCoordinator::handleBreakpointMiRecord(int rankId, const QString& line) {
  const uint64_t sessionGen = m_sessionGeneration;
  if (!isRankValidForGen(rankId, sessionGen)) return false;
  RankProcess* rp = m_processes[rankId].get();
  if (line.startsWith("^done,bkpt={") || line.startsWith("=breakpoint-created,bkpt={") ||
      line.startsWith("=breakpoint-modified,bkpt={")) {
    static const QRegularExpression idRe("number=\"(\\d+)\""),
        fnRe("func=\"([^\"]+)\""),
        pendRe("(?:pending|original-location)=\"((?:\\\\.|[^\"])*)\"");
    if (const auto idM = idRe.match(line); idM.hasMatch()) {
      const int bkptId = idM.captured(1).toInt();
      const bool isCatchpoint = line.contains(QStringLiteral("type=\"catchpoint\""));
      if (isCatchpoint && (line.startsWith("=breakpoint-created,bkpt={") || line.startsWith("^done,bkpt={"))) {
        if (m_pendingCatchpointInstalls.contains(rankId) && !m_pendingCatchpointInstalls[rankId].isEmpty()) {
          auto& queue = m_pendingCatchpointInstalls[rankId];
          if (line.startsWith("=breakpoint-created,bkpt={")) {
            for (auto& pending : queue) {
              if (!pending.resolvedFromCreated) {
                pending.resolvedFromCreated = true;
                if (pending.cancelled) {
                  if (bkptId > 0) queueOrWriteCmd(rankId, QStringLiteral("-break-delete %1\n").arg(bkptId));
                } else {
                  bindCatchpointGdbId(rankId, pending.handleId, bkptId);
                }
                break;
              }
            }
          } else {
            const PendingCatchpointInstall pending = queue.takeFirst();
            if (pending.cancelled) {
              if (bkptId > 0) queueOrWriteCmd(rankId, QStringLiteral("-break-delete %1\n").arg(bkptId));
            } else {
              bindCatchpointGdbId(rankId, pending.handleId, bkptId);
            }
          }
          return true;
        }
      }
      ResolvedBreakpointInfo resolved;
      (void)parseBreakpointMiRecord(line, &resolved);
      resolved.rank = rankId;
      const QString fPath = !resolved.resolvedFile.isEmpty() ? resolved.resolvedFile : resolved.requestedFile;
      const int bkptLn = (resolved.resolvedLine > 0) ? resolved.resolvedLine : resolved.requestedLine;
      const auto fnM = fnRe.match(line), pM = pendRe.match(line);
      QString pendingRaw = pM.hasMatch() ? pM.captured(1) : QString();
      if (!pendingRaw.isEmpty()) {
        pendingRaw.replace(QStringLiteral("\\\""), QStringLiteral("\""))
            .replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
        pendingRaw = pendingRaw.trimmed();
        if (pendingRaw.size() >= 2 &&
            ((pendingRaw.startsWith(QLatin1Char('"')) && pendingRaw.endsWith(QLatin1Char('"'))) ||
             (pendingRaw.startsWith(QLatin1Char('\'')) && pendingRaw.endsWith(QLatin1Char('\''))))) {
          pendingRaw = pendingRaw.mid(1, pendingRaw.size() - 2).trimmed();
        }
      }
      if (pendingRaw.isEmpty() && resolved.isAddressBreakpoint && resolved.resolvedAddress != 0ULL) {
        pendingRaw = QStringLiteral("*0x%1").arg(resolved.resolvedAddress, 0, 16);
      }
      const bool isModified = resolved.isModified;
      const bool isTemp = resolved.isTemporary;
      const bool isCreated = line.startsWith("=breakpoint-created");
      if (!fPath.isEmpty() && bkptLn > 0) rp->state.breakpoints[bkptId] = QString("%1:%2").arg(fPath).arg(bkptLn);
      else if (resolved.resolvedAddress != 0ULL) rp->state.breakpoints[bkptId] = QStringLiteral("*0x%1").arg(resolved.resolvedAddress, 0, 16);
      else if (fnM.hasMatch()) rp->state.breakpoints[bkptId] = fnM.captured(1);
      else if (!pendingRaw.isEmpty()) rp->state.breakpoints[bkptId] = pendingRaw;
      if (resolved.resolvedAddress != 0ULL) {
        m_rankBreakpointAddresses[rankId][bkptId] = resolved.resolvedAddress;
      }
      if (!resolved.requestedFile.isEmpty() && resolved.requestedLine > 0 &&
          resolved.resolvedLine > 0 && resolved.requestedLine != resolved.resolvedLine) {
        // Track slid line mapping keyed by normalized path so removing by original clicked line deletes this ID cleanly.
        const QString slidKey = QStringLiteral("%1:%2").arg(
            detail::normalizeBreakpointPathKey(resolved.requestedFile), QString::number(resolved.requestedLine));
        m_rankSlidBreakpointIds[rankId][slidKey].insert(bkptId);
        for (auto& pb : m_pendingBreakpoints) {
          if (pb.line == resolved.requestedLine &&
              detail::pathsMatchBreakpointFile(pb.file, resolved.requestedFile)) {
            pb.line = resolved.resolvedLine;
          }
        }
      }
      const QString fnName = fnM.hasMatch() ? fnM.captured(1).trimmed() : QString();
      const int parenIdx = fnName.indexOf(QLatin1Char('('));
      const QString fnBase = (parenIdx > 0) ? fnName.left(parenIdx).trimmed() : fnName;
      const QString symOrig = (!pendingRaw.isEmpty() && !resolved.isAddressBreakpoint && resolved.requestedLine <= 0)
                                  ? normalizeSymbolicName(pendingRaw)
                                  : QString();
      for (const auto& pb : m_pendingBreakpoints) {
        const QString sym = normalizeSymbolicName(pb.symbol);
        if (sym.isEmpty()) continue;
        if ((!symOrig.isEmpty() && symOrig == sym) ||
            (!fnName.isEmpty() && (fnName == sym || (!sym.contains(QLatin1Char('(')) && fnBase == sym)))) {
          m_symbolicBreakpointIds[rankId][sym].insert(bkptId);
        }
      }
      if (!symOrig.isEmpty()) {
        m_symbolicBreakpointIds[rankId][symOrig].insert(bkptId);
      }
      if (isTemp) {
        m_rankTemporaryBkptIds[rankId].insert(bkptId);
        for (auto& pb : m_pendingBreakpoints) {
          if (pb.temporary && bkptLn > 0 && pb.line == bkptLn &&
              detail::pathsMatchBreakpointFile(pb.file, fPath) &&
              (pb.rankFilter < 0 || pb.rankFilter == rankId)) {
            pb.remainingRanks.insert(rankId);
          }
        }
      }
      if (resolved.resolvedAddress != 0ULL || resolved.resolvedLine > 0) {
        emit breakpointResolved(resolved);
        if (!isRankValidForGen(rankId, sessionGen)) return true;
      }
      if (isModified) {
        if (!rp->state.isStopped()) emit rankStateChanged(rankId, rp->state);
        return true;
      }
      if (isCreated) {
        static constexpr qsizetype kMaxRegexCreatedBkpts = 2048;
        BreakpointSpec sp;
        sp.file = fPath;
        sp.line = bkptLn;
        sp.temporary = isTemp;
        sp.gdbId = bkptId;
        sp.enabled = !line.contains(QStringLiteral("enabled=\"n\""));
        if (const auto createdFnM = fnRe.match(line); createdFnM.hasMatch()) sp.regexPattern = createdFnM.captured(1);
        if (m_regexCreatedBreakpoints.size() >= kMaxRegexCreatedBkpts) m_regexCreatedBreakpoints.removeFirst();
        m_regexCreatedBreakpoints.append(sp);
      }
      emit breakpointRecordCreated(rankId, fPath, bkptLn, bkptId, isTemp);
      if (!isRankValidForGen(rankId, sessionGen)) return true;
      const bool alreadyDisabled = line.contains(QStringLiteral("enabled=\"n\""));
      const auto pendingCopy = m_pendingBreakpoints;
      for (const auto& bp : pendingCopy) {
        const QString bpSym = normalizeSymbolicName(bp.symbol);
        const bool matchLine =
            (bpSym.isEmpty() && bkptLn > 0 && bp.line == bkptLn && detail::pathsMatchBreakpointFile(bp.file, fPath));
        const bool matchSym = (!bpSym.isEmpty() && m_symbolicBreakpointIds.value(rankId).value(bpSym).contains(bkptId));
        if (!matchLine && !matchSym) continue;
        if (bp.ignoreCount > 0) writeCmd(rankId, QString("-break-after %1 %2\n").arg(bkptId).arg(bp.ignoreCount));
        if (!bp.enabled && !alreadyDisabled) writeCmd(rankId, QString("-break-disable %1\n").arg(bkptId));
        if (!bp.commands.isEmpty()) writeCmd(rankId, formatBreakCommandsMi(bkptId, bp.commands));
        if (!isRankValidForGen(rankId, sessionGen)) return true;
      }
      rp = m_processes[rankId].get();
      if (rp->state.isSyncFlushing()) {
        if (--rp->state.pendingBreakpoints <= 0) {
          writeCmd(rankId, "-exec-continue\n");
          if (isRankValidForGen(rankId, sessionGen)) m_processes[rankId]->state.currentState = RankExecutionState::Running;
        }
      } else if (!rp->state.isStopped()) {
        emit rankStateChanged(rankId, rp->state);
      }
    }
    return true;
  }
  if (line.startsWith("=breakpoint-deleted,id=")) {
    static const QRegularExpression delRe("id=\"(\\d+)\"");
    if (const auto dm = delRe.match(line); dm.hasMatch()) {
      const int delId = dm.captured(1).toInt();
      const bool wasTempOnRank = m_rankTemporaryBkptIds[rankId].remove(delId);
      m_rankBreakpointAddresses[rankId].remove(delId);
      if (m_rankSlidBreakpointIds.contains(rankId)) {
        auto& slidMap = m_rankSlidBreakpointIds[rankId];
        for (auto sIt = slidMap.begin(); sIt != slidMap.end();) {
          sIt.value().remove(delId);
          if (sIt.value().isEmpty()) sIt = slidMap.erase(sIt);
          else ++sIt;
        }
      }
      if (m_symbolicBreakpointIds.contains(rankId)) {
        auto& symMap = m_symbolicBreakpointIds[rankId];
        for (auto sIt = symMap.begin(); sIt != symMap.end();) {
          sIt.value().remove(delId);
          if (sIt.value().isEmpty()) sIt = symMap.erase(sIt);
          else ++sIt;
        }
      }
      const QString loc = rp->state.breakpoints.take(delId);
      if (!loc.isEmpty()) {
        const QString f = loc.section(QLatin1Char(':'), 0, -2);
        const int ln = loc.section(QLatin1Char(':'), -1).toInt();
        for (auto it = m_pendingBreakpoints.begin(); it != m_pendingBreakpoints.end(); ++it) {
          if (wasTempOnRank && it->temporary && (it->rankFilter < 0 || it->rankFilter == rankId) &&
              it->line == ln && detail::pathsMatchBreakpointFile(it->file, f)) {
            const QString hitFile = it->file;
            const int hitLine = it->line;
            it->remainingRanks.remove(rankId);
            if (it->remainingRanks.isEmpty()) {
              m_breakpointExtras.remove(QStringLiteral("%1:%2").arg(hitFile).arg(hitLine));
              m_pendingBreakpoints.erase(it);
            }
            emit temporaryBreakpointHit(rankId, hitFile, hitLine);
            break;
          }
        }
      }
    }
    return true;
  }
  return false;
}

bool GdbRankCoordinator::handleCheckpointMiRecord(int rankId, const QString& line) {
  auto unquoteConsole = [](const QString& raw) {
    QString p = raw.mid(1).trimmed();
    if (p.startsWith(QLatin1Char('"')) && p.endsWith(QLatin1Char('"')) && p.size() >= 2) p = p.mid(1, p.size() - 2);
    return mi::unescapeMiString(p);
  };
  auto upsertCheckpoint = [&](int r, const ProcessCheckpoint& entry) {
    auto& list = m_rankCheckpoints[r];
    for (auto& existing : list) {
      if (existing.id == entry.id) {
        existing.forkPid = entry.forkPid;
        if (!entry.location.isEmpty()) existing.location = entry.location;
        if (!entry.note.isEmpty()) existing.note = entry.note;
        if (existing.timestamp.isEmpty()) existing.timestamp = entry.timestamp;
        return;
      }
    }
    list.append(entry);
  };
  if (m_pendingCheckpointCreate.value(rankId, false) &&
      (line.startsWith(QLatin1Char('~')) || line.startsWith(QLatin1Char('&')))) {
    m_checkpointCreateBuffer[rankId] += unquoteConsole(line);
    return true;
  }
  if (m_pendingCheckpointCreate.value(rankId, false) &&
      (line.startsWith(QLatin1String("212^done")) || line.startsWith(QLatin1String("212^error")))) {
    m_pendingCheckpointCreate[rankId] = false;
    const QString buf = m_checkpointCreateBuffer.take(rankId);
    const QString note = m_pendingCheckpointNote.take(rankId);
    if (!line.contains(QLatin1String("^error"))) {
      static const QRegularExpression cpRe(QStringLiteral("checkpoint\\s+(\\d+)\\s*:\\s*fork returned pid\\s+(\\d+)"),
                                           QRegularExpression::CaseInsensitiveOption);
      if (const auto m = cpRe.match(buf); m.hasMatch()) {
        ProcessCheckpoint cp = {m.captured(1).toInt(), rankId, m.captured(2).toLongLong(), QString(),
                                QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), note};
        if (rankId >= 0 && rankId < static_cast<int>(m_processes.size()) && m_processes[rankId]) {
          const auto& st = m_processes[rankId]->state;
          const QString fn = st.currentFunction.isEmpty() ? QStringLiteral("main") : st.currentFunction;
          cp.location = (!st.currentFile.isEmpty() && st.currentLine > 0)
                            ? QStringLiteral("%1 (%2:%3)")
                                  .arg(fn, QFileInfo(st.currentFile).fileName(), QString::number(st.currentLine))
                            : fn;
        }
        upsertCheckpoint(rankId, cp);
        emit checkpointsReady(rankId, m_rankCheckpoints.value(rankId));
        requestCheckpoints(rankId);
      }
    }
    return true;
  }
  if (m_pendingInfoCheckpoints.value(rankId, false) &&
      (line.startsWith(QLatin1Char('~')) || line.startsWith(QLatin1Char('&')))) {
    m_infoCheckpointsBuffer[rankId] += unquoteConsole(line);
    return true;
  }
  if (line.startsWith(QLatin1String("213^done")) || line.startsWith(QLatin1String("213^error"))) {
    m_pendingInfoCheckpoints[rankId] = false;
    const QString buf = m_infoCheckpointsBuffer.take(rankId);
    if (line.startsWith(QLatin1String("213^done"))) {
      QHash<int, ProcessCheckpoint> prevById;
      for (const auto& existing : m_rankCheckpoints.value(rankId)) prevById.insert(existing.id, existing);
      static const QRegularExpression rowRe(
          QStringLiteral("^\\s*(?:[*-]\\s*)?(\\d+)\\s+(?:[yn]\\s+)?process\\s+(\\d+)\\s*(.*)$"),
          QRegularExpression::CaseInsensitiveOption);
      static const QRegularExpression activeRe(
          QStringLiteral("^\\s*(?:\\*|(?:[*-]\\s*)?\\d+\\s+y\\s+process\\b)"),
          QRegularExpression::CaseInsensitiveOption);
      QVector<ProcessCheckpoint> parsed;
      for (const QString& rawLn : buf.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        if (const auto m = rowRe.match(rawLn); m.hasMatch()) {
          const int cid = m.captured(1).toInt();
          const ProcessCheckpoint prev = prevById.value(cid);
          const bool isActive = activeRe.match(rawLn).hasMatch();
          QString loc = m.captured(3).trimmed();
          if (loc.startsWith(QStringLiteral("at "), Qt::CaseInsensitive)) loc = loc.mid(3).trimmed();
          parsed.append(ProcessCheckpoint{
              cid, rankId, m.captured(2).toLongLong(), loc,
              prev.timestamp.isEmpty() ? QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) : prev.timestamp,
              prev.note, isActive});
        }
      }
      m_rankCheckpoints[rankId] = parsed;
      emit checkpointsReady(rankId, m_rankCheckpoints.value(rankId));
    }
    return true;
  }
  return false;
}

}  // namespace gridlock
