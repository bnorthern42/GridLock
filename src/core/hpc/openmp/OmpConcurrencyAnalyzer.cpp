/**
 * @file OmpConcurrencyAnalyzer.cpp
 * @brief Implementation of OpenMP barrier straggler detection, `omp_lock_t`/`omp_nest_lock_t`/`#pragma omp critical`
 *        AB-BA cycle detection, and barrier-inside-critical stall diagnostics.
 */

#include "OmpConcurrencyAnalyzer.hpp"

#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <functional>
#include <utility>

namespace gridlock::core::hpc {

namespace {

QString normalizeSymbol(const QString& raw) {
    QString fn = raw.trimmed();
    if (const int bang = fn.lastIndexOf(QLatin1Char('!')); bang >= 0) {
        fn = fn.mid(bang + 1).trimmed();
    }
    if (const int paren = fn.indexOf(QLatin1Char('(')); paren > 0) {
        fn = fn.left(paren).trimmed();
    }
    if (const int at = fn.indexOf(QLatin1Char('@')); at > 0) {
        fn = fn.left(at).trimmed();
    }
    return fn;
}

bool isTeamBarrierState(OmpBarrierState state) noexcept {
    return state == OmpBarrierState::ImplicitBarrier ||
           state == OmpBarrierState::ExplicitBarrier ||
           state == OmpBarrierState::ReductionWait;
}

QVector<int> canonicalizeThreadCycle(const QVector<int>& tids) {
    if (tids.size() <= 1) return tids;
    int minIdx = 0;
    for (int i = 1; i < tids.size(); ++i) {
        if (tids[i] < tids[minIdx]) minIdx = i;
    }
    QVector<int> rotated;
    rotated.reserve(tids.size());
    for (int i = 0; i < tids.size(); ++i) {
        rotated.append(tids[(minIdx + i) % tids.size()]);
    }
    return rotated;
}

QString formatThreadTag(int tid, const QHash<int, OmpThreadInfo>& threadByTid) {
    if (threadByTid.contains(tid)) {
        const OmpThreadInfo& th = threadByTid.value(tid);
        if (th.ompThreadNum >= 0) {
            return QStringLiteral("OMP #%1 (GDB #%2)").arg(th.ompThreadNum).arg(tid);
        }
    }
    return QStringLiteral("Thread #%1").arg(tid);
}

QString formatLockDisplay(const OmpLockRecord& rec) {
    if (!rec.displayName.trimmed().isEmpty()) return rec.displayName.trimmed();
    if (!rec.lockId.trimmed().isEmpty()) return rec.lockId.trimmed();
    if (rec.address != 0ULL) {
        return QStringLiteral("%1 @0x%2")
            .arg(OmpConcurrencyAnalyzer::lockKindLabel(rec.kind))
            .arg(rec.address, 0, 16);
    }
    return OmpConcurrencyAnalyzer::lockKindLabel(rec.kind);
}

void collectThreadsAndStragglers(const OmpTeamInfo& team,
                                 QHash<int, OmpThreadInfo>& threadByTid,
                                 QHash<int, uint64_t>& teamIdByTid,
                                 QHash<uint64_t, int>& teamSizeById,
                                 QVector<OmpBarrierStraggler>& outStragglers) {
    teamSizeById.insert(team.teamId, team.threads.size());
    int waitingCount = 0;
    QString primaryBarrierLabel;
    for (const auto& th : team.threads) {
        threadByTid.insert(th.debuggerThreadId, th);
        teamIdByTid.insert(th.debuggerThreadId, team.teamId);
        if (isTeamBarrierState(th.barrierState)) {
            ++waitingCount;
            if (primaryBarrierLabel.isEmpty()) {
                primaryBarrierLabel = th.barrierLabel.isEmpty()
                                          ? OmpdInspector::barrierBadgeText(th.barrierState)
                                          : th.barrierLabel;
            }
        }
    }

    if (waitingCount > 0 && waitingCount < team.threads.size()) {
        for (const auto& th : team.threads) {
            if (th.barrierState != OmpBarrierState::None) continue;
            OmpBarrierStraggler s;
            s.teamId = team.teamId;
            s.teamName = team.regionName;
            s.parallelLevel = team.parallelLevel;
            s.debuggerThreadId = th.debuggerThreadId;
            s.osTid = th.osTid;
            s.ompThreadNum = th.ompThreadNum;
            s.activeFunction = th.activeFunction;
            s.sourceFile = th.sourceFile;
            s.sourceLine = th.sourceLine;
            s.pcAddress = th.pcAddress;
            s.waitingPeerCount = waitingCount;
            s.teamSize = team.threads.size();
            s.barrierKindLabel = primaryBarrierLabel;
            outStragglers.append(std::move(s));
        }
    }

    for (const auto& child : team.nestedTeams) {
        collectThreadsAndStragglers(child, threadByTid, teamIdByTid, teamSizeById, outStragglers);
    }
}

bool stackHasBarrierAboveCritical(const QVector<StackFrameEntry>& frames,
                                  QString* outBarrierName,
                                  QString* outCriticalName) {
    int barrierIdx = -1;
    int criticalIdx = -1;
    for (int i = 0; i < frames.size(); ++i) {
        const QString fn = normalizeSymbol(frames.at(i).function);
        if (barrierIdx < 0 &&
            (fn.contains(QStringLiteral("GOMP_barrier"), Qt::CaseSensitive) ||
             fn.contains(QStringLiteral("__kmpc_barrier"), Qt::CaseSensitive) ||
             fn.contains(QStringLiteral("team_barrier"), Qt::CaseInsensitive) ||
             fn.contains(QStringLiteral("gomp_barrier_wait"), Qt::CaseInsensitive) ||
             fn.contains(QStringLiteral("__kmp_barrier"), Qt::CaseInsensitive))) {
            barrierIdx = i;
            if (outBarrierName) *outBarrierName = fn;
        }
        OmpLockKind kind = OmpLockKind::Lock;
        bool isEnd = false;
        if (OmpConcurrencyAnalyzer::classifyLockOrCriticalSymbol(fn, &kind, &isEnd) &&
            kind == OmpLockKind::Critical && !isEnd) {
            if (criticalIdx < 0) {
                criticalIdx = i;
                if (outCriticalName) *outCriticalName = fn;
            }
        }
    }
    return barrierIdx >= 0 && criticalIdx > barrierIdx;
}

}  // namespace

QString OmpConcurrencyAnalyzer::lockKindLabel(OmpLockKind kind) {
    switch (kind) {
        case OmpLockKind::Lock: return QStringLiteral("omp_lock_t");
        case OmpLockKind::NestLock: return QStringLiteral("omp_nest_lock_t");
        case OmpLockKind::Critical: return QStringLiteral("#pragma omp critical");
    }
    return QStringLiteral("omp_lock_t");
}

OmpLockKind OmpConcurrencyAnalyzer::parseLockKind(const QString& text) {
    const QString low = text.trimmed().toLower();
    if (low.contains(QStringLiteral("nest"))) return OmpLockKind::NestLock;
    if (low.contains(QStringLiteral("critical"))) return OmpLockKind::Critical;
    return OmpLockKind::Lock;
}

bool OmpConcurrencyAnalyzer::classifyLockOrCriticalSymbol(const QString& functionName,
                                                          OmpLockKind* outKind,
                                                          bool* outIsEnd) {
    const QString fn = normalizeSymbol(functionName);
    if (fn.isEmpty()) return false;
    if (outIsEnd) *outIsEnd = false;

    if (fn.startsWith(QLatin1String("omp_set_nest_lock")) ||
        fn.startsWith(QLatin1String("omp_test_nest_lock")) ||
        fn.startsWith(QLatin1String("gomp_set_nest_lock")) ||
        fn.startsWith(QLatin1String("__kmpc_set_nest_lock")) ||
        fn.startsWith(QLatin1String("kmp_set_nest_lock"))) {
        if (outKind) *outKind = OmpLockKind::NestLock;
        return true;
    }
    if (fn.startsWith(QLatin1String("omp_unset_nest_lock")) ||
        fn.startsWith(QLatin1String("gomp_unset_nest_lock")) ||
        fn.startsWith(QLatin1String("__kmpc_unset_nest_lock"))) {
        if (outKind) *outKind = OmpLockKind::NestLock;
        if (outIsEnd) *outIsEnd = true;
        return true;
    }
    if (fn.startsWith(QLatin1String("omp_set_lock")) ||
        fn.startsWith(QLatin1String("omp_test_lock")) ||
        fn.startsWith(QLatin1String("gomp_set_lock")) ||
        fn.startsWith(QLatin1String("__kmpc_set_lock")) ||
        fn.startsWith(QLatin1String("kmp_set_lock"))) {
        if (outKind) *outKind = OmpLockKind::Lock;
        return true;
    }
    if (fn.startsWith(QLatin1String("omp_unset_lock")) ||
        fn.startsWith(QLatin1String("gomp_unset_lock")) ||
        fn.startsWith(QLatin1String("__kmpc_unset_lock"))) {
        if (outKind) *outKind = OmpLockKind::Lock;
        if (outIsEnd) *outIsEnd = true;
        return true;
    }
    if (fn.startsWith(QLatin1String("GOMP_critical_end")) ||
        fn.startsWith(QLatin1String("GOMP_critical_name_end")) ||
        fn.startsWith(QLatin1String("__kmpc_end_critical"))) {
        if (outKind) *outKind = OmpLockKind::Critical;
        if (outIsEnd) *outIsEnd = true;
        return true;
    }
    if (fn.startsWith(QLatin1String("GOMP_critical_start")) ||
        fn.startsWith(QLatin1String("GOMP_critical_name_start")) ||
        fn.startsWith(QLatin1String("__kmpc_critical"))) {
        if (outKind) *outKind = OmpLockKind::Critical;
        return true;
    }
    return false;
}

QVector<OmpLockRecord> OmpConcurrencyAnalyzer::extractLocksFromStacks(
    const QHash<int, QVector<StackFrameEntry>>& perThreadStacks) {
    QHash<QString, OmpLockRecord> byId;
    QVector<QString> order;

    QList<int> tids = perThreadStacks.keys();
    std::sort(tids.begin(), tids.end());
    for (int tid : std::as_const(tids)) {
        const QVector<StackFrameEntry> frames = perThreadStacks.value(tid);
        const int scanDepth = (std::min)(static_cast<int>(frames.size()), 6);
        for (int i = 0; i < scanDepth; ++i) {
            // If an inner frame is already waiting in a barrier, any outer lock/critical frame is held
            // rather than waited on (handled by barrier-inside-critical detection, not lock-waiter analysis).
            if (OmpdInspector::classifyBarrierFromFrames({frames.at(i)}) != OmpBarrierState::None) {
                break;
            }
            OmpLockKind kind = OmpLockKind::Lock;
            bool isEnd = false;
            if (!classifyLockOrCriticalSymbol(frames.at(i).function, &kind, &isEnd) || isEnd) {
                continue;
            }
            // Pick nearest user caller frame for source context.
            QString srcFile;
            int srcLine = 0;
            for (int c = i + 1; c < frames.size(); ++c) {
                if (!OmpdInspector::isOpenMpRuntimeFrame(frames.at(c).function) &&
                    !frames.at(c).file.isEmpty() && frames.at(c).line > 0) {
                    srcFile = frames.at(c).file;
                    srcLine = frames.at(c).line;
                    break;
                }
            }
            const QString base = srcFile.isEmpty() ? QString() : QFileInfo(srcFile).fileName();
            const QString key = (kind == OmpLockKind::Critical)
                                    ? QStringLiteral("critical:%1").arg(base.isEmpty() ? QStringLiteral("default") : base)
                                    : QStringLiteral("%1:%2:%3").arg(lockKindLabel(kind)).arg(base).arg(srcLine);
            if (!byId.contains(key)) {
                OmpLockRecord rec;
                rec.lockId = key;
                rec.kind = kind;
                rec.displayName = base.isEmpty()
                                      ? lockKindLabel(kind)
                                      : QStringLiteral("%1 (%2:%3)").arg(lockKindLabel(kind)).arg(base).arg(srcLine);
                rec.sourceFile = srcFile;
                rec.sourceLine = srcLine;
                byId.insert(key, std::move(rec));
                order.append(key);
            }
            OmpLockRecord& rec = byId[key];
            if (!rec.waitingThreadIds.contains(tid)) rec.waitingThreadIds.append(tid);
            break;
        }
    }

    QVector<OmpLockRecord> out;
    out.reserve(order.size());
    for (const QString& key : std::as_const(order)) {
        out.append(byId.value(key));
    }
    return out;
}

OmpConcurrencyReport OmpConcurrencyAnalyzer::analyze(
    const OmpdSnapshot& snapshot,
    const QVector<OmpLockRecord>& extraLocks,
    const QHash<int, QVector<StackFrameEntry>>& perThreadStacks) {
    OmpConcurrencyReport report;

    QHash<int, OmpThreadInfo> threadByTid;
    QHash<int, uint64_t> teamIdByTid;
    QHash<uint64_t, int> teamSizeById;

    // 1. Detect barrier waiters vs. straggler threads across all regions and nested teams.
    for (const auto& reg : snapshot.regions) {
        for (const auto& team : reg.teams) {
            collectThreadsAndStragglers(team, threadByTid, teamIdByTid, teamSizeById, report.stragglers);
        }
    }

    std::sort(report.stragglers.begin(), report.stragglers.end(),
              [](const OmpBarrierStraggler& a, const OmpBarrierStraggler& b) {
                  if (a.waitingPeerCount != b.waitingPeerCount) return a.waitingPeerCount > b.waitingPeerCount;
                  if (a.parallelLevel != b.parallelLevel) return a.parallelLevel > b.parallelLevel;
                  return a.debuggerThreadId < b.debuggerThreadId;
              });

    // 2. Merge explicit snapshot locks, caller-supplied locks, and stack-inferred lock waits.
    QHash<QString, int> lockIdxById;
    auto mergeLock = [&](const OmpLockRecord& rec) {
        const QString id = !rec.lockId.trimmed().isEmpty()
                               ? rec.lockId.trimmed()
                               : (rec.address != 0ULL ? QStringLiteral("0x%1").arg(rec.address, 0, 16)
                                                      : formatLockDisplay(rec));
        if (id.isEmpty()) return;
        if (lockIdxById.contains(id)) {
            OmpLockRecord& dst = report.locks[lockIdxById.value(id)];
            if (dst.ownerThreadId == 0 && rec.ownerThreadId > 0) {
                dst.ownerThreadId = rec.ownerThreadId;
                dst.ownerOmpThreadNum = rec.ownerOmpThreadNum;
            }
            for (int w : rec.waitingThreadIds) {
                if (w > 0 && !dst.waitingThreadIds.contains(w)) dst.waitingThreadIds.append(w);
            }
            return;
        }
        OmpLockRecord copy = rec;
        copy.lockId = id;
        lockIdxById.insert(id, report.locks.size());
        report.locks.append(std::move(copy));
    };

    for (const auto& l : snapshot.locks) mergeLock(l);
    for (const auto& l : extraLocks) mergeLock(l);
    if (!perThreadStacks.isEmpty()) {
        const QVector<OmpLockRecord> inferred = extractLocksFromStacks(perThreadStacks);
        for (const auto& l : inferred) mergeLock(l);
    }

    // 3. Build directed thread wait-for graph from lock/critical ownership & waiters -> detect AB-BA cycles.
    struct WaitEdge {
        int targetOwnerTid = 0;
        QString lockId;
        QString lockDisplay;
        OmpLockKind kind = OmpLockKind::Lock;
    };
    QHash<int, QVector<WaitEdge>> waitAdj;
    QSet<QString> seenSignatures;

    for (const auto& lock : std::as_const(report.locks)) {
        if (lock.ownerThreadId <= 0) continue;
        const QString lockDisp = formatLockDisplay(lock);
        for (int waiterTid : lock.waitingThreadIds) {
            if (waiterTid <= 0) continue;
            if (waiterTid == lock.ownerThreadId) {
                // Non-recursive omp_lock_t or #pragma omp critical self-reacquisition deadlocks immediately;
                // omp_nest_lock_t explicitly permits re-entrant acquisition by its owner.
                if (lock.kind != OmpLockKind::NestLock) {
                    const QString sig = QStringLiteral("SELF_LOCK:%1:%2").arg(waiterTid).arg(lock.lockId);
                    if (!seenSignatures.contains(sig)) {
                        seenSignatures.insert(sig);
                        OmpDeadlockFinding f;
                        f.kind = OmpDeadlockKind::AbBaLockCycle;
                        f.title = QStringLiteral("Self-Deadlock on %1").arg(lockKindLabel(lock.kind));
                        f.summary = QStringLiteral("%1 re-entered non-recursive %2 (%3) while already holding it")
                                        .arg(formatThreadTag(waiterTid, threadByTid))
                                        .arg(lockKindLabel(lock.kind))
                                        .arg(lockDisp);
                        f.involvedThreadIds = {waiterTid};
                        f.involvedLockIds = {lock.lockId};
                        f.primaryThreadId = waiterTid;
                        if (threadByTid.contains(waiterTid)) {
                            const OmpThreadInfo& th = threadByTid.value(waiterTid);
                            f.sourceFile = th.sourceFile;
                            f.sourceLine = th.sourceLine;
                            f.pcAddress = th.pcAddress;
                        } else {
                            f.sourceFile = lock.sourceFile;
                            f.sourceLine = lock.sourceLine;
                        }
                        f.canonicalSignature = sig;
                        report.deadlocks.append(std::move(f));
                    }
                }
                continue;
            }
            waitAdj[waiterTid].append(WaitEdge{lock.ownerThreadId, lock.lockId, lockDisp, lock.kind});
        }
    }

    QList<int> sortedNodes = waitAdj.keys();
    std::sort(sortedNodes.begin(), sortedNodes.end());
    QHash<int, int> visitState;  // 0 = unvisited, 1 = on stack, 2 = done
    QVector<int> nodeStack;
    QVector<WaitEdge> edgeStack;
    QHash<int, int> posOnStack;

    std::function<void(int)> dfs = [&](int u) {
        visitState.insert(u, 1);
        posOnStack.insert(u, nodeStack.size());
        nodeStack.append(u);

        const QVector<WaitEdge> edges = waitAdj.value(u);
        for (const WaitEdge& edge : edges) {
            edgeStack.append(edge);
            const int v = edge.targetOwnerTid;
            const int st = visitState.value(v, 0);
            if (st == 1 && posOnStack.contains(v)) {
                const int cycStart = posOnStack.value(v);
                QVector<int> rawCycle;
                QStringList lockIds;
                QStringList chainSteps;
                for (int i = cycStart; i < nodeStack.size(); ++i) {
                    rawCycle.append(nodeStack[i]);
                    const WaitEdge& ce = edgeStack[i];
                    if (!lockIds.contains(ce.lockId)) lockIds.append(ce.lockId);
                    chainSteps.append(QStringLiteral("%1 waits on %2 (held by %3)")
                                          .arg(formatThreadTag(nodeStack[i], threadByTid))
                                          .arg(ce.lockDisplay)
                                          .arg(formatThreadTag(ce.targetOwnerTid, threadByTid)));
                }
                const QVector<int> canon = canonicalizeThreadCycle(rawCycle);
                QStringList tidParts;
                for (int t : canon) tidParts.append(QString::number(t));
                const QString sig = QStringLiteral("ABBA:%1").arg(tidParts.join(QLatin1Char(',')));
                if (!seenSignatures.contains(sig)) {
                    seenSignatures.insert(sig);
                    OmpDeadlockFinding f;
                    f.kind = OmpDeadlockKind::AbBaLockCycle;
                    f.title = (canon.size() == 2)
                                  ? QStringLiteral("AB-BA OpenMP Lock Deadlock")
                                  : QStringLiteral("%1-Thread OpenMP Lock Cycle").arg(canon.size());
                    f.summary = QStringLiteral("%1: %2").arg(f.title).arg(chainSteps.join(QStringLiteral("; ")));
                    f.involvedThreadIds = canon;
                    f.involvedLockIds = lockIds;
                    f.primaryThreadId = canon.first();
                    if (threadByTid.contains(f.primaryThreadId)) {
                        const OmpThreadInfo& th = threadByTid.value(f.primaryThreadId);
                        f.sourceFile = th.sourceFile;
                        f.sourceLine = th.sourceLine;
                        f.pcAddress = th.pcAddress;
                    }
                    f.canonicalSignature = sig;
                    report.deadlocks.append(std::move(f));
                }
            } else if (st == 0 && waitAdj.contains(v)) {
                dfs(v);
            }
            edgeStack.removeLast();
        }

        nodeStack.removeLast();
        posOnStack.remove(u);
        visitState.insert(u, 2);
    };

    for (int startTid : std::as_const(sortedNodes)) {
        if (visitState.value(startTid, 0) == 0) dfs(startTid);
    }

    // 4. Detect barrier-inside-critical stalls (owned #pragma omp critical + active team barrier).
    QSet<int> reportedBarrierInCritTids;
    for (const auto& lock : std::as_const(report.locks)) {
        if (lock.kind != OmpLockKind::Critical || lock.ownerThreadId <= 0) continue;
        if (!threadByTid.contains(lock.ownerThreadId)) continue;
        const OmpThreadInfo& owner = threadByTid.value(lock.ownerThreadId);
        if (!isTeamBarrierState(owner.barrierState)) continue;
        const int teamSz = teamSizeById.value(teamIdByTid.value(owner.debuggerThreadId), 0);
        if (teamSz < 2 && lock.waitingThreadIds.isEmpty()) continue;

        const QString sig = QStringLiteral("BARRIER_IN_CRIT:%1:%2").arg(owner.debuggerThreadId).arg(lock.lockId);
        if (seenSignatures.contains(sig)) continue;
        seenSignatures.insert(sig);
        reportedBarrierInCritTids.insert(owner.debuggerThreadId);

        OmpDeadlockFinding f;
        f.kind = OmpDeadlockKind::BarrierInsideCritical;
        f.title = QStringLiteral("Barrier Inside #pragma omp critical");
        const QString barrierName = owner.barrierLabel.isEmpty()
                                        ? OmpdInspector::barrierBadgeText(owner.barrierState)
                                        : owner.barrierLabel;
        const QString waiterNote = !lock.waitingThreadIds.isEmpty()
                                       ? QStringLiteral("; %1 peer thread(s) blocked entering critical")
                                             .arg(lock.waitingThreadIds.size())
                                       : QStringLiteral("; peer team threads cannot enter critical to reach barrier");
        f.summary = QStringLiteral("%1 hit %2 while holding %3%4")
                        .arg(formatThreadTag(owner.debuggerThreadId, threadByTid))
                        .arg(barrierName)
                        .arg(formatLockDisplay(lock))
                        .arg(waiterNote);
        f.involvedThreadIds.append(owner.debuggerThreadId);
        for (int w : lock.waitingThreadIds) {
            if (!f.involvedThreadIds.contains(w)) f.involvedThreadIds.append(w);
        }
        f.involvedLockIds = {lock.lockId};
        f.primaryThreadId = owner.debuggerThreadId;
        f.sourceFile = owner.sourceFile.isEmpty() ? lock.sourceFile : owner.sourceFile;
        f.sourceLine = owner.sourceLine > 0 ? owner.sourceLine : lock.sourceLine;
        f.pcAddress = owner.pcAddress;
        f.canonicalSignature = sig;
        report.deadlocks.append(std::move(f));
    }

    // Also inspect per-thread unwound call stacks for barrier frames stacked directly above critical frames.
    QList<int> stackTids = perThreadStacks.keys();
    std::sort(stackTids.begin(), stackTids.end());
    for (int tid : std::as_const(stackTids)) {
        if (reportedBarrierInCritTids.contains(tid)) continue;
        if (teamIdByTid.contains(tid) && teamSizeById.value(teamIdByTid.value(tid), 0) < 2) continue;
        QString barSym;
        QString critSym;
        if (!stackHasBarrierAboveCritical(perThreadStacks.value(tid), &barSym, &critSym)) continue;
        const QString sig = QStringLiteral("BARRIER_IN_CRIT_STACK:%1").arg(tid);
        if (seenSignatures.contains(sig)) continue;
        seenSignatures.insert(sig);

        OmpDeadlockFinding f;
        f.kind = OmpDeadlockKind::BarrierInsideCritical;
        f.title = QStringLiteral("Barrier Inside #pragma omp critical");
        f.summary = QStringLiteral("%1 entered %2 while inside %3")
                        .arg(formatThreadTag(tid, threadByTid))
                        .arg(barSym)
                        .arg(critSym);
        f.involvedThreadIds = {tid};
        f.involvedLockIds = {critSym};
        f.primaryThreadId = tid;
        if (threadByTid.contains(tid)) {
            const OmpThreadInfo& th = threadByTid.value(tid);
            f.sourceFile = th.sourceFile;
            f.sourceLine = th.sourceLine;
            f.pcAddress = th.pcAddress;
        }
        f.canonicalSignature = sig;
        report.deadlocks.append(std::move(f));
    }

    return report;
}

}  // namespace gridlock::core::hpc
