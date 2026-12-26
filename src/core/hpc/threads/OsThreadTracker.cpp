/**
 * @file OsThreadTracker.cpp
 * @brief Implementation of OsThreadTracker trace ingestion, debugger merging, and library resolution.
 */

#include "OsThreadTracker.hpp"
#include "GridlockPthreadTrace.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>

namespace gridlock::core::hpc::threads {

namespace {

constexpr uint64_t kContentionWaitThresholdNs = 10000ULL;  // 10 microseconds.

void parseTopFrameSummary(const QString& summary, QString& funcOut, QString& fileOut, int& lineOut) {
  const QString trimmed = summary.trimmed();
  if (trimmed.isEmpty()) return;
  const int atIdx = trimmed.indexOf(QStringLiteral(" @ "));
  if (atIdx < 0) {
    funcOut = trimmed;
    return;
  }
  funcOut = trimmed.left(atIdx).trimmed();
  const QString loc = trimmed.mid(atIdx + 3).trimmed();
  const int colonIdx = loc.lastIndexOf(QLatin1Char(':'));
  if (colonIdx > 0) {
    bool ok = false;
    const int ln = loc.mid(colonIdx + 1).toInt(&ok);
    if (ok && ln > 0) {
      fileOut = loc.left(colonIdx);
      lineOut = ln;
      return;
    }
  }
  fileOut = loc;
}

}  // namespace

void OsThreadTracker::clear() {
  m_threads.clear();
  m_mutexes.clear();
  m_condvars.clear();
  m_pthreadToTid.clear();
  m_deadlockDetector.clear();
  m_latestTsNs = 0ULL;
}

OsThreadRecord& OsThreadTracker::ensureThread(int rank, int64_t osTid) {
  const ThreadKey key{rank, osTid};
  auto it = m_threads.find(key);
  if (it != m_threads.end()) return it.value();
  OsThreadRecord rec;
  rec.rank = rank;
  rec.osTid = osTid;
  return m_threads.insert(key, rec).value();
}

MutexContentionRecord& OsThreadTracker::ensureMutex(int rank, uint64_t addr) {
  const ObjKey key{rank, addr};
  auto it = m_mutexes.find(key);
  if (it != m_mutexes.end()) return it.value();
  MutexContentionRecord rec;
  rec.rank = rank;
  rec.mutexAddr = addr;
  return m_mutexes.insert(key, rec).value();
}

CondvarContentionRecord& OsThreadTracker::ensureCondvar(int rank, uint64_t addr) {
  const ObjKey key{rank, addr};
  auto it = m_condvars.find(key);
  if (it != m_condvars.end()) return it.value();
  CondvarContentionRecord rec;
  rec.rank = rank;
  rec.condvarAddr = addr;
  return m_condvars.insert(key, rec).value();
}

bool OsThreadTracker::ingestTraceLine(const QString& line) {
  const QString trimmed = line.trimmed();
  if (!trimmed.startsWith(QStringLiteral("E "))) return false;
  const QStringList toks = trimmed.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  if (toks.size() < 11) return false;

  bool okTs = false, okRank = false, okTid = false, okKind = false;
  bool okPt = false, okParent = false, okObj = false, okAux = false, okRet = false;
  const uint64_t tsNs = toks[1].toULongLong(&okTs);
  const int rank = toks[2].toInt(&okRank);
  const int64_t osTid = toks[3].toLongLong(&okTid);
  const int kind = toks[4].toInt(&okKind);
  const uint64_t ptId = toks[5].toULongLong(&okPt, 16);
  const int64_t parentTid = toks[6].toLongLong(&okParent);
  const uint64_t objAddr = toks[7].toULongLong(&okObj, 16);
  const uint64_t auxVal = toks[8].toULongLong(&okAux);
  const int retCode = toks[9].toInt(&okRet);
  const QString rawName = toks[10];
  if (!okTs || !okRank || !okTid || !okKind || !okPt || !okParent || !okObj || !okAux || !okRet) {
    return false;
  }
  if (tsNs > m_latestTsNs) m_latestTsNs = tsNs;

  if (kind == GRIDLOCK_PT_THREAD_CREATE) {
    if (retCode == 0 && ptId != 0ULL) {
      // Child OS TID is not known until THREAD_START; track parent if needed.
      OsThreadRecord& parent = ensureThread(rank, osTid);
      if (parent.name.isEmpty() && rawName != QLatin1String("-")) parent.name = rawName;
    }
    return true;
  }

  if (kind == GRIDLOCK_PT_THREAD_JOIN || kind == GRIDLOCK_PT_THREAD_DETACH) {
    if (retCode == 0 && ptId != 0ULL) {
      const int64_t targetTid = m_pthreadToTid.value(ObjKey{rank, ptId}, 0);
      if (targetTid > 0) {
        OsThreadRecord& target = ensureThread(rank, targetTid);
        if (kind == GRIDLOCK_PT_THREAD_JOIN) {
          target.state = OsThreadState::Joined;
          if (target.exitedTsNs == 0ULL) target.exitedTsNs = tsNs;
        } else if (target.state != OsThreadState::Exited && target.state != OsThreadState::Joined) {
          target.state = OsThreadState::Detached;
        }
      }
    }
    return true;
  }

  OsThreadRecord& th = ensureThread(rank, osTid);
  if (ptId != 0ULL) {
    th.pthreadId = ptId;
    m_pthreadToTid.insert(ObjKey{rank, ptId}, osTid);
  }
  if (rawName != QLatin1String("-")) {
    th.name = rawName;
  }

  switch (kind) {
    case GRIDLOCK_PT_THREAD_START:
      th.parentTid = parentTid;
      th.createdTsNs = tsNs;
      th.state = OsThreadState::Running;
      break;
    case GRIDLOCK_PT_THREAD_EXIT:
      th.state = OsThreadState::Exited;
      th.exitedTsNs = tsNs;
      th.waitingOnMutex = 0ULL;
      th.waitingOnCondvar = 0ULL;
      break;
    case GRIDLOCK_PT_MUTEX_LOCK_ENTER: {
      if (objAddr == 0ULL) break;
      MutexContentionRecord& m = ensureMutex(rank, objAddr);
      th.state = OsThreadState::BlockedOnMutex;
      th.waitingOnMutex = objAddr;
      th.waitStartNs = tsNs;
      if (!m.waiters.contains(osTid)) m.waiters.append(osTid);
      if (m.ownerTid > 0 && m.ownerTid != osTid) {
        m.contentionCount += 1ULL;
      }
      break;
    }
    case GRIDLOCK_PT_MUTEX_LOCK_ACQ: {
      if (objAddr == 0ULL) break;
      MutexContentionRecord& m = ensureMutex(rank, objAddr);
      m.waiters.removeAll(osTid);
      th.waitingOnMutex = 0ULL;
      th.waitStartNs = 0ULL;
      th.state = OsThreadState::Running;
      if (retCode == 0) {
        m_deadlockDetector.recordLockAcquisition(rank, osTid, th.heldMutexes, objAddr);
        m.ownerTid = osTid;
        m.lockCount += 1ULL;
        if (auxVal > 0ULL) {
          m.totalWaitNs += auxVal;
          m.maxWaitNs = (std::max)(m.maxWaitNs, auxVal);
          if (auxVal >= kContentionWaitThresholdNs && m.contentionCount == 0ULL) {
            m.contentionCount += 1ULL;
          }
        }
        if (!th.heldMutexes.contains(objAddr)) th.heldMutexes.append(objAddr);
      }
      break;
    }
    case GRIDLOCK_PT_MUTEX_TRYLOCK: {
      if (objAddr == 0ULL) break;
      MutexContentionRecord& m = ensureMutex(rank, objAddr);
      if (retCode == 0) {
        m_deadlockDetector.recordLockAcquisition(rank, osTid, th.heldMutexes, objAddr);
        m.ownerTid = osTid;
        m.lockCount += 1ULL;
        if (!th.heldMutexes.contains(objAddr)) th.heldMutexes.append(objAddr);
      } else {
        m.contentionCount += 1ULL;
      }
      break;
    }
    case GRIDLOCK_PT_MUTEX_UNLOCK: {
      if (objAddr == 0ULL) break;
      MutexContentionRecord& m = ensureMutex(rank, objAddr);
      if (retCode == 0) {
        if (m.ownerTid == osTid) m.ownerTid = 0;
        th.heldMutexes.removeAll(objAddr);
      }
      break;
    }
    case GRIDLOCK_PT_COND_WAIT_ENTER: {
      if (objAddr == 0ULL) break;
      CondvarContentionRecord& cv = ensureCondvar(rank, objAddr);
      cv.waitCount += 1ULL;
      if (auxVal != 0ULL) {
        cv.associatedMutex = auxVal;
        MutexContentionRecord& m = ensureMutex(rank, auxVal);
        if (m.ownerTid == osTid) m.ownerTid = 0;
        th.heldMutexes.removeAll(auxVal);
      }
      if (!cv.activeWaiters.contains(osTid)) cv.activeWaiters.append(osTid);
      th.state = OsThreadState::WaitingOnCondvar;
      th.waitingOnCondvar = objAddr;
      th.waitStartNs = tsNs;
      break;
    }
    case GRIDLOCK_PT_COND_WAIT_EXIT: {
      if (objAddr == 0ULL) break;
      CondvarContentionRecord& cv = ensureCondvar(rank, objAddr);
      cv.activeWaiters.removeAll(osTid);
      cv.totalWaitNs += auxVal;
      cv.maxWaitNs = (std::max)(cv.maxWaitNs, auxVal);
      if (cv.associatedMutex != 0ULL) {
        MutexContentionRecord& m = ensureMutex(rank, cv.associatedMutex);
        m.ownerTid = osTid;
        if (!th.heldMutexes.contains(cv.associatedMutex)) th.heldMutexes.append(cv.associatedMutex);
      }
      th.waitingOnCondvar = 0ULL;
      th.waitStartNs = 0ULL;
      th.state = OsThreadState::Running;
      break;
    }
    case GRIDLOCK_PT_COND_SIGNAL: {
      if (objAddr == 0ULL) break;
      ensureCondvar(rank, objAddr).signalCount += 1ULL;
      break;
    }
    case GRIDLOCK_PT_COND_BROADCAST: {
      if (objAddr == 0ULL) break;
      ensureCondvar(rank, objAddr).broadcastCount += 1ULL;
      break;
    }
    default:
      return false;
  }
  return true;
}

int OsThreadTracker::pollTraceFile(const QString& traceFilePath, qint64* offsetInOut) {
  if (traceFilePath.trimmed().isEmpty()) return 0;
  QFile f(traceFilePath);
  if (!f.exists() || !f.open(QIODevice::ReadOnly)) return 0;
  qint64 off = offsetInOut ? (std::max<qint64>)(0, *offsetInOut) : 0;
  if (off > f.size()) off = 0;  // Trace file truncated/recreated for a new run.
  if (!f.seek(off)) return 0;

  int ingested = 0;
  while (!f.atEnd()) {
    const qint64 lineStart = f.pos();
    const QByteArray raw = f.readLine();
    if (!raw.endsWith('\n')) {
      // Partial line still being written; rewind and read on next poll.
      off = lineStart;
      break;
    }
    off = f.pos();
    if (ingestTraceLine(QString::fromUtf8(raw))) {
      ++ingested;
    }
  }
  if (offsetInOut) *offsetInOut = off;
  return ingested;
}

void OsThreadTracker::ingestDebuggerThreads(int rank, const QVector<ThreadEntry>& threads) {
  static const QRegularExpression kPtHexRe(QStringLiteral(R"(\bThread\s+0x([0-9a-fA-F]+)\b)"),
                                           QRegularExpression::CaseInsensitiveOption);

  for (const auto& entry : threads) {
    uint64_t pt = 0ULL;
    auto extractPthreadHex = [&](const QString& text) {
      if (pt != 0ULL || text.isEmpty()) return;
      if (const auto pm = kPtHexRe.match(text); pm.hasMatch()) {
        bool ok = false;
        const uint64_t parsed = pm.captured(1).toULongLong(&ok, 16);
        if (ok && parsed != 0ULL) pt = parsed;
      }
    };
    extractPthreadHex(entry.targetId);
    extractPthreadHex(entry.name);

    int64_t tid = resolveThreadEntryOsTid(entry);
    if (tid <= 0 && pt != 0ULL) {
      const auto it = m_pthreadToTid.constFind(ObjKey{rank, pt});
      if (it != m_pthreadToTid.constEnd() && it.value() > 0) tid = it.value();
    }
    if (tid <= 0) tid = entry.threadId;

    OsThreadRecord& rec = ensureThread(rank, tid);
    rec.debuggerThreadId = entry.threadId;
    if (pt != 0ULL) {
      rec.pthreadId = pt;
      m_pthreadToTid.insert(ObjKey{rank, pt}, tid);
    }
    if (rec.name.isEmpty() && !entry.name.trimmed().isEmpty()) {
      rec.name = entry.name.trimmed();
    }
    parseTopFrameSummary(entry.topFrameSummary, rec.frameFunction, rec.frameFile, rec.frameLine);
    // Preserve active lock/condvar blocking states from LD_PRELOAD; otherwise mirror debugger state.
    if (rec.state != OsThreadState::BlockedOnMutex &&
        rec.state != OsThreadState::WaitingOnCondvar &&
        rec.state != OsThreadState::Exited &&
        rec.state != OsThreadState::Joined) {
      rec.state = OsThreadState::Running;
    }
  }
}

QVector<OsThreadRecord> OsThreadTracker::threads() const {
  QVector<OsThreadRecord> out = m_threads.values().toVector();
  std::sort(out.begin(), out.end(), [](const OsThreadRecord& a, const OsThreadRecord& b) {
    if (a.rank != b.rank) return a.rank < b.rank;
    return a.osTid < b.osTid;
  });
  return out;
}

QVector<MutexContentionRecord> OsThreadTracker::mutexes() const {
  QVector<MutexContentionRecord> out = m_mutexes.values().toVector();
  std::sort(out.begin(), out.end(), [](const MutexContentionRecord& a, const MutexContentionRecord& b) {
    if (a.contentionCount != b.contentionCount) return a.contentionCount > b.contentionCount;
    if (a.totalWaitNs != b.totalWaitNs) return a.totalWaitNs > b.totalWaitNs;
    return a.mutexAddr < b.mutexAddr;
  });
  return out;
}

QVector<CondvarContentionRecord> OsThreadTracker::condvars() const {
  QVector<CondvarContentionRecord> out = m_condvars.values().toVector();
  std::sort(out.begin(), out.end(), [](const CondvarContentionRecord& a, const CondvarContentionRecord& b) {
    if (a.totalWaitNs != b.totalWaitNs) return a.totalWaitNs > b.totalWaitNs;
    return a.condvarAddr < b.condvarAddr;
  });
  return out;
}

QVector<DeadlockCycle> OsThreadTracker::detectDeadlockCycles() const {
  return DeadlockDetector::detectCycles(threads(), mutexes(), m_latestTsNs);
}

QString OsThreadTracker::resolvePthreadLibraryPath() {
  if (const QString envPath = qEnvironmentVariable("GRIDLOCK_PTHREAD_SO").trimmed();
      !envPath.isEmpty() && QFileInfo::exists(envPath)) {
    return envPath;
  }
  QStringList candidates;
#ifdef GRIDLOCK_PTHREAD_BUILD_SO
  candidates << QStringLiteral(GRIDLOCK_PTHREAD_BUILD_SO);
#endif
  if (QCoreApplication::instance()) {
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << QDir(appDir).filePath(QStringLiteral("libgridlock_pthread.so"))
               << QDir(appDir).filePath(QStringLiteral("../lib/gridlock/libgridlock_pthread.so"))
               << QDir(appDir).filePath(QStringLiteral("../lib64/gridlock/libgridlock_pthread.so"));
  }
  candidates << QStringLiteral("/usr/local/lib/gridlock/libgridlock_pthread.so")
             << QStringLiteral("/usr/lib/gridlock/libgridlock_pthread.so");
  for (const QString& path : candidates) {
    if (QFileInfo::exists(path)) return QFileInfo(path).canonicalFilePath();
  }
  return QString();
}

}  // namespace gridlock::core::hpc::threads
