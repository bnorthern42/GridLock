/**
 * @file OmpdInspector.cpp
 * @brief Implementation of RAII libompd.so loading, OpenMP runtime frame collapsing, and region/task/barrier inspection.
 */

#include "OmpdInspector.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <cstdint>

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>

namespace gridlock::core::hpc {

namespace {

// OpenMP 5.0 OMPD C ABI: ompd_rc_t ompd_get_api_version(ompd_word_t* version);
using OmpdGetApiVersionFn = int (*)(int64_t*);

bool isOutlinedUserOmpFunction(const QString& fn) {
    // Compiler-generated user region entry functions (e.g. `stencil_omp._omp_fn.0`, `.omp_outlined.`).
    return fn.contains(QStringLiteral("._omp_fn")) || fn.contains(QStringLiteral(".omp_outlined")) ||
           fn.contains(QStringLiteral("_omp_task"));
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

OmpBarrierState parseBarrierStateString(const QString& s) {
    const QString low = s.trimmed().toLower();
    if (low.contains(QStringLiteral("explicit"))) return OmpBarrierState::ExplicitBarrier;
    if (low.contains(QStringLiteral("implicit"))) return OmpBarrierState::ImplicitBarrier;
    if (low.contains(QStringLiteral("reduct"))) return OmpBarrierState::ReductionWait;
    if (low.contains(QStringLiteral("taskwait"))) return OmpBarrierState::Taskwait;
    if (low.contains(QStringLiteral("barrier"))) return OmpBarrierState::ExplicitBarrier;
    return OmpBarrierState::None;
}

}  // namespace

int OmpTeamInfo::barrierWaitingCount() const {
    int count = 0;
    for (const auto& th : threads) {
        if (th.barrierState != OmpBarrierState::None) ++count;
    }
    return count;
}

int OmpdSnapshot::totalOmpThreads() const {
    int total = 0;
    for (const auto& reg : regions) {
        for (const auto& team : reg.teams) {
            total += team.threads.size();
        }
    }
    return total;
}

int OmpdSnapshot::totalBarrierWaiters() const {
    int total = 0;
    for (const auto& reg : regions) {
        for (const auto& team : reg.teams) {
            total += team.barrierWaitingCount();
        }
    }
    return total;
}

OmpdLibraryHandle::~OmpdLibraryHandle() {
    unload();
}

OmpdLibraryHandle::OmpdLibraryHandle(OmpdLibraryHandle&& other) noexcept
    : m_handle(other.m_handle),
      m_loadedPath(std::move(other.m_loadedPath)),
      m_apiVersion(other.m_apiVersion),
      m_lastError(std::move(other.m_lastError)) {
    other.m_handle = nullptr;
    other.m_apiVersion = 0;
}

OmpdLibraryHandle& OmpdLibraryHandle::operator=(OmpdLibraryHandle&& other) noexcept {
    if (this != &other) {
        unload();
        m_handle = other.m_handle;
        m_loadedPath = std::move(other.m_loadedPath);
        m_apiVersion = other.m_apiVersion;
        m_lastError = std::move(other.m_lastError);
        other.m_handle = nullptr;
        other.m_apiVersion = 0;
    }
    return *this;
}

bool OmpdLibraryHandle::tryLoad(const QString& customPath) {
    unload();
    QStringList candidates;
    if (!customPath.trimmed().isEmpty()) {
        candidates << customPath.trimmed();
    } else {
        candidates << QStringLiteral("libompd.so")
                   << QStringLiteral("libompd.so.0")
                   << QStringLiteral("/usr/lib64/libompd.so")
                   << QStringLiteral("/usr/lib64/llvm/lib/libompd.so")
                   << QStringLiteral("/usr/lib/x86_64-linux-gnu/libompd.so");
    }

    for (const QString& cand : candidates) {
        const QByteArray pathUtf8 = cand.toUtf8();
        void* h = dlopen(pathUtf8.constData(), RTLD_LAZY | RTLD_LOCAL);
        if (!h) {
            const char* err = dlerror();
            if (err) m_lastError = QString::fromUtf8(err);
            continue;
        }
        // Verify at least one canonical OpenMP 5.0 OMPD entry symbol exists.
        void* initSym = dlsym(h, "ompd_initialize");
        void* verSym = dlsym(h, "ompd_get_api_version");
        if (!initSym && !verSym) {
            dlclose(h);
            m_lastError = QStringLiteral("Shared library '%1' does not export OMPD symbols.").arg(cand);
            continue;
        }
        m_handle = h;
        m_loadedPath = cand;
        m_lastError.clear();
        if (verSym) {
            auto getVer = reinterpret_cast<OmpdGetApiVersionFn>(verSym);
            int64_t ver = 0;
            if (getVer(&ver) == 0 && ver >= 0) {
                m_apiVersion = static_cast<uint64_t>(ver);
            }
        }
        return true;
    }
    return false;
}

void OmpdLibraryHandle::unload() {
    if (m_handle) {
        dlclose(m_handle);
        m_handle = nullptr;
    }
    m_loadedPath.clear();
    m_apiVersion = 0;
}

OmpdInspector::OmpdInspector(const QString& customLibraryPath) {
    (void)m_library.tryLoad(customLibraryPath);
}

QString OmpdInspector::availabilitySummary() const {
    if (m_library.isLoaded()) {
        return QStringLiteral("libompd active (%1, API %2)")
            .arg(m_library.loadedPath())
            .arg(m_library.apiVersion());
    }
    return QStringLiteral("GDB/LLDB symbol fallback (libompd.so unavailable)");
}

bool OmpdInspector::isOpenMpRuntimeFrame(const QString& functionName) {
    const QString fn = functionName.trimmed();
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

bool OmpdInspector::hasOpenMpLibrary(const QStringList& loadedLibraries) {
    static const QRegularExpression kOmpLibRe(
        QStringLiteral("(?:^|[/\\\\])lib(?:gomp|omp|iomp5)(?:[-.\\d]*)?\\.(?:so|dylib|dll)(?:\\.[\\d.]+)?$"),
        QRegularExpression::CaseInsensitiveOption);
    for (const QString& lib : loadedLibraries) {
        const QString trimmed = lib.trimmed();
        if (trimmed.isEmpty()) continue;
        if (kOmpLibRe.match(trimmed).hasMatch()) return true;
    }
    return false;
}

bool OmpdInspector::detectOpenMpRuntimeForTarget(const QString& binaryPath, qint64 pid) {
    if (pid > 0) {
        QFile mapsFile(QStringLiteral("/proc/%1/maps").arg(pid));
        if (mapsFile.open(QIODevice::ReadOnly)) {
            const QByteArray raw = mapsFile.readAll();
            const QList<QByteArray> lines = raw.split('\n');
            QStringList mappedPaths;
            for (const QByteArray& line : lines) {
                const int slashIdx = line.indexOf('/');
                if (slashIdx < 0) continue;
                QString path = QString::fromUtf8(line.mid(slashIdx)).trimmed();
                if (path.endsWith(QStringLiteral(" (deleted)"))) {
                    path.chop(10);
                }
                if (!path.isEmpty()) mappedPaths.append(path);
            }
            return hasOpenMpLibrary(mappedPaths);
        }
    }
    if (!binaryPath.isEmpty()) {
        QFile bin(binaryPath);
        if (bin.open(QIODevice::ReadOnly)) {
            const qint64 maxScan = std::min<qint64>(bin.size(), 16 * 1024 * 1024);
            const QByteArray data = bin.read(maxScan);
            if (data.size() >= 4 && data.startsWith("\x7f""ELF")) {
                if (data.contains("libgomp.so") || data.contains("libomp.so") ||
                    data.contains("libomp-") || data.contains("libiomp5.so")) {
                    return true;
                }
            }
        }
    }
    return false;
}

OmpdSnapshot OmpdInspector::inspectFromDebuggerThreads(
    const QVector<ThreadEntry>& threads,
    const QHash<int, QVector<StackFrameEntry>>& perThreadStacks,
    bool targetHasOpenMpRuntime,
    const QStringList& loadedLibraries) const {
    OmpdSnapshot snap;
    snap.ompdLibraryLoaded = m_library.isLoaded();
    snap.ompdApiVersion = m_library.apiVersion();
    snap.backendMode = m_library.isLoaded() ? QStringLiteral("libompd") : QStringLiteral("gdb-fallback");
    snap.libraryPath = m_library.loadedPath();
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

    // Group threads into logical parallel regions by their outermost outlined OpenMP function or default team.
    QHash<QString, OmpTeamInfo> teamsByRegion;
    uint64_t nextTaskId = 1;

    for (int i = 0; i < threads.size(); ++i) {
        const ThreadEntry& th = threads.at(i);
        const QVector<StackFrameEntry> frames = perThreadStacks.value(th.threadId);

        QString regionKey = QStringLiteral("Parallel Region #1");
        QString regionLoc;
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
            if (isOutlinedUserOmpFunction(fr.function)) {
                regionKey = fr.function;
                const QString base = fr.file.isEmpty() ? QString() : QFileInfo(fr.file).fileName();
                regionLoc = (!base.isEmpty() && fr.line > 0) ? QStringLiteral("%1:%2").arg(base).arg(fr.line) : base;
            }
        }

        OmpTeamInfo& team = teamsByRegion[regionKey];
        if (team.teamId == 0) {
            team.teamId = static_cast<uint64_t>(teamsByRegion.size());
            team.parallelLevel = 1;
            team.regionName = regionKey;
            team.sourceLocation = regionLoc;
        }

        OmpThreadInfo info;
        info.debuggerThreadId = th.threadId;
        info.osTid = parseOsTidFromThread(th);
        info.ompThreadNum = team.threads.size();
        info.teamId = team.teamId;
        info.parallelLevel = 1;
        info.isMaster = (info.ompThreadNum == 0);
        info.barrierState = classifyBarrierFromFrames(frames, &info.barrierLabel);
        (void)firstUserFrameLocation(frames, &info.activeFunction, &info.sourceFile, &info.sourceLine, &info.pcAddress);
        if (info.activeFunction.isEmpty()) info.activeFunction = th.topFrameSummary;

        if (inTask) {
            OmpTaskInfo task;
            task.taskId = nextTaskId++;
            task.parentTaskId = 0;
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

    QVector<OmpTeamInfo> orderedTeams;
    orderedTeams.reserve(teamsByRegion.size());
    for (auto it = teamsByRegion.constBegin(); it != teamsByRegion.constEnd(); ++it) {
        orderedTeams.append(it.value());
    }
    std::sort(orderedTeams.begin(), orderedTeams.end(),
              [](const OmpTeamInfo& a, const OmpTeamInfo& b) { return a.teamId < b.teamId; });
    uint64_t nextRegId = 1;
    for (const OmpTeamInfo& team : orderedTeams) {
        OmpParallelRegion reg;
        reg.regionId = nextRegId++;
        reg.name = team.regionName;
        reg.location = team.sourceLocation;
        reg.teams.append(team);
        snap.regions.append(std::move(reg));
    }
    return snap;
}

OmpdSnapshot OmpdInspector::parseStructuredOmpdJson(const QByteArray& jsonUtf8, bool ompdLoaded) {
    OmpdSnapshot snap;
    snap.ompdLibraryLoaded = ompdLoaded;
    snap.backendMode = ompdLoaded ? QStringLiteral("libompd") : QStringLiteral("gdb-fallback");

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonUtf8, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        snap.statusMessage = QStringLiteral("Invalid OMPD JSON payload: %1").arg(err.errorString());
        return snap;
    }

    const QJsonObject root = doc.object();
    snap.ompdApiVersion = static_cast<uint64_t>(root.value(QStringLiteral("api_version")).toInteger(0));
    snap.statusMessage = root.value(QStringLiteral("status")).toString(
        ompdLoaded ? QStringLiteral("libompd active") : QStringLiteral("GDB/LLDB symbol fallback"));

    for (const QJsonValue& rv : root.value(QStringLiteral("regions")).toArray()) {
        const QJsonObject ro = rv.toObject();
        OmpParallelRegion reg;
        reg.regionId = static_cast<uint64_t>(ro.value(QStringLiteral("id")).toInteger(1));
        reg.name = ro.value(QStringLiteral("name")).toString(QStringLiteral("Parallel Region"));
        reg.location = ro.value(QStringLiteral("location")).toString();
        for (const QJsonValue& tv : ro.value(QStringLiteral("teams")).toArray()) {
            const QJsonObject to = tv.toObject();
            OmpTeamInfo team;
            team.teamId = static_cast<uint64_t>(to.value(QStringLiteral("team_id")).toInteger(1));
            team.parallelLevel = to.value(QStringLiteral("parallel_level")).toInt(1);
            team.regionName = to.value(QStringLiteral("region_name")).toString(reg.name);
            team.sourceLocation = to.value(QStringLiteral("location")).toString(reg.location);
            for (const QJsonValue& thv : to.value(QStringLiteral("threads")).toArray()) {
                const QJsonObject tho = thv.toObject();
                OmpThreadInfo th;
                th.debuggerThreadId = tho.value(QStringLiteral("debugger_tid")).toInt(1);
                th.osTid = static_cast<qint64>(tho.value(QStringLiteral("os_tid")).toInteger(th.debuggerThreadId));
                th.ompThreadNum = tho.value(QStringLiteral("omp_thread_num")).toInt(0);
                th.teamId = team.teamId;
                th.parallelLevel = team.parallelLevel;
                th.isMaster = tho.value(QStringLiteral("is_master")).toBool(th.ompThreadNum == 0);
                th.barrierLabel = tho.value(QStringLiteral("barrier")).toString();
                th.barrierState = parseBarrierStateString(th.barrierLabel);
                th.activeFunction = tho.value(QStringLiteral("function")).toString();
                th.sourceFile = tho.value(QStringLiteral("file")).toString();
                th.sourceLine = tho.value(QStringLiteral("line")).toInt(0);
                th.pcAddress = tho.value(QStringLiteral("address")).toString().toULongLong(nullptr, 0);
                th.activeTaskId = static_cast<uint64_t>(tho.value(QStringLiteral("task_id")).toInteger(0));
                team.threads.append(std::move(th));
            }
            reg.teams.append(std::move(team));
        }
        snap.regions.append(std::move(reg));
    }

    for (const QJsonValue& tkv : root.value(QStringLiteral("tasks")).toArray()) {
        const QJsonObject tko = tkv.toObject();
        OmpTaskInfo task;
        task.taskId = static_cast<uint64_t>(tko.value(QStringLiteral("task_id")).toInteger(0));
        task.parentTaskId = static_cast<uint64_t>(tko.value(QStringLiteral("parent_task_id")).toInteger(0));
        task.ompThreadNum = tko.value(QStringLiteral("omp_thread_num")).toInt(-1);
        task.state = tko.value(QStringLiteral("state")).toString(QStringLiteral("executing"));
        task.label = tko.value(QStringLiteral("label")).toString(QStringLiteral("omp task"));
        for (const QJsonValue& fv : tko.value(QStringLiteral("creation_backtrace")).toArray()) {
            const QJsonObject fo = fv.toObject();
            task.creationBacktrace.append(OmpTaskFrame{
                fo.value(QStringLiteral("function")).toString(),
                fo.value(QStringLiteral("file")).toString(),
                fo.value(QStringLiteral("line")).toInt(0),
                fo.value(QStringLiteral("address")).toString().toULongLong(nullptr, 0)});
        }
        snap.tasks.append(std::move(task));
    }

    snap.hasOpenmpRuntime = !snap.regions.isEmpty() || !snap.tasks.isEmpty();
    return snap;
}

}  // namespace gridlock::core::hpc
