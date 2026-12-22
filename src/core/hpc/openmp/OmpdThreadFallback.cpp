/**
 * @file OmpdThreadFallback.cpp
 * @brief OpenMP runtime frame collapsing, barrier classification, and debugger-thread fallback inspection.
 */

#include "OmpdInspector.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <utility>

#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>

namespace gridlock::core::hpc {

namespace {

bool isOutlinedParallelFunction(const QString& fn) {
    // Compiler-generated parallel region outlines (exclude explicit task outlines).
    return fn.contains(QStringLiteral("._omp_fn")) || fn.contains(QStringLiteral(".omp_outlined"));
}

bool isOutlinedUserOmpFunction(const QString& fn) {
    // Compiler-generated user region entry functions (e.g. `stencil_omp._omp_fn.0`, `.omp_outlined.`).
    return isOutlinedParallelFunction(fn) || fn.contains(QStringLiteral("_omp_task"));
}

bool isExplicitOpenMpSymbol(const QString& text) {
    const QString fn = text.trimmed();
    if (fn.isEmpty()) return false;
    if (isOutlinedUserOmpFunction(fn)) return true;
    static const QStringList kExplicitMarkers = {
        QStringLiteral("__kmp_"),
        QStringLiteral("__kmpc_"),
        QStringLiteral("kmp_"),
        QStringLiteral("GOMP_"),
        QStringLiteral("gomp_"),
        QStringLiteral("ompc_"),
        QStringLiteral("__omp_"),
        QStringLiteral("omp_in_barrier"),
        QStringLiteral("omp_fulfill_event"),
        QStringLiteral("omp_get_thread_num"),
        QStringLiteral("omp_get_num_threads")
    };
    for (const QString& marker : kExplicitMarkers) {
        if (fn.startsWith(marker) || fn.contains(QStringLiteral(" ") + marker)) return true;
    }
    return false;
}

QString firstUserFrameLocation(const QVector<StackFrameEntry>& frames,
                               QString* outFunc,
                               QString* outFile,
                               int* outLine,
                               uint64_t* outAddr) {
    for (const auto& f : frames) {
        if (OmpdInspector::isOpenMpRuntimeFrame(f.function)) continue;
        if (outFunc) *outFunc = f.function;
        if (outFile) *outFile = f.file;
        if (outLine) *outLine = f.line;
        if (outAddr) *outAddr = f.address;
        const QString base = f.file.isEmpty() ? QString() : QFileInfo(f.file).fileName();
        if (!base.isEmpty() && f.line > 0) return QStringLiteral("%1:%2").arg(base).arg(f.line);
        if (!base.isEmpty()) return base;
        return f.function;
    }
    if (!frames.isEmpty()) {
        const auto& f = frames.first();
        if (outFunc) *outFunc = f.function;
        if (outFile) *outFile = f.file;
        if (outLine) *outLine = f.line;
        if (outAddr) *outAddr = f.address;
        return f.function;
    }
    return QStringLiteral("<unknown>");
}

qint64 parseOsTidFromThread(const ThreadEntry& th) {
    static const QRegularExpression kLwpRe(QStringLiteral("(?:LWP|TID)\\s*(\\d+)"),
                                           QRegularExpression::CaseInsensitiveOption);
    if (const auto m = kLwpRe.match(th.name); m.hasMatch()) {
        return m.captured(1).toLongLong();
    }
    if (const auto m = kLwpRe.match(th.topFrameSummary); m.hasMatch()) {
        return m.captured(1).toLongLong();
    }
    return static_cast<qint64>(th.threadId);
}

void populateFallbackIcvs(OmpdSnapshot& snap) {
    auto addGlobal = [&](const QString& icvName, const char* envVar, const QString& fallbackVal) {
        const QByteArray envBytes = qgetenv(envVar).trimmed();
        const QString value = envBytes.isEmpty() ? fallbackVal : QString::fromUtf8(envBytes);
        if (value.isEmpty()) return;
        OmpIcvEntry e;
        e.name = icvName;
        e.scope = OmpIcvScope::Global;
        e.value = value;
        e.scopeEntityId = 0;
        e.scopeEntityLabel = QStringLiteral("Global");
        e.isStringValue = !envBytes.isEmpty();
        snap.icvs.append(std::move(e));
    };

    const int maxDepth = (std::max)(1, snap.maxParallelDepth());
    const int observedThreads = snap.totalOmpThreads();
    addGlobal(QStringLiteral("nthreads-var"), "OMP_NUM_THREADS",
              observedThreads > 0 ? QString::number(observedThreads) : QStringLiteral("1"));
    addGlobal(QStringLiteral("dyn-var"), "OMP_DYNAMIC", QStringLiteral("false"));
    addGlobal(QStringLiteral("nest-var"), "OMP_NESTED", maxDepth > 1 ? QStringLiteral("true") : QStringLiteral("false"));
    addGlobal(QStringLiteral("max-active-levels-var"), "OMP_MAX_ACTIVE_LEVELS", QString::number(maxDepth));
    addGlobal(QStringLiteral("run-sched-var"), "OMP_SCHEDULE", QStringLiteral("static"));
    addGlobal(QStringLiteral("bind-var"), "OMP_PROC_BIND", QStringLiteral("false"));
    addGlobal(QStringLiteral("place-partition-var"), "OMP_PLACES", QStringLiteral("threads"));
}

}  // namespace

bool OmpdInspector::isOpenMpRuntimeFrame(const QString& functionName) {
    QString fn = functionName.trimmed();
    if (fn.isEmpty() || isOutlinedUserOmpFunction(fn)) return false;

    // Strip optional module prefix (`libgomp.so.1!gomp_thread_start`), args (`(...)`), and PLT/version suffix (`@plt`).
    if (const int bang = fn.lastIndexOf(QLatin1Char('!')); bang >= 0) {
        fn = fn.mid(bang + 1).trimmed();
    }
    if (const int paren = fn.indexOf(QLatin1Char('(')); paren > 0) {
        fn = fn.left(paren).trimmed();
    }
    if (const int at = fn.indexOf(QLatin1Char('@')); at > 0) {
        fn = fn.left(at).trimmed();
    }
    if (fn.isEmpty() || isOutlinedUserOmpFunction(fn)) return false;

    static const QStringList kExactOrPrefixes = {
        QStringLiteral("__kmp_"),
        QStringLiteral("__kmpc_"),
        QStringLiteral("kmp_"),
        QStringLiteral("GOMP_"),
        QStringLiteral("gomp_"),
        QStringLiteral("ompc_"),
        QStringLiteral("__omp_"),
        QStringLiteral("omp_in_barrier"),
        QStringLiteral("omp_fulfill_event"),
        QStringLiteral("do_wait")
    };
    for (const QString& pref : kExactOrPrefixes) {
        if (fn.startsWith(pref)) return true;
    }
    return false;
}

QVector<StackFrameEntry> OmpdInspector::collapseRuntimeFrames(const QVector<StackFrameEntry>& frames,
                                                              int* outCollapsedCount) {
    QVector<StackFrameEntry> out;
    out.reserve(frames.size());
    int collapsedTotal = 0;

    int i = 0;
    while (i < frames.size()) {
        if (!isOpenMpRuntimeFrame(frames[i].function)) {
            out.append(frames[i]);
            ++i;
            continue;
        }
        const int runStart = i;
        QStringList sampleNames;
        while (i < frames.size() && isOpenMpRuntimeFrame(frames[i].function)) {
            if (sampleNames.size() < 2 && !frames[i].function.isEmpty()) {
                sampleNames << frames[i].function;
            }
            ++i;
        }
        const int runLen = i - runStart;
        collapsedTotal += runLen;

        StackFrameEntry marker;
        marker.level = frames[runStart].level;
        marker.address = frames[runStart].address;
        marker.file = QStringLiteral("<openmp-runtime>");
        marker.line = 0;
        marker.function = QStringLiteral("[%1 OpenMP runtime frame%2 collapsed: %3]")
                              .arg(runLen)
                              .arg(runLen == 1 ? QString() : QStringLiteral("s"))
                              .arg(sampleNames.join(QStringLiteral(", ")));
        out.append(std::move(marker));
    }

    if (outCollapsedCount) *outCollapsedCount = collapsedTotal;
    return out;
}

OmpBarrierState OmpdInspector::classifyBarrierFromFrames(const QVector<StackFrameEntry>& frames,
                                                         QString* outLabel) {
    bool sawImplicit = false;
    for (const auto& f : frames) {
        const QString fn = f.function.trimmed();
        if (fn.contains(QStringLiteral("taskwait"), Qt::CaseInsensitive)) {
            if (outLabel) *outLabel = QStringLiteral("Taskwait (#pragma omp taskwait)");
            return OmpBarrierState::Taskwait;
        }
        if (fn.contains(QStringLiteral("reduc"), Qt::CaseInsensitive) && isOpenMpRuntimeFrame(fn)) {
            if (outLabel) *outLabel = QStringLiteral("Reduction Wait");
            return OmpBarrierState::ReductionWait;
        }
        if (fn.contains(QStringLiteral("GOMP_barrier"), Qt::CaseSensitive) ||
            fn.contains(QStringLiteral("__kmpc_barrier"), Qt::CaseSensitive)) {
            if (outLabel) *outLabel = QStringLiteral("Explicit Barrier (#pragma omp barrier)");
            return OmpBarrierState::ExplicitBarrier;
        }
        if (fn.contains(QStringLiteral("team_barrier"), Qt::CaseInsensitive) ||
            fn.contains(QStringLiteral("__kmp_barrier"), Qt::CaseInsensitive) ||
            fn.contains(QStringLiteral("gomp_barrier_wait"), Qt::CaseInsensitive)) {
            sawImplicit = true;
        }
    }
    if (sawImplicit) {
        if (outLabel) *outLabel = QStringLiteral("Implicit Team Barrier");
        return OmpBarrierState::ImplicitBarrier;
    }
    if (outLabel) outLabel->clear();
    return OmpBarrierState::None;
}

QString OmpdInspector::barrierBadgeText(OmpBarrierState state) {
    switch (state) {
        case OmpBarrierState::None: return QStringLiteral("ACTIVE");
        case OmpBarrierState::ImplicitBarrier: return QStringLiteral("IMP BARRIER");
        case OmpBarrierState::ExplicitBarrier: return QStringLiteral("BARRIER");
        case OmpBarrierState::ReductionWait: return QStringLiteral("REDUCTION");
        case OmpBarrierState::Taskwait: return QStringLiteral("TASKWAIT");
    }
    return QStringLiteral("ACTIVE");
}

OmpdSnapshot OmpdInspector::inspectFromDebuggerThreads(
    const QVector<ThreadEntry>& threads,
    const QHash<int, QVector<StackFrameEntry>>& perThreadStacks,
    bool targetHasOpenMpRuntime,
    const QStringList& loadedLibraries) const {
    OmpdSnapshot snap;
    snap.ompdLibraryLoaded = isOmpdLibraryAvailable();
    snap.ompdApiVersion = ompdApiVersion();
    snap.backendMode = snap.ompdLibraryLoaded ? QStringLiteral("libompd") : QStringLiteral("gdb-fallback");
    snap.libraryPath = loadedLibraryPath();
    snap.statusMessage = availabilitySummary();

    if (threads.isEmpty()) return snap;

    bool hasOpenMpEvidence = targetHasOpenMpRuntime || hasOpenMpLibrary(loadedLibraries);
    if (!hasOpenMpEvidence) {
        for (const ThreadEntry& th : threads) {
            if (isExplicitOpenMpSymbol(th.topFrameSummary)) {
                hasOpenMpEvidence = true;
                break;
            }
            const QVector<StackFrameEntry> frames = perThreadStacks.value(th.threadId);
            for (const StackFrameEntry& fr : frames) {
                if (isExplicitOpenMpSymbol(fr.function)) {
                    hasOpenMpEvidence = true;
                    break;
                }
            }
            if (hasOpenMpEvidence) break;
        }
    }

    if (!hasOpenMpEvidence) {
        snap.hasOpenmpRuntime = false;
        snap.statusMessage = QStringLiteral("OpenMP Inspector: No OpenMP runtime detected in target");
        return snap;
    }

    snap.hasOpenmpRuntime = true;

    // Build nested parallel team hierarchy from stacked outlined OpenMP functions (outermost -> innermost).
    QHash<QString, OmpTeamInfo> teamsByPathKey;
    QVector<QString> teamInsertionOrder;
    uint64_t nextTeamId = 1;
    uint64_t nextTaskId = 1;

    for (int i = 0; i < threads.size(); ++i) {
        const ThreadEntry& th = threads.at(i);
        const QVector<StackFrameEntry> frames = perThreadStacks.value(th.threadId);

        struct OutlinedStep {
            QString name;
            QString loc;
        };
        QVector<OutlinedStep> innerToOuter;
        bool inTask = false;
        QString taskName;
        QVector<OmpTaskFrame> taskCreatorBacktrace;

        for (int fi = 0; fi < frames.size(); ++fi) {
            const StackFrameEntry& fr = frames.at(fi);
            if (!inTask && (fr.function.contains(QStringLiteral("_omp_task")) ||
                            fr.function.contains(QStringLiteral("GOMP_task"), Qt::CaseSensitive) ||
                            fr.function.contains(QStringLiteral("__kmpc_omp_task"), Qt::CaseSensitive))) {
                inTask = true;
                taskName = fr.function;
                for (int ci = fi + 1; ci < frames.size(); ++ci) {
                    if (!isOpenMpRuntimeFrame(frames[ci].function)) {
                        taskCreatorBacktrace.append(OmpTaskFrame{
                            frames[ci].function, frames[ci].file, frames[ci].line, frames[ci].address});
                    }
                }
            }
            if (isOutlinedParallelFunction(fr.function)) {
                const QString base = fr.file.isEmpty() ? QString() : QFileInfo(fr.file).fileName();
                const QString loc = (!base.isEmpty() && fr.line > 0) ? QStringLiteral("%1:%2").arg(base).arg(fr.line) : base;
                if (innerToOuter.isEmpty() || innerToOuter.last().name != fr.function) {
                    innerToOuter.append(OutlinedStep{fr.function, loc});
                }
            }
        }

        if (innerToOuter.isEmpty()) {
            innerToOuter.append(OutlinedStep{QStringLiteral("Parallel Region #1"), QString()});
        }
        std::reverse(innerToOuter.begin(), innerToOuter.end());

        QString pathKey;
        uint64_t parentId = 0;
        QVector<uint64_t> enclosingIds;
        for (int lvl = 0; lvl < innerToOuter.size(); ++lvl) {
            pathKey = pathKey.isEmpty() ? innerToOuter[lvl].name
                                        : QStringLiteral("%1>%2").arg(pathKey).arg(innerToOuter[lvl].name);
            if (!teamsByPathKey.contains(pathKey)) {
                OmpTeamInfo created;
                created.teamId = nextTeamId++;
                created.parentTeamId = parentId;
                created.parallelLevel = lvl + 1;
                created.regionName = innerToOuter[lvl].name;
                created.sourceLocation = innerToOuter[lvl].loc;
                teamsByPathKey.insert(pathKey, std::move(created));
                teamInsertionOrder.append(pathKey);
            }
            OmpTeamInfo& node = teamsByPathKey[pathKey];
            enclosingIds.append(node.teamId);
            parentId = node.teamId;
        }

        OmpTeamInfo& team = teamsByPathKey[pathKey];
        OmpThreadInfo info;
        info.debuggerThreadId = th.threadId;
        info.osTid = parseOsTidFromThread(th);
        info.ompThreadNum = team.threads.size();
        info.teamId = team.teamId;
        info.parallelLevel = team.parallelLevel;
        info.enclosingTeamIds = enclosingIds;
        info.isMaster = (info.ompThreadNum == 0);
        info.barrierState = classifyBarrierFromFrames(frames, &info.barrierLabel);
        (void)firstUserFrameLocation(frames, &info.activeFunction, &info.sourceFile, &info.sourceLine, &info.pcAddress);
        if (info.activeFunction.isEmpty()) info.activeFunction = th.topFrameSummary;

        if (inTask) {
            OmpTaskInfo task;
            task.taskId = nextTaskId++;
            task.parentTaskId = 0;
            task.teamId = team.teamId;
            task.ompThreadNum = info.ompThreadNum;
            task.state = (info.barrierState == OmpBarrierState::Taskwait) ? QStringLiteral("suspended")
                                                                          : QStringLiteral("executing");
            task.label = taskName.isEmpty() ? QStringLiteral("omp task #%1").arg(task.taskId) : taskName;
            task.creationBacktrace = taskCreatorBacktrace;
            info.activeTaskId = task.taskId;
            snap.tasks.append(std::move(task));
        }

        team.threads.append(std::move(info));
    }

    // Link nested teams under their parent team via parentTeamId.
    QHash<uint64_t, OmpTeamInfo> teamById;
    QHash<uint64_t, QVector<uint64_t>> childrenByParent;
    QVector<uint64_t> rootIds;
    for (const QString& key : std::as_const(teamInsertionOrder)) {
        const OmpTeamInfo& t = teamsByPathKey[key];
        teamById.insert(t.teamId, t);
        if (t.parentTeamId == 0ULL) {
            rootIds.append(t.teamId);
        } else {
            childrenByParent[t.parentTeamId].append(t.teamId);
        }
    }

    std::function<OmpTeamInfo(uint64_t)> assembleTree = [&](uint64_t tid) -> OmpTeamInfo {
        OmpTeamInfo node = teamById.value(tid);
        QVector<uint64_t> cids = childrenByParent.value(tid);
        std::sort(cids.begin(), cids.end());
        for (uint64_t cid : std::as_const(cids)) {
            node.nestedTeams.append(assembleTree(cid));
        }
        return node;
    };

    std::sort(rootIds.begin(), rootIds.end());
    uint64_t nextRegId = 1;
    for (uint64_t rootId : std::as_const(rootIds)) {
        OmpTeamInfo rootTeam = assembleTree(rootId);
        OmpParallelRegion reg;
        reg.regionId = nextRegId++;
        reg.name = rootTeam.regionName;
        reg.location = rootTeam.sourceLocation;
        reg.teams.append(std::move(rootTeam));
        snap.regions.append(std::move(reg));
    }

    populateFallbackIcvs(snap);
    return snap;
}

}  // namespace gridlock::core::hpc
