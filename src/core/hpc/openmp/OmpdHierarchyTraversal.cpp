/**
 * @file OmpdHierarchyTraversal.cpp
 * @brief `omp-tools.h` OMPD handle traversal (`address_space` -> `thread` -> enclosing `parallel` chain ->
 *        generating/scheduling `task` handles) and multi-scope ICV querying (Global, Parallel, Task, Thread).
 */

#include "OmpdInspector.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <utility>

#include <QFileInfo>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>

namespace gridlock::core::hpc {

namespace {

constexpr int kMaxIcvEnumIterations = 256;
constexpr int kMaxParallelNestingDepth = 32;
constexpr int kMaxTaskLineageDepth = 64;

template <typename FnPtr>
void resolveSym(void* dlHandle, const char* name, FnPtr& out) {
    out = reinterpret_cast<FnPtr>(dlsym(dlHandle, name));
}

struct EnumeratedIcv {
    ompd_icv_id_t id = kOmpdIcvUndefined;
    QString name;
    ompd_scope_t rawScope = ompd_scope_global;
    OmpIcvScope uiScope = OmpIcvScope::Global;
};

bool isTrackedIcvName(const QString& name) {
    static const QSet<QString> kTracked = {
        QStringLiteral("nthreads-var"),
        QStringLiteral("dyn-var"),
        QStringLiteral("nest-var"),
        QStringLiteral("max-active-levels-var"),
        QStringLiteral("run-sched-var"),
        QStringLiteral("bind-var"),
        QStringLiteral("place-partition-var"),
    };
    return kTracked.contains(name.trimmed().toLower());
}

OmpIcvScope mapRawScope(ompd_scope_t raw) {
    switch (raw) {
        case ompd_scope_global:
        case ompd_scope_address_space:
            return OmpIcvScope::Global;
        case ompd_scope_parallel:
            return OmpIcvScope::Parallel;
        case ompd_scope_implicit_task:
        case ompd_scope_task:
            return OmpIcvScope::Task;
        case ompd_scope_thread:
            return OmpIcvScope::Thread;
    }
    return OmpIcvScope::Global;
}

QString formatWordIcvValue(const QString& icvName, ompd_word_t value) {
    const QString low = icvName.trimmed().toLower();
    if (low == QStringLiteral("dyn-var") || low == QStringLiteral("nest-var")) {
        return value != 0 ? QStringLiteral("true") : QStringLiteral("false");
    }
    if (low == QStringLiteral("bind-var")) {
        switch (value) {
            case 0: return QStringLiteral("false");
            case 1: return QStringLiteral("true");
            case 2: return QStringLiteral("master");
            case 3: return QStringLiteral("close");
            case 4: return QStringLiteral("spread");
            default: return QString::number(value);
        }
    }
    if (low == QStringLiteral("run-sched-var")) {
        switch (value) {
            case 1: return QStringLiteral("static");
            case 2: return QStringLiteral("dynamic");
            case 3: return QStringLiteral("guided");
            case 4: return QStringLiteral("auto");
            default: return QString::number(value);
        }
    }
    return QString::number(value);
}

bool queryIcvFromHandle(const OmpdFunctionTable& abi,
                        const OmpdTargetContext& ctx,
                        void* handle,
                        ompd_scope_t rawScope,
                        const EnumeratedIcv& desc,
                        QString* outValue,
                        bool* outIsString) {
    if (!handle || !outValue) return false;
    if (outIsString) *outIsString = false;

    auto tryQuery = [&](ompd_scope_t scopeToTry) -> bool {
        if (abi.get_icv_from_scope) {
            ompd_word_t wordVal = 0;
            const ompd_rc_t rc = abi.get_icv_from_scope(handle, scopeToTry, desc.id, &wordVal);
            if (rc == ompd_rc_ok) {
                *outValue = formatWordIcvValue(desc.name, wordVal);
                if (outIsString) *outIsString = false;
                return true;
            }
            if (rc != ompd_rc_incompatible) {
                return false;
            }
        }
        if (abi.get_icv_string_from_scope) {
            const char* strVal = nullptr;
            const ompd_rc_t rc = abi.get_icv_string_from_scope(handle, scopeToTry, desc.id, &strVal);
            if (rc == ompd_rc_ok && strVal != nullptr) {
                *outValue = QString::fromUtf8(strVal);
                if (outIsString) *outIsString = true;
                if (ctx.useCallbacks && ctx.callbacks.free_memory) {
                    (void)ctx.callbacks.free_memory(const_cast<char*>(strVal));
                }
                return true;
            }
        }
        return false;
    };

    if (tryQuery(rawScope)) return true;
    // OpenMP runtimes may accept either task or implicit_task scope depending on task kind.
    if (rawScope == ompd_scope_task && tryQuery(ompd_scope_implicit_task)) return true;
    if (rawScope == ompd_scope_implicit_task && tryQuery(ompd_scope_task)) return true;
    return false;
}

bool queryWordIcvByName(const OmpdFunctionTable& abi,
                        void* handle,
                        OmpIcvScope expectedScope,
                        const QVector<EnumeratedIcv>& catalog,
                        const QStringList& candidateNames,
                        ompd_word_t* outValue) {
    if (!handle || !abi.get_icv_from_scope || !outValue) return false;
    for (const EnumeratedIcv& desc : catalog) {
        if (desc.uiScope != expectedScope) continue;
        if (!candidateNames.contains(desc.name, Qt::CaseInsensitive)) continue;
        ompd_word_t val = 0;
        if (abi.get_icv_from_scope(handle, desc.rawScope, desc.id, &val) == ompd_rc_ok) {
            *outValue = val;
            return true;
        }
    }
    return false;
}

OmpBarrierState classifyOmptState(ompd_word_t state, QString* outLabel) {
    switch (state) {
        case 0x014:
            if (outLabel) *outLabel = QStringLiteral("Explicit Barrier (#pragma omp barrier)");
            return OmpBarrierState::ExplicitBarrier;
        case 0x010:
        case 0x011:
        case 0x012:
        case 0x013:
        case 0x015:
        case 0x016:
            if (outLabel) *outLabel = QStringLiteral("Implicit Team Barrier");
            return OmpBarrierState::ImplicitBarrier;
        case 0x020:
        case 0x021:
            if (outLabel) *outLabel = QStringLiteral("Taskwait (#pragma omp taskwait)");
            return OmpBarrierState::Taskwait;
        case 0x002:
            if (outLabel) *outLabel = QStringLiteral("Reduction Wait");
            return OmpBarrierState::ReductionWait;
        default:
            return OmpBarrierState::None;
    }
}

qint64 extractOsTid(const ThreadEntry& th) {
    static const QRegularExpression kLwpRe(QStringLiteral("(?:LWP|TID)\\s*(\\d+)"),
                                           QRegularExpression::CaseInsensitiveOption);
    if (const auto m = kLwpRe.match(th.name); m.hasMatch()) return m.captured(1).toLongLong();
    if (const auto m = kLwpRe.match(th.topFrameSummary); m.hasMatch()) return m.captured(1).toLongLong();
    return static_cast<qint64>(th.threadId);
}

void pickFirstUserFrame(const QVector<StackFrameEntry>& frames, OmpThreadInfo& out) {
    for (const auto& f : frames) {
        if (OmpdInspector::isOpenMpRuntimeFrame(f.function)) continue;
        out.activeFunction = f.function;
        out.sourceFile = f.file;
        out.sourceLine = f.line;
        out.pcAddress = f.address;
        return;
    }
    if (!frames.isEmpty()) {
        out.activeFunction = frames.first().function;
        out.sourceFile = frames.first().file;
        out.sourceLine = frames.first().line;
        out.pcAddress = frames.first().address;
    }
}

QString formatTeamLoc(const QString& file, int line) {
    const QString base = file.isEmpty() ? QString() : QFileInfo(file).fileName();
    if (!base.isEmpty() && line > 0) return QStringLiteral("%1:%2").arg(base).arg(line);
    return base;
}

}  // namespace

void OmpdFunctionTable::resolveFromDlHandle(void* dlHandle) {
    *this = OmpdFunctionTable{};
    if (!dlHandle) return;

    resolveSym(dlHandle, "ompd_initialize", initialize);
    resolveSym(dlHandle, "ompd_get_api_version", get_api_version);
    resolveSym(dlHandle, "ompd_finalize", finalize);
    resolveSym(dlHandle, "ompd_process_initialize", process_initialize);
    resolveSym(dlHandle, "ompd_rel_address_space_handle", rel_address_space_handle);

    resolveSym(dlHandle, "ompd_get_thread_handle", get_thread_handle);
    resolveSym(dlHandle, "ompd_get_thread_in_parallel", get_thread_in_parallel);
    resolveSym(dlHandle, "ompd_rel_thread_handle", rel_thread_handle);
    resolveSym(dlHandle, "ompd_thread_handle_compare", thread_handle_compare);
    resolveSym(dlHandle, "ompd_get_thread_id", get_thread_id);
    resolveSym(dlHandle, "ompd_get_state", get_state);

    resolveSym(dlHandle, "ompd_get_curr_parallel_handle", get_curr_parallel_handle);
    resolveSym(dlHandle, "ompd_get_enclosing_parallel_handle", get_enclosing_parallel_handle);
    resolveSym(dlHandle, "ompd_get_task_parallel_handle", get_task_parallel_handle);
    resolveSym(dlHandle, "ompd_rel_parallel_handle", rel_parallel_handle);
    resolveSym(dlHandle, "ompd_parallel_handle_compare", parallel_handle_compare);

    resolveSym(dlHandle, "ompd_get_curr_task_handle", get_curr_task_handle);
    resolveSym(dlHandle, "ompd_get_generating_task_handle", get_generating_task_handle);
    resolveSym(dlHandle, "ompd_get_scheduling_task_handle", get_scheduling_task_handle);
    resolveSym(dlHandle, "ompd_get_task_in_parallel", get_task_in_parallel);
    resolveSym(dlHandle, "ompd_rel_task_handle", rel_task_handle);
    resolveSym(dlHandle, "ompd_task_handle_compare", task_handle_compare);
    resolveSym(dlHandle, "ompd_get_task_function", get_task_function);
    resolveSym(dlHandle, "ompd_get_task_frame", get_task_frame);

    resolveSym(dlHandle, "ompd_enumerate_icvs", enumerate_icvs);
    resolveSym(dlHandle, "ompd_get_icv_from_scope", get_icv_from_scope);
    resolveSym(dlHandle, "ompd_get_icv_string_from_scope", get_icv_string_from_scope);
}

int OmpTeamInfo::totalThreadCount() const {
    int total = threads.size();
    for (const auto& child : nestedTeams) {
        total += child.totalThreadCount();
    }
    return total;
}

int OmpTeamInfo::totalBarrierWaitingCount() const {
    int total = barrierWaitingCount();
    for (const auto& child : nestedTeams) {
        total += child.totalBarrierWaitingCount();
    }
    return total;
}

int OmpTeamInfo::maxNestingDepth() const {
    int depth = parallelLevel;
    for (const auto& child : nestedTeams) {
        depth = (std::max)(depth, child.maxNestingDepth());
    }
    return depth;
}

const OmpTeamInfo* OmpTeamInfo::findTeamById(uint64_t id) const {
    if (teamId == id) return this;
    for (const auto& child : nestedTeams) {
        if (const OmpTeamInfo* found = child.findTeamById(id)) return found;
    }
    return nullptr;
}

int OmpdSnapshot::maxParallelDepth() const {
    int depth = 0;
    for (const auto& reg : regions) {
        for (const auto& team : reg.teams) {
            depth = (std::max)(depth, team.maxNestingDepth());
        }
    }
    return depth;
}

QVector<OmpIcvEntry> OmpdSnapshot::icvsForScope(OmpIcvScope scope) const {
    QVector<OmpIcvEntry> out;
    for (const auto& entry : icvs) {
        if (entry.scope == scope) out.append(entry);
    }
    return out;
}

QVector<OmpIcvEntry> OmpdSnapshot::icvsForEntity(OmpIcvScope scope, uint64_t entityId) const {
    QVector<OmpIcvEntry> out;
    for (const auto& entry : icvs) {
        if (entry.scope == scope && entry.scopeEntityId == entityId) out.append(entry);
    }
    return out;
}

QStringList OmpdInspector::trackedIcvNames() {
    return {
        QStringLiteral("nthreads-var"),
        QStringLiteral("dyn-var"),
        QStringLiteral("nest-var"),
        QStringLiteral("max-active-levels-var"),
        QStringLiteral("run-sched-var"),
        QStringLiteral("bind-var"),
        QStringLiteral("place-partition-var"),
    };
}

QString OmpdInspector::icvScopeName(OmpIcvScope scope) {
    switch (scope) {
        case OmpIcvScope::Global: return QStringLiteral("Global");
        case OmpIcvScope::Parallel: return QStringLiteral("Parallel");
        case OmpIcvScope::Task: return QStringLiteral("Task");
        case OmpIcvScope::Thread: return QStringLiteral("Thread");
    }
    return QStringLiteral("Global");
}

OmpIcvScope OmpdInspector::parseIcvScope(const QString& text) {
    const QString low = text.trimmed().toLower();
    if (low == QStringLiteral("parallel") || low == QStringLiteral("team")) return OmpIcvScope::Parallel;
    if (low == QStringLiteral("task") || low == QStringLiteral("implicit_task") || low == QStringLiteral("implicit-task")) {
        return OmpIcvScope::Task;
    }
    if (low == QStringLiteral("thread")) return OmpIcvScope::Thread;
    return OmpIcvScope::Global;
}

OmpdSnapshot OmpdInspector::inspectFromOmpdAddressSpace(const OmpdTargetContext& ctx) const {
    if (!hasFullOmpdTraversal()) {
        OmpdSnapshot fallbackSnap = inspectFromDebuggerThreads(ctx.threads, ctx.perThreadStacks, false, {});
        if (fallbackSnap.hasOpenmpRuntime) {
            fallbackSnap.statusMessage =
                QStringLiteral("OMPD handle traversal unavailable; using stack heuristics");
        }
        return fallbackSnap;
    }

    OmpdSnapshot snap;
    const OmpdFunctionTable& abi = ompdAbi();
    snap.ompdLibraryLoaded = isOmpdLibraryAvailable();
    snap.ompdApiVersion = ompdApiVersion();
    snap.backendMode = snap.ompdLibraryLoaded ? QStringLiteral("libompd") : QStringLiteral("gdb-fallback");
    snap.libraryPath = loadedLibraryPath();

    bool initializedOmpd = false;
    if (ctx.useCallbacks && abi.initialize) {
        const ompd_word_t reqVer = (snap.ompdApiVersion > 0)
                                       ? static_cast<ompd_word_t>(snap.ompdApiVersion)
                                       : kOmpdApiVersion50;
        const ompd_rc_t initRc = abi.initialize(reqVer, &ctx.callbacks);
        if (initRc != ompd_rc_ok) {
            snap.statusMessage = QStringLiteral("ompd_initialize failed (rc=%1)").arg(static_cast<int>(initRc));
            return snap;
        }
        initializedOmpd = true;
    }
    const auto finalizeOmpdGuard = qScopeGuard([&]() {
        if (initializedOmpd && abi.finalize) (void)abi.finalize();
    });

    ompd_address_space_handle_t* aspace = nullptr;
    const ompd_rc_t procRc = abi.process_initialize(ctx.addressSpaceContext, &aspace);
    if (procRc != ompd_rc_ok || !aspace) {
        snap.statusMessage = QStringLiteral("ompd_process_initialize failed (rc=%1)").arg(static_cast<int>(procRc));
        return snap;
    }
    const auto relAspace = qScopeGuard([&]() {
        if (aspace && abi.rel_address_space_handle) (void)abi.rel_address_space_handle(aspace);
    });

    snap.hasOpenmpRuntime = true;
    snap.statusMessage = availabilitySummary();

    // 1. Enumerate ICV catalog from the address-space handle.
    QVector<EnumeratedIcv> allIcvs;
    QVector<EnumeratedIcv> trackedIcvs;
    if (abi.hasIcvQuerySymbols()) {
        ompd_icv_id_t current = kOmpdIcvUndefined;
        int more = 1;
        for (int iter = 0; iter < kMaxIcvEnumIterations && more != 0; ++iter) {
            ompd_icv_id_t nextId = kOmpdIcvUndefined;
            const char* nextName = nullptr;
            ompd_scope_t nextScope = ompd_scope_global;
            int nextMore = 0;
            const ompd_rc_t rc = abi.enumerate_icvs(aspace, current, &nextId, &nextName, &nextScope, &nextMore);
            if (rc != ompd_rc_ok || !nextName) break;
            EnumeratedIcv desc;
            desc.id = nextId;
            desc.name = QString::fromUtf8(nextName);
            desc.rawScope = nextScope;
            desc.uiScope = mapRawScope(nextScope);
            allIcvs.append(desc);
            if (isTrackedIcvName(desc.name)) trackedIcvs.append(desc);
            if (nextId == current) break;
            current = nextId;
            more = nextMore;
        }
    }

    auto appendTrackedIcvsForScope = [&](void* handle,
                                         OmpIcvScope targetScope,
                                         uint64_t entityId,
                                         const QString& entityLabel,
                                         QVector<OmpIcvEntry>* entityBucket) {
        if (!handle || !abi.hasIcvQuerySymbols()) return;
        QSet<QString> seenAtEntity;
        for (const EnumeratedIcv& desc : std::as_const(trackedIcvs)) {
            if (desc.uiScope != targetScope) continue;
            if (seenAtEntity.contains(desc.name)) continue;
            QString val;
            bool isStr = false;
            if (!queryIcvFromHandle(abi, ctx, handle, desc.rawScope, desc, &val, &isStr)) continue;
            seenAtEntity.insert(desc.name);
            OmpIcvEntry entry;
            entry.name = desc.name;
            entry.scope = targetScope;
            entry.value = val;
            entry.scopeEntityId = entityId;
            entry.scopeEntityLabel = entityLabel;
            entry.isStringValue = isStr;
            snap.icvs.append(entry);
            if (entityBucket) entityBucket->append(entry);
        }
    };

    // Query Global / address-space ICVs once per process.
    appendTrackedIcvsForScope(aspace, OmpIcvScope::Global, 0, QStringLiteral("Global"), nullptr);

    // Canonical handle registries so multiple threads sharing a parallel team or task unify cleanly.
    struct CanonicalParallel {
        uint64_t teamId = 0;
        ompd_parallel_handle_t* handle = nullptr;
        OmpTeamInfo info;
    };
    struct CanonicalTask {
        uint64_t taskId = 0;
        ompd_task_handle_t* handle = nullptr;
        OmpTaskInfo info;
    };

    QVector<CanonicalParallel> parallels;
    QVector<CanonicalTask> tasks;
    const auto relHandlesGuard = qScopeGuard([&]() {
        for (const auto& p : std::as_const(parallels)) {
            if (p.handle && abi.rel_parallel_handle) (void)abi.rel_parallel_handle(p.handle);
        }
        for (const auto& t : std::as_const(tasks)) {
            if (t.handle && abi.rel_task_handle) (void)abi.rel_task_handle(t.handle);
        }
    });

    auto findOrRegisterParallel = [&](ompd_parallel_handle_t* ownedHandle, bool* outIsNew = nullptr) -> int {
        if (!ownedHandle) return -1;
        for (int idx = 0; idx < parallels.size(); ++idx) {
            int cmp = 1;
            const bool equal = abi.parallel_handle_compare
                                   ? (abi.parallel_handle_compare(parallels[idx].handle, ownedHandle, &cmp) == ompd_rc_ok && cmp == 0)
                                   : (parallels[idx].handle == ownedHandle);
            if (equal) {
                if (ownedHandle != parallels[idx].handle && abi.rel_parallel_handle) {
                    (void)abi.rel_parallel_handle(ownedHandle);
                }
                if (outIsNew) *outIsNew = false;
                return idx;
            }
        }
        CanonicalParallel cp;
        cp.teamId = static_cast<uint64_t>(parallels.size() + 1);
        cp.handle = ownedHandle;
        cp.info.teamId = cp.teamId;
        cp.info.regionName = QStringLiteral("Parallel Region #%1").arg(cp.teamId);
        parallels.append(std::move(cp));
        if (outIsNew) *outIsNew = true;
        return parallels.size() - 1;
    };

    auto findOrRegisterTask = [&](ompd_task_handle_t* ownedHandle, bool* outIsNew = nullptr) -> int {
        if (!ownedHandle) return -1;
        for (int idx = 0; idx < tasks.size(); ++idx) {
            int cmp = 1;
            const bool equal = abi.task_handle_compare
                                   ? (abi.task_handle_compare(tasks[idx].handle, ownedHandle, &cmp) == ompd_rc_ok && cmp == 0)
                                   : (tasks[idx].handle == ownedHandle);
            if (equal) {
                if (ownedHandle != tasks[idx].handle && abi.rel_task_handle) {
                    (void)abi.rel_task_handle(ownedHandle);
                }
                if (outIsNew) *outIsNew = false;
                return idx;
            }
        }
        CanonicalTask ct;
        ct.taskId = static_cast<uint64_t>(tasks.size() + 1);
        ct.handle = ownedHandle;
        ct.info.taskId = ct.taskId;
        tasks.append(std::move(ct));
        if (outIsNew) *outIsNew = true;
        return tasks.size() - 1;
    };

    // Recursively registers a task and walks its generating & scheduling task lineage.
    std::function<uint64_t(ompd_task_handle_t*, int, const QString&, int)> traverseTask =
        [&](ompd_task_handle_t* ownedTask, int ompTid, const QString& defaultState, int depth) -> uint64_t {
        if (!ownedTask || depth >= kMaxTaskLineageDepth) {
            if (ownedTask && abi.rel_task_handle) (void)abi.rel_task_handle(ownedTask);
            return 0;
        }
        bool isNew = false;
        const int idx = findOrRegisterTask(ownedTask, &isNew);
        if (idx < 0) return 0;
        const uint64_t taskId = tasks[idx].taskId;
        if (!isNew) return taskId;

        ompd_task_handle_t* canonHandle = tasks[idx].handle;
        tasks[idx].info.ompThreadNum = ompTid;
        tasks[idx].info.state = defaultState;

        if (abi.get_task_function) {
            ompd_address_t entry = {0, 0};
            if (abi.get_task_function(canonHandle, &entry) == ompd_rc_ok) {
                tasks[idx].info.entryAddress = entry.address;
                const QString sym = ctx.symbolNameByAddress.value(entry.address);
                tasks[idx].info.label = sym.isEmpty()
                                            ? QStringLiteral("omp task @0x%1").arg(entry.address, 0, 16)
                                            : sym;
            }
        }
        if (tasks[idx].info.label.isEmpty()) {
            tasks[idx].info.label = QStringLiteral("omp task #%1").arg(taskId);
        }

        if (abi.get_task_frame) {
            ompd_frame_info_t exitFrame = {{0, 0}, 0};
            ompd_frame_info_t enterFrame = {{0, 0}, 0};
            if (abi.get_task_frame(canonHandle, &exitFrame, &enterFrame) == ompd_rc_ok) {
                tasks[idx].info.exitFrameAddress = exitFrame.frame_address.address;
                tasks[idx].info.enterFrameAddress = enterFrame.frame_address.address;
                if (tasks[idx].info.enterFrameAddress != 0ULL) {
                    const QString frameSym = ctx.symbolNameByAddress.value(tasks[idx].info.enterFrameAddress);
                    tasks[idx].info.creationBacktrace.append(OmpTaskFrame{
                        frameSym.isEmpty()
                            ? QStringLiteral("task_enter_frame@0x%1").arg(tasks[idx].info.enterFrameAddress, 0, 16)
                            : frameSym,
                        QString(), 0, tasks[idx].info.enterFrameAddress});
                }
            }
        }

        ompd_word_t implicitFlag = 0;
        if (queryWordIcvByName(abi, canonHandle, OmpIcvScope::Task, allIcvs,
                               {QStringLiteral("implicit-task-var"), QStringLiteral("ompd-implicit-task-var"),
                                QStringLiteral("ompd-implicit-var")},
                               &implicitFlag)) {
            tasks[idx].info.isImplicit = (implicitFlag != 0);
        }

        if (abi.get_task_parallel_handle) {
            ompd_parallel_handle_t* taskPar = nullptr;
            if (abi.get_task_parallel_handle(canonHandle, &taskPar) == ompd_rc_ok && taskPar) {
                const int pIdx = findOrRegisterParallel(taskPar);
                if (pIdx >= 0) tasks[idx].info.teamId = parallels[pIdx].teamId;
            }
        }

        appendTrackedIcvsForScope(canonHandle, OmpIcvScope::Task, taskId,
                                  QStringLiteral("Task #%1 (%2)").arg(taskId).arg(tasks[idx].info.label),
                                  &tasks[idx].info.icvs);

        // Traverse generating task lineage (`ompd_get_generating_task_handle`).
        if (abi.get_generating_task_handle) {
            ompd_task_handle_t* genHandle = nullptr;
            if (abi.get_generating_task_handle(canonHandle, &genHandle) == ompd_rc_ok && genHandle) {
                int cmp = 1;
                const bool same = abi.task_handle_compare
                                      ? (abi.task_handle_compare(canonHandle, genHandle, &cmp) == ompd_rc_ok && cmp == 0)
                                      : (canonHandle == genHandle);
                if (same) {
                    if (genHandle != canonHandle && abi.rel_task_handle) (void)abi.rel_task_handle(genHandle);
                } else {
                    const uint64_t genId = traverseTask(genHandle, ompTid, QStringLiteral("generating"), depth + 1);
                    tasks[idx].info.generatingTaskId = genId;
                    tasks[idx].info.parentTaskId = genId;
                }
            }
        }

        // Traverse scheduling task lineage (`ompd_get_scheduling_task_handle`).
        if (abi.get_scheduling_task_handle) {
            ompd_task_handle_t* schedHandle = nullptr;
            if (abi.get_scheduling_task_handle(canonHandle, &schedHandle) == ompd_rc_ok && schedHandle) {
                int cmp = 1;
                const bool same = abi.task_handle_compare
                                      ? (abi.task_handle_compare(canonHandle, schedHandle, &cmp) == ompd_rc_ok && cmp == 0)
                                      : (canonHandle == schedHandle);
                if (same) {
                    if (schedHandle != canonHandle && abi.rel_task_handle) (void)abi.rel_task_handle(schedHandle);
                } else {
                    const uint64_t schedId = traverseTask(schedHandle, ompTid, QStringLiteral("suspended"), depth + 1);
                    tasks[idx].info.schedulingTaskId = schedId;
                }
            }
        }

        return taskId;
    };

    // 2. Traverse each thread handle -> enclosing parallel chain -> task handles -> Thread/Parallel/Task ICVs.
    for (const ThreadEntry& th : ctx.threads) {
        const qint64 osTid = extractOsTid(th);
        ompd_thread_handle_t* threadHandle = nullptr;
        ompd_rc_t thRc = abi.get_thread_handle(aspace, kOmpdThreadIdLwp, sizeof(osTid), &osTid, &threadHandle);
        if (thRc != ompd_rc_ok || !threadHandle) {
            const uint64_t fallbackId = static_cast<uint64_t>(osTid);
            thRc = abi.get_thread_handle(aspace, kOmpdThreadIdPthread, sizeof(fallbackId), &fallbackId, &threadHandle);
        }
        if (thRc != ompd_rc_ok || !threadHandle) continue;

        const auto relThread = qScopeGuard([&]() {
            if (threadHandle && abi.rel_thread_handle) (void)abi.rel_thread_handle(threadHandle);
        });

        // Walk enclosing parallel chain from innermost (`ompd_get_curr_parallel_handle`) outward via
        // `ompd_get_enclosing_parallel_handle`.
        QVector<int> innerToOuterIndices;
        ompd_parallel_handle_t* currPar = nullptr;
        if (abi.get_curr_parallel_handle(threadHandle, &currPar) == ompd_rc_ok && currPar) {
            ompd_parallel_handle_t* cursorOwned = currPar;
            for (int depth = 0; depth < kMaxParallelNestingDepth && cursorOwned != nullptr; ++depth) {
                bool isNewPar = false;
                ompd_parallel_handle_t* toRegister = cursorOwned;
                cursorOwned = nullptr;
                const int pIdx = findOrRegisterParallel(toRegister, &isNewPar);
                if (pIdx < 0) break;
                if (innerToOuterIndices.contains(pIdx)) break;
                innerToOuterIndices.append(pIdx);
                if (depth + 1 >= kMaxParallelNestingDepth) break;

                ompd_parallel_handle_t* enclosing = nullptr;
                const ompd_rc_t encRc = abi.get_enclosing_parallel_handle(parallels[pIdx].handle, &enclosing);
                if (encRc != ompd_rc_ok || !enclosing) break;
                cursorOwned = enclosing;
            }
            if (cursorOwned && abi.rel_parallel_handle) (void)abi.rel_parallel_handle(cursorOwned);
        }
        if (innerToOuterIndices.isEmpty()) continue;

        // Reverse to outermost (Level 1) -> innermost (Level K) and wire parentTeamId + Parallel ICVs.
        QVector<int> outerToInner = innerToOuterIndices;
        std::reverse(outerToInner.begin(), outerToInner.end());

        const QVector<StackFrameEntry> frames = ctx.perThreadStacks.value(th.threadId);
        QVector<uint64_t> enclosingIds;
        enclosingIds.reserve(outerToInner.size());
        for (int lvlIdx = 0; lvlIdx < outerToInner.size(); ++lvlIdx) {
            const int pIdx = outerToInner[lvlIdx];
            const int level = lvlIdx + 1;
            const uint64_t parentId = (lvlIdx == 0) ? 0ULL : parallels[outerToInner[lvlIdx - 1]].teamId;
            parallels[pIdx].info.parallelLevel = level;
            parallels[pIdx].info.parentTeamId = parentId;
            enclosingIds.append(parallels[pIdx].teamId);

            if (parallels[pIdx].info.icvs.isEmpty()) {
                appendTrackedIcvsForScope(
                    parallels[pIdx].handle, OmpIcvScope::Parallel, parallels[pIdx].teamId,
                    QStringLiteral("Team #%1 (Level %2)").arg(parallels[pIdx].teamId).arg(level),
                    &parallels[pIdx].info.icvs);
            }
        }

        const int innermostIdx = outerToInner.last();

        OmpThreadInfo tInfo;
        tInfo.debuggerThreadId = th.threadId;
        tInfo.osTid = osTid;
        tInfo.teamId = parallels[innermostIdx].info.teamId;
        tInfo.parallelLevel = parallels[innermostIdx].info.parallelLevel;
        tInfo.enclosingTeamIds = enclosingIds;

        ompd_task_handle_t* currTask = nullptr;
        const bool hasCurrTask = (abi.get_curr_task_handle(threadHandle, &currTask) == ompd_rc_ok && currTask);

        ompd_word_t ompTidVal = -1;
        bool resolvedOmpTid = queryWordIcvByName(
            abi, threadHandle, OmpIcvScope::Thread, allIcvs,
            {QStringLiteral("thread-num-var"), QStringLiteral("ompd-thread-num-var")}, &ompTidVal);
        if (!resolvedOmpTid && hasCurrTask) {
            resolvedOmpTid = queryWordIcvByName(
                abi, currTask, OmpIcvScope::Task, allIcvs,
                {QStringLiteral("thread-num-var"), QStringLiteral("ompd-thread-num-var")}, &ompTidVal);
        }
        tInfo.ompThreadNum = (resolvedOmpTid && ompTidVal >= 0)
                                 ? static_cast<int>(ompTidVal)
                                 : parallels[innermostIdx].info.threads.size();
        tInfo.isMaster = (tInfo.ompThreadNum == 0);

        pickFirstUserFrame(frames, tInfo);
        if (tInfo.activeFunction.isEmpty()) tInfo.activeFunction = th.topFrameSummary;

        if (parallels[innermostIdx].info.sourceLocation.isEmpty()) {
            parallels[innermostIdx].info.sourceLocation = formatTeamLoc(tInfo.sourceFile, tInfo.sourceLine);
        }
        if (parallels[innermostIdx].info.regionName.startsWith(QStringLiteral("Parallel Region #")) &&
            !tInfo.activeFunction.isEmpty()) {
            parallels[innermostIdx].info.regionName = tInfo.activeFunction;
        }

        if (abi.get_state) {
            ompd_word_t state = 0;
            ompd_wait_id_t waitId = 0;
            if (abi.get_state(threadHandle, &state, &waitId) == ompd_rc_ok) {
                tInfo.barrierState = classifyOmptState(state, &tInfo.barrierLabel);
            }
        }
        if (tInfo.barrierState == OmpBarrierState::None && !frames.isEmpty()) {
            tInfo.barrierState = classifyBarrierFromFrames(frames, &tInfo.barrierLabel);
        }

        appendTrackedIcvsForScope(
            threadHandle, OmpIcvScope::Thread, static_cast<uint64_t>(th.threadId),
            QStringLiteral("OMP Thread #%1 (GDB #%2)").arg(tInfo.ompThreadNum).arg(th.threadId),
            &tInfo.icvs);

        // Traverse current task handle -> generating & scheduling task handles (may append to `parallels`).
        if (hasCurrTask) {
            const QString taskState = (tInfo.barrierState == OmpBarrierState::Taskwait)
                                          ? QStringLiteral("suspended")
                                          : QStringLiteral("executing");
            tInfo.activeTaskId = traverseTask(currTask, tInfo.ompThreadNum, taskState, 0);
        }

        // Re-index `parallels` after `traverseTask` to avoid dangling references across vector reallocation.
        parallels[innermostIdx].info.threads.append(std::move(tInfo));
    }

    // 3. Assemble nested team hierarchy (Level 1 roots -> nestedTeams children).
    QHash<uint64_t, OmpTeamInfo> teamMap;
    QHash<uint64_t, QVector<uint64_t>> childrenByParent;
    QVector<uint64_t> rootIds;
    for (const auto& cp : std::as_const(parallels)) {
        teamMap.insert(cp.teamId, cp.info);
        if (cp.info.parentTeamId == 0ULL) {
            rootIds.append(cp.teamId);
        } else {
            childrenByParent[cp.info.parentTeamId].append(cp.teamId);
        }
    }

    std::function<OmpTeamInfo(uint64_t)> buildTeamSubtree = [&](uint64_t teamId) -> OmpTeamInfo {
        OmpTeamInfo node = teamMap.value(teamId);
        QVector<uint64_t> childIds = childrenByParent.value(teamId);
        std::sort(childIds.begin(), childIds.end());
        for (uint64_t cid : std::as_const(childIds)) {
            node.nestedTeams.append(buildTeamSubtree(cid));
        }
        return node;
    };

    std::sort(rootIds.begin(), rootIds.end());
    uint64_t nextRegionId = 1;
    for (uint64_t rootId : std::as_const(rootIds)) {
        OmpTeamInfo rootTeam = buildTeamSubtree(rootId);
        OmpParallelRegion reg;
        reg.regionId = nextRegionId++;
        reg.name = rootTeam.regionName;
        reg.location = rootTeam.sourceLocation;
        reg.teams.append(std::move(rootTeam));
        snap.regions.append(std::move(reg));
    }

    for (const auto& ct : std::as_const(tasks)) {
        snap.tasks.append(ct.info);
    }

    return snap;
}

}  // namespace gridlock::core::hpc
