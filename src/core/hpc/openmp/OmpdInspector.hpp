/**
 * @file OmpdInspector.hpp
 * @brief RAII-managed libompd.so dynamic loader and OpenMP logical region, task, and barrier inspector.
 */

#pragma once

#include <cstdint>
#include <memory>

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include "../IBackendCoordinator.hpp"

namespace gridlock::core::hpc {

/** @brief Classified OpenMP synchronization wait state for a team thread. */
enum class OmpBarrierState {
    None,
    ImplicitBarrier,
    ExplicitBarrier,
    ReductionWait,
    Taskwait
};

/** @brief Single stack frame inside an originating OpenMP task-creation backtrace. */
struct OmpTaskFrame {
    QString function;
    QString file;
    int line = 0;
    uint64_t address = 0;
};

/** @brief Active or suspended OpenMP task with parent lineage and creation backtrace. */
struct OmpTaskInfo {
    uint64_t taskId = 0;
    uint64_t parentTaskId = 0;
    int ompThreadNum = -1;
    QString state;
    QString label;
    QVector<OmpTaskFrame> creationBacktrace;
};

/** @brief Logical OpenMP thread mapped onto its debugger thread ID and OS TID. */
struct OmpThreadInfo {
    int debuggerThreadId = 0;
    qint64 osTid = 0;
    int ompThreadNum = -1;
    uint64_t teamId = 0;
    int parallelLevel = 0;
    OmpBarrierState barrierState = OmpBarrierState::None;
    QString barrierLabel;
    QString activeFunction;
    QString sourceFile;
    int sourceLine = 0;
    uint64_t pcAddress = 0;
    uint64_t activeTaskId = 0;
    bool isMaster = false;
};

/** @brief OpenMP team grouping logical threads executing inside a parallel region. */
struct OmpTeamInfo {
    uint64_t teamId = 0;
    int parallelLevel = 1;
    QString regionName;
    QString sourceLocation;
    QVector<OmpThreadInfo> threads;

    int barrierWaitingCount() const;
};

/** @brief Top-level logical OpenMP parallel region containing one or more teams. */
struct OmpParallelRegion {
    uint64_t regionId = 0;
    QString name;
    QString location;
    QVector<OmpTeamInfo> teams;
};

/** @brief Complete OpenMP runtime inspection snapshot returned by `OmpdInspector`. */
struct OmpdSnapshot {
    bool hasOpenmpRuntime = false;
    bool ompdLibraryLoaded = false;
    uint64_t ompdApiVersion = 0;
    QString backendMode;
    QString libraryPath;
    QString statusMessage;
    QVector<OmpParallelRegion> regions;
    QVector<OmpTaskInfo> tasks;

    int totalOmpThreads() const;
    int totalBarrierWaiters() const;
};

/**
 * @brief Non-copyable RAII handle managing `dlopen`/`dlclose` of `libompd.so`.
 */
class OmpdLibraryHandle {
public:
    OmpdLibraryHandle() = default;
    ~OmpdLibraryHandle();

    OmpdLibraryHandle(const OmpdLibraryHandle&) = delete;
    OmpdLibraryHandle& operator=(const OmpdLibraryHandle&) = delete;
    OmpdLibraryHandle(OmpdLibraryHandle&& other) noexcept;
    OmpdLibraryHandle& operator=(OmpdLibraryHandle&& other) noexcept;

    /** @brief Attempts to open `libompd.so` (or @p customPath if specified) without failing fatally when absent. */
    bool tryLoad(const QString& customPath = QString());

    /** @brief Closes the loaded shared object handle if currently open. */
    void unload();

    bool isLoaded() const { return m_handle != nullptr; }
    QString loadedPath() const { return m_loadedPath; }
    uint64_t apiVersion() const { return m_apiVersion; }
    QString lastError() const { return m_lastError; }

private:
    void* m_handle = nullptr;
    QString m_loadedPath;
    uint64_t m_apiVersion = 0;
    QString m_lastError;
};

/**
 * @brief OpenMP logical region, task, barrier, and runtime-frame analyzer with `libompd.so` support.
 */
class OmpdInspector {
public:
    explicit OmpdInspector(const QString& customLibraryPath = QString());
    ~OmpdInspector() = default;

    /** @brief Returns true if `libompd.so` was loaded successfully on this host. */
    bool isOmpdLibraryAvailable() const { return m_library.isLoaded(); }

    /** @brief Returns the resolved filesystem path of the loaded `libompd.so`, or empty when degraded. */
    QString loadedLibraryPath() const { return m_library.loadedPath(); }

    /** @brief Returns the OMPD API version reported by `ompd_get_api_version`, or `0` when unavailable. */
    uint64_t ompdApiVersion() const { return m_library.apiVersion(); }

    /** @brief Returns a human-readable backend availability summary. */
    QString availabilitySummary() const;

    /**
     * @brief Classifies whether @p functionName is internal OpenMP runtime boilerplate (`GOMP_*`, `__kmp_*`, `ompc_*`).
     */
    static bool isOpenMpRuntimeFrame(const QString& functionName);

    /**
     * @brief Collapses contiguous runs of internal OpenMP runtime frames into compact summary markers.
     */
    static QVector<StackFrameEntry> collapseRuntimeFrames(const QVector<StackFrameEntry>& frames,
                                                          int* outCollapsedCount = nullptr);

    /**
     * @brief Detects barrier, reduction, or taskwait synchronization state from a thread's unwound stack frames.
     */
    static OmpBarrierState classifyBarrierFromFrames(const QVector<StackFrameEntry>& frames,
                                                     QString* outLabel = nullptr);

    /** @brief Returns a short display badge string for @p state. */
    static QString barrierBadgeText(OmpBarrierState state);

    /**
     * @brief Returns true if @p loadedLibraries contains a known OpenMP runtime (`libgomp`, `libomp`, `libiomp5`).
     */
    static bool hasOpenMpLibrary(const QStringList& loadedLibraries);

    /**
     * @brief Detects whether the target process (@p pid via `/proc/<pid>/maps`) or ELF @p binaryPath links an OpenMP runtime.
     */
    static bool detectOpenMpRuntimeForTarget(const QString& binaryPath, qint64 pid = 0);

    /**
     * @brief Builds an `OmpdSnapshot` from debugger thread descriptors and per-thread stack traces.
     *
     * Region/team synthesis is gated on verified OpenMP runtime presence (@p targetHasOpenMpRuntime,
     * @p loadedLibraries, or OpenMP runtime/outlined symbols in thread frames) so pure MPI or plain
     * C/C++ processes do not misreport background helper pthreads as OpenMP regions.
     */
    OmpdSnapshot inspectFromDebuggerThreads(const QVector<ThreadEntry>& threads,
                                            const QHash<int, QVector<StackFrameEntry>>& perThreadStacks,
                                            bool targetHasOpenMpRuntime = false,
                                            const QStringList& loadedLibraries = {}) const;

    /**
     * @brief Parses a structured JSON OMPD telemetry payload into an `OmpdSnapshot` (for OMPD bridge & tests).
     */
    static OmpdSnapshot parseStructuredOmpdJson(const QByteArray& jsonUtf8, bool ompdLoaded = true);

private:
    OmpdLibraryHandle m_library;
};

}  // namespace gridlock::core::hpc
