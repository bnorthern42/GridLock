/// @file OmpdInspector.hpp
/// @brief RAII-managed `libompd.so` dynamic loader and OpenMP logical region, team, task, and barrier inspector.

#pragma once

#include <cstdint>
#include <memory>

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include "../IBackendCoordinator.hpp"

namespace gridlock::core::hpc {

/// @brief Classified OpenMP synchronization wait state for a logical team thread.
enum class OmpBarrierState {
    None,
    ImplicitBarrier,
    ExplicitBarrier,
    ReductionWait,
    Taskwait
};

/// @brief Single stack frame captured inside an OpenMP task's creation backtrace.
struct OmpTaskFrame {
    /// @brief Function symbol name.
    QString function;
    /// @brief Source file path.
    QString file;
    /// @brief 1-based source line number.
    int line = 0;
    /// @brief Instruction address.
    uint64_t address = 0;
};

/// @brief Active or suspended OpenMP task with parent lineage and creation backtrace.
struct OmpTaskInfo {
    /// @brief Runtime-assigned task identifier.
    uint64_t taskId = 0;
    /// @brief Parent task identifier (`0` for implicit root tasks).
    uint64_t parentTaskId = 0;
    /// @brief Logical OpenMP thread number (`omp_get_thread_num()`), or `-1` if unbound.
    int ompThreadNum = -1;
    /// @brief Task execution state label (for example, `"running"` or `"suspended"`).
    QString state;
    /// @brief Display label for the task construct or function.
    QString label;
    /// @brief Originating task-creation stack frames.
    QVector<OmpTaskFrame> creationBacktrace;
};

/// @brief Logical OpenMP thread mapped onto its debugger thread ID and Linux OS TID.
struct OmpThreadInfo {
    /// @brief Debugger-local thread identifier (`ThreadEntry::id`).
    int debuggerThreadId = 0;
    /// @brief Operating system LWP / thread ID.
    qint64 osTid = 0;
    /// @brief Logical OpenMP thread index within its team, or `-1` if unknown.
    int ompThreadNum = -1;
    /// @brief Enclosing OpenMP team identifier.
    uint64_t teamId = 0;
    /// @brief Nesting depth (`0` outside parallel regions, `>= 1` inside).
    int parallelLevel = 0;
    /// @brief Classified barrier or taskwait synchronization state.
    OmpBarrierState barrierState = OmpBarrierState::None;
    /// @brief Human-readable barrier label derived from runtime frames.
    QString barrierLabel;
    /// @brief Active non-runtime user function name.
    QString activeFunction;
    /// @brief Active user source file path.
    QString sourceFile;
    /// @brief 1-based active user source line number.
    int sourceLine = 0;
    /// @brief Current instruction pointer address.
    uint64_t pcAddress = 0;
    /// @brief Currently executing OpenMP task ID (`0` if none).
    uint64_t activeTaskId = 0;
    /// @brief True for the primary (`omp_get_thread_num() == 0`) thread of the team.
    bool isMaster = false;
};

/// @brief OpenMP team grouping logical threads executing inside a parallel region.
struct OmpTeamInfo {
    /// @brief Runtime or synthesized team identifier.
    uint64_t teamId = 0;
    /// @brief Parallel nesting level (`1` for top-level parallel regions).
    int parallelLevel = 1;
    /// @brief Outlined parallel region function or display name.
    QString regionName;
    /// @brief Source `file:line` location of the parallel region entry.
    QString sourceLocation;
    /// @brief Member threads belonging to this team.
    QVector<OmpThreadInfo> threads;

    /// @brief Returns the number of threads in this team currently waiting at a barrier or taskwait.
    int barrierWaitingCount() const;
};

/// @brief Top-level logical OpenMP parallel region containing one or more teams.
struct OmpParallelRegion {
    /// @brief Unique region identifier within the snapshot.
    uint64_t regionId = 0;
    /// @brief Region display name.
    QString name;
    /// @brief Source `file:line` location of the parallel construct.
    QString location;
    /// @brief Teams executing inside this parallel region.
    QVector<OmpTeamInfo> teams;
};

/// @brief Complete OpenMP runtime inspection snapshot returned by `OmpdInspector`.
struct OmpdSnapshot {
    /// @brief True when an OpenMP runtime (`libgomp`, `libomp`, `libiomp5`) was verified in the target process.
    bool hasOpenmpRuntime = false;
    /// @brief True when `libompd.so` was loaded on the host.
    bool ompdLibraryLoaded = false;
    /// @brief OMPD API version reported by `ompd_get_api_version`, or `0` when absent.
    uint64_t ompdApiVersion = 0;
    /// @brief Active inspection mode (`"OMPD"` or heuristic thread-stack fallback).
    QString backendMode;
    /// @brief Filesystem path of loaded `libompd.so`, if any.
    QString libraryPath;
    /// @brief Human-readable status or degradation diagnostic.
    QString statusMessage;
    /// @brief Discovered logical OpenMP parallel regions and teams.
    QVector<OmpParallelRegion> regions;
    /// @brief Discovered active or suspended OpenMP tasks.
    QVector<OmpTaskInfo> tasks;

    /// @brief Returns the total number of OpenMP threads across all teams in `regions`.
    int totalOmpThreads() const;

    /// @brief Returns the total number of threads currently stalled at OpenMP barriers.
    int totalBarrierWaiters() const;
};

/// @brief Move-only RAII wrapper managing `dlopen` / `dlclose` lifetime of `libompd.so`.
class OmpdLibraryHandle {
public:
    /// @brief Constructs an unloaded OMPD library handle.
    OmpdLibraryHandle() = default;

    /// @brief Closes the loaded shared object handle if still open.
    ~OmpdLibraryHandle();

    OmpdLibraryHandle(const OmpdLibraryHandle&) = delete;
    OmpdLibraryHandle& operator=(const OmpdLibraryHandle&) = delete;
    /// @brief Transfers ownership of the loaded `libompd.so` handle from `other`.
    OmpdLibraryHandle(OmpdLibraryHandle&& other) noexcept;
    /// @brief Transfers ownership from `other`, closing any previously held handle.
    OmpdLibraryHandle& operator=(OmpdLibraryHandle&& other) noexcept;

    /// @brief Attempts to open `customPath` or standard host `libompd.so` locations, returning false gracefully (recording `lastError()`) when OMPD is absent.
    bool tryLoad(const QString& customPath = QString());

    /// @brief Unloads the shared object handle and resets cached metadata.
    void unload();

    /// @brief Returns true when `libompd.so` is currently loaded.
    bool isLoaded() const { return m_handle != nullptr; }

    /// @brief Returns the resolved path of the loaded `libompd.so`.
    QString loadedPath() const { return m_loadedPath; }

    /// @brief Returns the reported OMPD API version, or `0` when unloaded.
    uint64_t apiVersion() const { return m_apiVersion; }

    /// @brief Returns the most recent `dlopen` or symbol resolution error message.
    QString lastError() const { return m_lastError; }

private:
    void* m_handle = nullptr;
    QString m_loadedPath;
    uint64_t m_apiVersion = 0;
    QString m_lastError;
};

/// @brief OpenMP logical region, team, task, barrier, and runtime-frame analyzer with optional `libompd.so` acceleration.
/// @par Fallback & False-Positive Guard
/// When `libompd.so` is unavailable on the host, `OmpdInspector` degrades cleanly to heuristic
/// thread-stack analysis that strips `GOMP_*` / `__kmp_*` / `ompc_*` runtime frames and classifies
/// barrier waits. Region synthesis is gated on verified OpenMP runtime presence
/// (`targetHasOpenMpRuntime`, `loadedLibraries`, or OpenMP symbols in stacks) so pure MPI or plain
/// C/C++ binaries do not misreport unrelated helper pthreads as OpenMP teams.
class OmpdInspector {
public:
    /// @brief Constructs the inspector and attempts to load `customLibraryPath` (or the default host `libompd.so`).
    explicit OmpdInspector(const QString& customLibraryPath = QString());
    /// @brief Default destructor.
    ~OmpdInspector() = default;

    /// @brief Returns true if `libompd.so` was loaded successfully on this host.
    bool isOmpdLibraryAvailable() const { return m_library.isLoaded(); }

    /// @brief Returns the resolved path of `libompd.so`, or empty when running in heuristic fallback mode.
    QString loadedLibraryPath() const { return m_library.loadedPath(); }

    /// @brief Returns the OMPD API version reported by `ompd_get_api_version`, or `0`.
    uint64_t ompdApiVersion() const { return m_library.apiVersion(); }

    /// @brief Returns a human-readable summary of OMPD availability and active mode.
    QString availabilitySummary() const;

    /// @brief Returns true when `functionName` is internal OpenMP runtime boilerplate (`GOMP_*`, `__kmp_*`, `ompc_*`, etc.).
    static bool isOpenMpRuntimeFrame(const QString& functionName);

    /// @brief Collapses contiguous runs of internal OpenMP runtime frames in `frames` into compact summary markers.
    /// @param frames Raw thread call stack frames.
    /// @param outCollapsedCount Optional output receiving the number of collapsed runtime frames.
    /// @returns Filtered stack frames with runtime runs collapsed.
    static QVector<StackFrameEntry> collapseRuntimeFrames(const QVector<StackFrameEntry>& frames,
                                                          int* outCollapsedCount = nullptr);

    /// @brief Classifies barrier, reduction, or taskwait synchronization state from a thread's unwound `frames`.
    /// @param frames Unwound call stack frames.
    /// @param outLabel Optional output receiving a human-readable barrier label.
    /// @returns Classified `OmpBarrierState`.
    static OmpBarrierState classifyBarrierFromFrames(const QVector<StackFrameEntry>& frames,
                                                     QString* outLabel = nullptr);

    /// @brief Returns the short UI badge text corresponding to `state`.
    static QString barrierBadgeText(OmpBarrierState state);

    /// @brief Returns true if `loadedLibraries` contains a recognized OpenMP runtime (`libgomp`, `libomp`, or `libiomp5`).
    static bool hasOpenMpLibrary(const QStringList& loadedLibraries);

    /// @brief Detects whether target `pid` (via `/proc/<pid>/maps`) or ELF `binaryPath` links an OpenMP runtime shared library.
    static bool detectOpenMpRuntimeForTarget(const QString& binaryPath, qint64 pid = 0);

    /// @brief Builds an `OmpdSnapshot` from debugger `threads` and `perThreadStacks`.
    /// @param threads Active debugger threads for the focused rank.
    /// @param perThreadStacks Map from `ThreadEntry::id` to unwound stack frames.
    /// @param targetHasOpenMpRuntime Pre-verified OpenMP runtime linkage flag.
    /// @param loadedLibraries Shared libraries loaded in the target process.
    /// @returns Populated `OmpdSnapshot` with regions synthesized only when OpenMP runtime presence is verified.
    OmpdSnapshot inspectFromDebuggerThreads(const QVector<ThreadEntry>& threads,
                                            const QHash<int, QVector<StackFrameEntry>>& perThreadStacks,
                                            bool targetHasOpenMpRuntime = false,
                                            const QStringList& loadedLibraries = {}) const;

    /// @brief Parses a structured JSON OMPD telemetry payload (`jsonUtf8`) into an `OmpdSnapshot` for external OMPD bridges and unit tests.
    static OmpdSnapshot parseStructuredOmpdJson(const QByteArray& jsonUtf8, bool ompdLoaded = true);

private:
    OmpdLibraryHandle m_library;
};

}  // namespace gridlock::core::hpc
