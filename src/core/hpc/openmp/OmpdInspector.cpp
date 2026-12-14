/**
 * @file OmpdInspector.cpp
 * @brief Implementation of RAII libompd.so loading, OpenMP runtime frame collapsing, and region/task/barrier inspection.
 */

#include "OmpdInspector.hpp"

#include <dlfcn.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <utility>

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

namespace gridlock::core::hpc {

namespace {

// OpenMP 5.0 OMPD C ABI: ompd_rc_t ompd_get_api_version(ompd_word_t* version);
using OmpdGetApiVersionFn = int (*)(int64_t*);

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

OmpBarrierState parseBarrierStateString(const QString& s) {
    const QString low = s.trimmed().toLower();
    if (low.contains(QStringLiteral("explicit"))) return OmpBarrierState::ExplicitBarrier;
    if (low.contains(QStringLiteral("implicit"))) return OmpBarrierState::ImplicitBarrier;
    if (low.contains(QStringLiteral("reduct"))) return OmpBarrierState::ReductionWait;
    if (low.contains(QStringLiteral("taskwait"))) return OmpBarrierState::Taskwait;
    if (low.contains(QStringLiteral("barrier"))) return OmpBarrierState::ExplicitBarrier;
    return OmpBarrierState::None;
}

void parseIcvArray(const QJsonArray& arr,
                   OmpIcvScope defaultScope,
                   uint64_t defaultEntityId,
                   const QString& defaultEntityLabel,
                   QVector<OmpIcvEntry>* entityBucket,
                   QVector<OmpIcvEntry>* snapshotBucket) {
    for (const QJsonValue& iv : arr) {
        const QJsonObject io = iv.toObject();
        const QString name = io.value(QStringLiteral("name")).toString().trimmed();
        if (name.isEmpty()) continue;
        OmpIcvEntry entry;
        entry.name = name;
        const QString scopeStr = io.value(QStringLiteral("scope")).toString();
        entry.scope = scopeStr.isEmpty() ? defaultScope : OmpdInspector::parseIcvScope(scopeStr);
        const QJsonValue val = io.value(QStringLiteral("value"));
        if (val.isBool()) {
            entry.value = val.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        } else if (val.isDouble()) {
            entry.value = QString::number(val.toInteger());
        } else {
            entry.value = val.toString();
            entry.isStringValue = true;
        }
        entry.scopeEntityId = static_cast<uint64_t>(
            io.value(QStringLiteral("entity_id")).toInteger(static_cast<qint64>(defaultEntityId)));
        entry.scopeEntityLabel = io.value(QStringLiteral("entity_label")).toString(defaultEntityLabel);
        if (entityBucket) entityBucket->append(entry);
        if (snapshotBucket) snapshotBucket->append(entry);
    }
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
            total += team.totalThreadCount();
        }
    }
    return total;
}

int OmpdSnapshot::totalBarrierWaiters() const {
    int total = 0;
    for (const auto& reg : regions) {
        for (const auto& team : reg.teams) {
            total += team.totalBarrierWaitingCount();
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
      m_lastError(std::move(other.m_lastError)),
      m_abi(other.m_abi) {
    other.m_handle = nullptr;
    other.m_apiVersion = 0;
    other.m_abi = OmpdFunctionTable{};
}

OmpdLibraryHandle& OmpdLibraryHandle::operator=(OmpdLibraryHandle&& other) noexcept {
    if (this != &other) {
        unload();
        m_handle = other.m_handle;
        m_loadedPath = std::move(other.m_loadedPath);
        m_apiVersion = other.m_apiVersion;
        m_lastError = std::move(other.m_lastError);
        m_abi = other.m_abi;
        other.m_handle = nullptr;
        other.m_apiVersion = 0;
        other.m_abi = OmpdFunctionTable{};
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
        m_abi.resolveFromDlHandle(h);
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
    m_abi = OmpdFunctionTable{};
}

OmpdInspector::OmpdInspector(const QString& customLibraryPath)
    : m_customLibraryPath(customLibraryPath),
      m_libraryProbed(false) {}

OmpdInspector::OmpdInspector(OmpdFunctionTable customAbi, uint64_t apiVersion, const QString& label)
    : m_libraryProbed(true),
      m_customAbi(customAbi),
      m_hasCustomAbi(true),
      m_customApiVersion(apiVersion),
      m_customLabel(label) {
    if (m_customAbi.get_api_version) {
        ompd_word_t ver = 0;
        if (m_customAbi.get_api_version(&ver) == ompd_rc_ok && ver >= 0) {
            m_customApiVersion = static_cast<uint64_t>(ver);
        }
    }
}

bool OmpdInspector::probe() const {
    if (m_hasCustomAbi) return true;
    if (!m_libraryProbed) {
        m_libraryProbed = true;
        (void)m_library.tryLoad(m_customLibraryPath);
    }
    return m_library.isLoaded();
}

QString OmpdInspector::availabilitySummary() const {
    if (isOmpdLibraryAvailable()) {
        return QStringLiteral("libompd active (%1, API %2)")
            .arg(loadedLibraryPath())
            .arg(ompdApiVersion());
    }
    return QStringLiteral("GDB/LLDB symbol fallback (libompd.so unavailable)");
}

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

    // Parse root-level multi-scope ICVs first (Global / Parallel / Task / Thread).
    parseIcvArray(root.value(QStringLiteral("icvs")).toArray(), OmpIcvScope::Global, 0,
                  QStringLiteral("Global"), nullptr, &snap.icvs);

    uint64_t nextFallbackTeamId = 1;
    std::function<OmpTeamInfo(const QJsonObject&, const QString&, const QString&, uint64_t, int)> parseTeamObj =
        [&](const QJsonObject& to, const QString& defaultName, const QString& defaultLoc,
            uint64_t inheritedParentId, int defaultLevel) -> OmpTeamInfo {
        OmpTeamInfo team;
        const QJsonValue idVal = to.value(QStringLiteral("team_id"));
        team.teamId = (idVal.isDouble() && idVal.toInteger(0) > 0)
                          ? static_cast<uint64_t>(idVal.toInteger())
                          : nextFallbackTeamId++;
        if (team.teamId >= nextFallbackTeamId) nextFallbackTeamId = team.teamId + 1;
        team.parentTeamId = static_cast<uint64_t>(
            to.value(QStringLiteral("parent_team_id")).toInteger(static_cast<qint64>(inheritedParentId)));
        team.parallelLevel = to.value(QStringLiteral("parallel_level")).toInt(defaultLevel);
        team.regionName = to.value(QStringLiteral("region_name")).toString(defaultName);
        team.sourceLocation = to.value(QStringLiteral("location")).toString(defaultLoc);
        parseIcvArray(to.value(QStringLiteral("icvs")).toArray(), OmpIcvScope::Parallel, team.teamId,
                      QStringLiteral("Team #%1 (Level %2)").arg(team.teamId).arg(team.parallelLevel),
                      &team.icvs, &snap.icvs);

        const QJsonArray threadsArr = to.value(QStringLiteral("threads")).toArray();
        for (const QJsonValue& thv : threadsArr) {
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
            parseIcvArray(tho.value(QStringLiteral("icvs")).toArray(), OmpIcvScope::Thread,
                          static_cast<uint64_t>(th.debuggerThreadId),
                          QStringLiteral("OMP Thread #%1 (GDB #%2)").arg(th.ompThreadNum).arg(th.debuggerThreadId),
                          &th.icvs, &snap.icvs);
            team.threads.append(std::move(th));
        }

        const QJsonArray nestedArr = to.value(QStringLiteral("nested_teams")).toArray();
        for (const QJsonValue& ntv : nestedArr) {
            team.nestedTeams.append(
                parseTeamObj(ntv.toObject(), team.regionName, team.sourceLocation, team.teamId, team.parallelLevel + 1));
        }
        return team;
    };

    const QJsonArray regionsArr = root.value(QStringLiteral("regions")).toArray();
    for (const QJsonValue& rv : regionsArr) {
        const QJsonObject ro = rv.toObject();
        OmpParallelRegion reg;
        reg.regionId = static_cast<uint64_t>(ro.value(QStringLiteral("id")).toInteger(1));
        reg.name = ro.value(QStringLiteral("name")).toString(QStringLiteral("Parallel Region"));
        reg.location = ro.value(QStringLiteral("location")).toString();

        QVector<OmpTeamInfo> parsedTeams;
        const QJsonArray teamsArr = ro.value(QStringLiteral("teams")).toArray();
        for (const QJsonValue& tv : teamsArr) {
            parsedTeams.append(parseTeamObj(tv.toObject(), reg.name, reg.location, 0, 1));
        }

        // Attach flat teams carrying `parent_team_id` into their parent's `nestedTeams`,
        // guarding against duplicate IDs or cyclic parent references in untrusted JSON.
        QHash<uint64_t, OmpTeamInfo> byId;
        QVector<uint64_t> order;
        for (OmpTeamInfo& t : parsedTeams) {
            while (byId.contains(t.teamId)) {
                t.teamId = nextFallbackTeamId++;
            }
            byId.insert(t.teamId, t);
            order.append(t.teamId);
        }
        QHash<uint64_t, QVector<uint64_t>> flatChildren;
        QVector<uint64_t> topIds;
        for (uint64_t tid : std::as_const(order)) {
            const uint64_t pid = byId[tid].parentTeamId;
            if (pid != 0ULL && byId.contains(pid) && pid != tid) {
                flatChildren[pid].append(tid);
            } else {
                topIds.append(tid);
            }
        }
        QSet<uint64_t> visited;
        std::function<OmpTeamInfo(uint64_t)> linkFlat = [&](uint64_t tid) -> OmpTeamInfo {
            visited.insert(tid);
            OmpTeamInfo node = byId.value(tid);
            const QVector<uint64_t> children = flatChildren.value(tid);
            for (uint64_t cid : children) {
                if (!visited.contains(cid)) node.nestedTeams.append(linkFlat(cid));
            }
            return node;
        };
        for (uint64_t topId : std::as_const(topIds)) {
            if (!visited.contains(topId)) reg.teams.append(linkFlat(topId));
        }
        // Surface any cyclic flat teams rather than silently dropping them.
        for (uint64_t tid : std::as_const(order)) {
            if (!visited.contains(tid)) reg.teams.append(linkFlat(tid));
        }
        snap.regions.append(std::move(reg));
    }

    const QJsonArray tasksArr = root.value(QStringLiteral("tasks")).toArray();
    for (const QJsonValue& tkv : tasksArr) {
        const QJsonObject tko = tkv.toObject();
        OmpTaskInfo task;
        task.taskId = static_cast<uint64_t>(tko.value(QStringLiteral("task_id")).toInteger(0));
        task.parentTaskId = static_cast<uint64_t>(tko.value(QStringLiteral("parent_task_id")).toInteger(0));
        task.generatingTaskId = static_cast<uint64_t>(
            tko.value(QStringLiteral("generating_task_id")).toInteger(static_cast<qint64>(task.parentTaskId)));
        if (task.parentTaskId == 0 && task.generatingTaskId != 0) task.parentTaskId = task.generatingTaskId;
        task.schedulingTaskId = static_cast<uint64_t>(tko.value(QStringLiteral("scheduling_task_id")).toInteger(0));
        task.teamId = static_cast<uint64_t>(tko.value(QStringLiteral("team_id")).toInteger(0));
        task.entryAddress = tko.value(QStringLiteral("entry_address")).toString().toULongLong(nullptr, 0);
        task.enterFrameAddress = tko.value(QStringLiteral("enter_frame")).toString().toULongLong(nullptr, 0);
        task.exitFrameAddress = tko.value(QStringLiteral("exit_frame")).toString().toULongLong(nullptr, 0);
        task.isImplicit = tko.value(QStringLiteral("is_implicit")).toBool(false);
        const bool explicitUntied = tko.value(QStringLiteral("untied")).toBool(false);
        task.isTied = tko.contains(QStringLiteral("tied"))
                          ? tko.value(QStringLiteral("tied")).toBool(!explicitUntied)
                          : !explicitUntied;
        task.isFinal = tko.value(QStringLiteral("final")).toBool(false);
        task.ompThreadNum = tko.value(QStringLiteral("omp_thread_num")).toInt(-1);
        task.state = tko.value(QStringLiteral("state")).toString(QStringLiteral("executing"));
        task.label = tko.value(QStringLiteral("label")).toString(QStringLiteral("omp task"));
        const QJsonArray depsArr = tko.contains(QStringLiteral("depends"))
                                       ? tko.value(QStringLiteral("depends")).toArray()
                                       : tko.value(QStringLiteral("dependencies")).toArray();
        constexpr qsizetype kMaxJsonArrayEntries = 4096;
        for (const QJsonValue& dv : depsArr) {
            if (task.dependencies.size() >= kMaxJsonArrayEntries) break;
            if (!dv.isObject()) continue;
            const QJsonObject depObj = dv.toObject();
            OmpTaskDependency dep;
            const QString k = depObj.value(QStringLiteral("kind")).toString().trimmed().toLower();
            if (k == QLatin1String("inout")) dep.kind = OmpTaskDependKind::InOut;
            else if (k == QLatin1String("out")) dep.kind = OmpTaskDependKind::Out;
            else if (k == QLatin1String("mutexinoutset")) dep.kind = OmpTaskDependKind::MutexInOutSet;
            else if (k == QLatin1String("depobj")) dep.kind = OmpTaskDependKind::DepObj;
            else dep.kind = OmpTaskDependKind::In;
            dep.address = depObj.value(QStringLiteral("address")).toString().toULongLong(nullptr, 0);
            dep.expression = depObj.value(QStringLiteral("expr")).toString();
            if (dep.expression.isEmpty()) dep.expression = depObj.value(QStringLiteral("expression")).toString();
            const qint64 blockerRaw = depObj.value(QStringLiteral("blocker_task_id")).toInteger(0);
            dep.blockerTaskId = (blockerRaw > 0) ? static_cast<uint64_t>(blockerRaw) : 0ULL;
            dep.satisfied = depObj.value(QStringLiteral("satisfied")).toBool(false);
            task.dependencies.append(std::move(dep));
        }
        parseIcvArray(tko.value(QStringLiteral("icvs")).toArray(), OmpIcvScope::Task, task.taskId,
                      QStringLiteral("Task #%1 (%2)").arg(task.taskId).arg(task.label),
                      &task.icvs, &snap.icvs);
        const QJsonArray btArr = tko.value(QStringLiteral("creation_backtrace")).toArray();
        for (const QJsonValue& fv : btArr) {
            const QJsonObject fo = fv.toObject();
            task.creationBacktrace.append(OmpTaskFrame{
                fo.value(QStringLiteral("function")).toString(),
                fo.value(QStringLiteral("file")).toString(),
                fo.value(QStringLiteral("line")).toInt(0),
                fo.value(QStringLiteral("address")).toString().toULongLong(nullptr, 0)});
        }
        snap.tasks.append(std::move(task));
    }

    const QJsonArray locksArr = root.value(QStringLiteral("locks")).toArray();
    constexpr qsizetype kMaxLockRecords = 4096;
    for (const QJsonValue& lv : locksArr) {
        if (snap.locks.size() >= kMaxLockRecords) break;
        if (!lv.isObject()) continue;
        const QJsonObject lo = lv.toObject();
        OmpLockRecord rec;
        rec.lockId = lo.value(QStringLiteral("id")).toString();
        rec.displayName = lo.value(QStringLiteral("name")).toString();
        const QString kindStr = lo.value(QStringLiteral("kind")).toString().trimmed().toLower();
        if (kindStr.contains(QStringLiteral("nest"))) rec.kind = OmpLockKind::NestLock;
        else if (kindStr.contains(QStringLiteral("critical"))) rec.kind = OmpLockKind::Critical;
        else rec.kind = OmpLockKind::Lock;
        rec.address = lo.value(QStringLiteral("address")).toString().toULongLong(nullptr, 0);
        rec.ownerThreadId = (std::max)(0, lo.value(QStringLiteral("owner_tid")).toInt(0));
        rec.ownerOmpThreadNum = lo.value(QStringLiteral("owner_omp_thread_num")).toInt(-1);
        rec.nestingCount = (std::max)(0, lo.value(QStringLiteral("nesting_count")).toInt(rec.ownerThreadId > 0 ? 1 : 0));
        rec.sourceFile = lo.value(QStringLiteral("file")).toString();
        rec.sourceLine = (std::max)(0, lo.value(QStringLiteral("line")).toInt(0));
        const QJsonArray waitersArr = lo.value(QStringLiteral("waiting_tids")).toArray();
        for (const QJsonValue& wv : waitersArr) {
            const int wt = wv.toInt(0);
            if (wt > 0 && !rec.waitingThreadIds.contains(wt)) rec.waitingThreadIds.append(wt);
        }
        snap.locks.append(std::move(rec));
    }

    snap.hasOpenmpRuntime = !snap.regions.isEmpty() || !snap.tasks.isEmpty() || !snap.icvs.isEmpty() || !snap.locks.isEmpty();
    return snap;
}

}  // namespace gridlock::core::hpc
