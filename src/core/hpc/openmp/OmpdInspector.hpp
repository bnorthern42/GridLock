// RAII-managed `libompd.so` dynamic loader and OpenMP logical region, team,
// task, and barrier inspector.

#pragma once

#include <cstdint>
#include <memory>

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include "../IBackendCoordinator.hpp"

namespace gridlock::core::hpc {

// Classified OpenMP synchronization wait state for a logical team thread.
enum class OmpBarrierState {
    None,
    ImplicitBarrier,
    ExplicitBarrier,
    ReductionWait,
    Taskwait
};

// Single stack frame captured inside an OpenMP task's creation backtrace.
struct OmpTaskFrame {
    // Function symbol name.
    QString function;
    // Source file path.
    QString file;
    // 1-based source line number.
    int line = 0;
    // Instruction address.
    uint64_t address = 0;
};

// Active or suspended OpenMP task with parent lineage and creation backtrace.
struct OmpTaskInfo {
    // Runtime-assigned task identifier.
    uint64_t taskId = 0;
    // Parent task identifier (`0` for implicit root tasks).
    uint64_t parentTaskId = 0;
    // Logical OpenMP thread number (`omp_get_thread_num()`), or `-1` if unbound.
    int ompThreadNum = -1;
    // Task execution state label (for example, `"running"` or `"suspended"`).
    QString state;
    // Display label for the task construct or function.
    QString label;
    // Originating task-creation stack frames.
    QVector<OmpTaskFrame> creationBacktrace;
};

// Logical OpenMP thread mapped onto its debugger thread ID and Linux OS TID.
struct OmpThreadInfo {
    // Debugger-local thread identifier (`ThreadEntry::id`).
    int debuggerThreadId = 0;
    // Operating system LWP / thread ID.
    qint64 osTid = 0;
    // Logical OpenMP thread index within its team, or `-1` if unknown.
    int ompThreadNum = -1;
    // Enclosing OpenMP team identifier.
    uint64_t teamId = 0;
    // Nesting depth (`0` outside parallel regions, `>= 1` inside).
    int parallelLevel = 0;
    // Classified barrier or taskwait synchronization state.
    OmpBarrierState barrierState = OmpBarrierState::None;
    // Human-readable barrier label derived from runtime frames.
    QString barrierLabel;
    // Active non-runtime user function name.
    QString activeFunction;
    // Active user source file path.
    QString sourceFile;
    // 1-based active user source line number.
    int sourceLine = 0;
    // Current instruction pointer address.
    uint64_t pcAddress = 0;
    // Currently executing OpenMP task ID (`0` if none).
    uint64_t activeTaskId = 0;
    // True for the primary (`omp_get_thread_num() == 0`) thread of the team.
    bool isMaster = false;
};

// OpenMP team grouping logical threads executing inside a parallel region.
struct OmpTeamInfo {
    // Runtime or synthesized team identifier.
    uint64_t teamId = 0;
    // Parallel nesting level (`1` for top-level parallel regions).
    int parallelLevel = 1;
    // Outlined parallel region function or display name.
    QString regionName;
    // Source `file:line` location of the parallel region entry.
    QString sourceLocation;
    // Member threads belonging to this team.
    QVector<OmpThreadInfo> threads;

    // Returns the number of threads in this team currently waiting at a barrier
    // or taskwait.
    int barrierWaitingCount() const;
};

// Top-level logical OpenMP parallel region containing one or more teams.
struct OmpParallelRegion {
    // Unique region identifier within the snapshot.
    uint64_t regionId = 0;
    // Region display name.
    QString name;
    // Source `file:line` location of the parallel construct.
    QString location;
    // Teams executing inside this parallel region.
    QVector<OmpTeamInfo> teams;
};

// Complete OpenMP runtime inspection snapshot returned by `OmpdInspector`.
struct OmpdSnapshot {
    // True when an OpenMP runtime (`libgomp`, `libomp`, `libiomp5`) was verified
    // in the target process.
    bool hasOpenmpRuntime = false;
    // True when `libompd.so` was loaded on the host.
    bool ompdLibraryLoaded = false;
    // OMPD API version reported by `ompd_get_api_version`, or `0` when absent.
    uint64_t ompdApiVersion = 0;
    // Active inspection mode (`"OMPD"` or heuristic thread-stack fallback).
    QString backendMode;
    // Filesystem path of loaded `libompd.so`, if any.
    QString libraryPath;
    // Human-readable status or degradation diagnostic.
    QString statusMessage;
    // Discovered logical OpenMP parallel regions and teams.
    QVector<OmpParallelRegion> regions;
    // Discovered active or suspended OpenMP tasks.
    QVector<OmpTaskInfo> tasks;

    // Returns the total number of OpenMP threads across all teams in `regions`.
    int totalOmpThreads() const;

    // Returns the total number of threads currently stalled at OpenMP barriers.
    int totalBarrierWaiters() const;
};

// Move-only RAII wrapper managing `dlopen` / `dlclose` lifetime of `libompd.so`.
class OmpdLibraryHandle {
public:
    OmpdLibraryHandle() = default;

    // Closes the loaded shared object handle if still open.
    ~OmpdLibraryHandle();

    OmpdLibraryHandle(const OmpdLibraryHandle&) = delete;
    OmpdLibraryHandle& operator=(const OmpdLibraryHandle&) = delete;
    OmpdLibraryHandle(OmpdLibraryHandle&& other) noexcept;
    OmpdLibraryHandle& operator=(OmpdLibraryHandle&& other) noexcept;

    // Attempts to open `customPath` or standard host `libompd.so` locations,
    // returning false gracefully (recording `lastError()`) when OMPD is absent.
    bool tryLoad(const QString& customPath = QString());

    // Unloads the shared object handle and resets cached metadata.
    void unload();

    // Returns true when `libompd.so` is currently loaded.
    bool isLoaded() const { return m_handle != nullptr; }

    // Returns the resolved path of the loaded `libompd.so`.
    QString loadedPath() const { return m_loadedPath; }

    // Returns the reported OMPD API version, or `0` when unloaded.
    uint64_t apiVersion() const { return m_apiVersion; }

    // Returns the most recent `dlopen` or symbol resolution error message.
    QString lastError() const { return m_lastError; }

private:
    void* m_handle = nullptr;
    QString m_loadedPath;
    uint64_t m_apiVersion = 0;
    QString m_lastError;
};

// OpenMP logical region, team, task, barrier, and runtime-frame analyzer with
// optional `libompd.so` acceleration.
//
// When `libompd.so` is unavailable on the host, `OmpdInspector` degrades
// cleanly to heuristic thread-stack analysis that strips `GOMP_*` / `__kmp_*` /
// `ompc_*` runtime frames and classifies barrier waits. Region synthesis is
// gated on verified OpenMP runtime presence (`targetHasOpenMpRuntime`,
// `loadedLibraries`, or OpenMP symbols in stacks) so pure MPI or plain C/C++
// binaries do not misreport unrelated helper pthreads as OpenMP teams.
class OmpdInspector {
public:
    // Constructs the inspector and attempts to load `customLibraryPath` (or the
    // default host `libompd.so`).
    explicit OmpdInspector(const QString& customLibraryPath = QString());
    ~OmpdInspector() = default;

    // Returns true if `libompd.so` was loaded successfully on this host.
    bool isOmpdLibraryAvailable() const { return m_library.isLoaded(); }

    // Returns the resolved path of `libompd.so`, or empty when running in
    // heuristic fallback mode.
    QString loadedLibraryPath() const { return m_library.loadedPath(); }

    // Returns the OMPD API version reported by `ompd_get_api_version`, or `0`.
    uint64_t ompdApiVersion() const { return m_library.apiVersion(); }

    // Returns a human-readable summary of OMPD availability and active mode.
    QString availabilitySummary() const;

    // Returns true when `functionName` is internal OpenMP runtime boilerplate
    // (`GOMP_*`, `__kmp_*`, `ompc_*`, etc.).
    static bool isOpenMpRuntimeFrame(const QString& functionName);

    // Collapses contiguous runs of internal OpenMP runtime frames in `frames`
    // into compact summary markers, writing the collapsed frame count to
    // `outCollapsedCount` when non-null.
    static QVector<StackFrameEntry> collapseRuntimeFrames(const QVector<StackFrameEntry>& frames,
                                                          int* outCollapsedCount = nullptr);

    // Classifies barrier, reduction, or taskwait synchronization state from a
    // thread's unwound `frames`, optionally writing a display badge to `outLabel`.
    static OmpBarrierState classifyBarrierFromFrames(const QVector<StackFrameEntry>& frames,
                                                     QString* outLabel = nullptr);

    // Returns the short UI badge text corresponding to `state`.
    static QString barrierBadgeText(OmpBarrierState state);

    // Returns true if `loadedLibraries` contains a recognized OpenMP runtime
    // (`libgomp`, `libomp`, or `libiomp5`).
    static bool hasOpenMpLibrary(const QStringList& loadedLibraries);

    // Detects whether target `pid` (via `/proc/<pid>/maps`) or ELF `binaryPath`
    // links an OpenMP runtime shared library.
    static bool detectOpenMpRuntimeForTarget(const QString& binaryPath, qint64 pid = 0);

    // Builds an `OmpdSnapshot` from debugger `threads` and `perThreadStacks`.
    // Region synthesis is enabled only when OpenMP runtime presence is verified
    // via `targetHasOpenMpRuntime`, `loadedLibraries`, or OpenMP symbols in
    // thread frames.
    OmpdSnapshot inspectFromDebuggerThreads(const QVector<ThreadEntry>& threads,
                                            const QHash<int, QVector<StackFrameEntry>>& perThreadStacks,
                                            bool targetHasOpenMpRuntime = false,
                                            const QStringList& loadedLibraries = {}) const;

    // Parses a structured JSON OMPD telemetry payload (`jsonUtf8`) into an
    // `OmpdSnapshot` for external OMPD bridges and unit tests.
    static OmpdSnapshot parseStructuredOmpdJson(const QByteArray& jsonUtf8, bool ompdLoaded = true);

private:
    OmpdLibraryHandle m_library;
};

}  // namespace gridlock::core::hpc
