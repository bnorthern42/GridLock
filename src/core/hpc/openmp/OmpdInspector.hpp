/// @file OmpdInspector.hpp
/// @brief RAII-managed `libompd.so` dynamic loader, `omp-tools.h` handle traversal, multi-scope ICV querying, and OpenMP team/task/barrier inspector.

#pragma once

#include <cstdint>
#include <memory>

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include "../IBackendCoordinator.hpp"
#include "OmpdAbi.hpp"

namespace gridlock::core::hpc {

/// @brief Classified OpenMP synchronization wait state for a logical team thread.
enum class OmpBarrierState {
    None,
    ImplicitBarrier,
    ExplicitBarrier,
    ReductionWait,
    Taskwait
};

/// @brief OpenMP Internal Control Variable (ICV) scope level matching `ompd_scope_t`.
enum class OmpIcvScope {
    Global = 1,
    Parallel = 4,
    Task = 6,
    Thread = 3
};

/// @brief Synchronization primitive category tracked for OpenMP ownership and wait-for analysis.
enum class OmpLockKind {
    Lock,      ///< Non-recursive `omp_lock_t` (`omp_set_lock` / `__kmpc_set_lock` / `gomp_set_lock_*`).
    NestLock,  ///< Re-entrant `omp_nest_lock_t` (`omp_set_nest_lock` / `__kmpc_set_nest_lock`).
    Critical   ///< `#pragma omp critical [(name)]` (`GOMP_critical_*` / `__kmpc_critical*`).
};

/// @brief Ownership and waiter state for a single OpenMP lock or `#pragma omp critical` region.
struct OmpLockRecord {
    /// @brief Canonical identifier (hex address `"0x..."` or `"critical:<name>"`).
    QString lockId;
    /// @brief Human-readable display label (for example `"omp_lock_t lockA"` or `"#pragma omp critical(grid)"`).
    QString displayName;
    /// @brief Target memory address of the lock object, if known.
    uint64_t address = 0;
    /// @brief Debugger thread IDs currently blocked waiting to acquire this lock/critical.
    QVector<int> waitingThreadIds;
    /// @brief Source file path associated with lock wait or critical region, if known.
    QString sourceFile;
    /// @brief Lock primitive category (`Lock`, `NestLock`, or `Critical`).
    OmpLockKind kind = OmpLockKind::Lock;
    /// @brief Debugger thread ID currently owning the lock/critical (`0` if unowned/unknown).
    int ownerThreadId = 0;
    /// @brief Logical OpenMP thread number of the current owner, or `-1` if unknown.
    int ownerOmpThreadNum = -1;
    /// @brief Re-entrant nesting count (`>= 1` when owned, relevant for `omp_nest_lock_t`).
    int nestingCount = 1;
    /// @brief 1-based source line number associated with lock wait or critical region, if known.
    int sourceLine = 0;
};

/// @brief Single OpenMP Internal Control Variable value sampled at a specific OMPD scope.
struct OmpIcvEntry {
    /// @brief Canonical OpenMP ICV identifier (e.g. `nthreads-var`, `dyn-var`, `run-sched-var`).
    QString name;
    /// @brief Formatted string representation of the ICV value.
    QString value;
    /// @brief Owning entity ID (`0` for Global, `teamId` for Parallel, `taskId` for Task, debugger TID for Thread).
    uint64_t scopeEntityId = 0;
    /// @brief Human-readable owning context label (e.g. `"Process"`, `"Team #10 (L2)"`, `"Task #42"`, `"OMP Thread #1"`).
    QString scopeEntityLabel;
    /// @brief OMPD scope at which the ICV was queried (`Global`, `Parallel`, `Task`, or `Thread`).
    OmpIcvScope scope = OmpIcvScope::Global;
    /// @brief True when the value originated from `ompd_get_icv_string_from_scope` or a string representation.
    bool isStringValue = false;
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

/// @brief OpenMP `depend(...)` clause access direction.
enum class OmpTaskDependKind {
    In,
    Out,
    InOut,
    MutexInOutSet,
    DepObj
};

/// @brief Single `depend(in|out|inout)` clause attached to an OpenMP explicit task.
struct OmpTaskDependency {
    /// @brief Target memory address of the dependency locator (`0` if symbolic only).
    uint64_t address = 0;
    /// @brief Optional source expression or symbol name (e.g. `"A[0]"`, `"tile_buf"`).
    QString expression;
    /// @brief Explicit predecessor task ID blocking this clause (`0` for automatic conflict resolution).
    uint64_t blockerTaskId = 0;
    /// @brief Dependence direction (`in`, `out`, `inout`, `mutexinoutset`, or `depobj`).
    OmpTaskDependKind kind = OmpTaskDependKind::In;
    /// @brief True when this dependence has already been satisfied.
    bool satisfied = false;
};

/// @brief Active, suspended, or queued OpenMP task with generating/scheduling lineage, flags, dependencies, and ICVs.
struct OmpTaskInfo {
    /// @brief Runtime-assigned or canonicalized task identifier.
    uint64_t taskId = 0;
    /// @brief Parent (generating) task identifier (`0` for implicit root tasks).
    uint64_t parentTaskId = 0;
    /// @brief Generating task ID from `ompd_get_generating_task_handle` (`0` if none).
    uint64_t generatingTaskId = 0;
    /// @brief Scheduling task ID from `ompd_get_scheduling_task_handle` (`0` if none).
    uint64_t schedulingTaskId = 0;
    /// @brief Enclosing parallel team ID from `ompd_get_task_parallel_handle` (`0` if unknown).
    uint64_t teamId = 0;
    /// @brief Task entry-point instruction address from `ompd_get_task_function`.
    uint64_t entryAddress = 0;
    /// @brief Enter-frame address from `ompd_get_task_frame`.
    uint64_t enterFrameAddress = 0;
    /// @brief Exit-frame address from `ompd_get_task_frame`.
    uint64_t exitFrameAddress = 0;
    /// @brief Task execution state label (for example, `"executing"`, `"suspended"`, or `"queued"`).
    QString state;
    /// @brief Display label for the task construct or function.
    QString label;
    /// @brief Originating task-creation stack frames.
    QVector<OmpTaskFrame> creationBacktrace;
    /// @brief Explicit `depend(in|out|inout)` clauses declared on this task.
    QVector<OmpTaskDependency> dependencies;
    /// @brief Task-scoped ICV values (`ompd_scope_task` / `ompd_scope_implicit_task`).
    QVector<OmpIcvEntry> icvs;
    /// @brief Logical OpenMP thread number (`omp_get_thread_num()`), or `-1` if unbound.
    int ompThreadNum = -1;
    /// @brief True when this task is an implicit parallel-region task.
    bool isImplicit = false;
    /// @brief True for `tied` tasks (OpenMP default); false for `untied` tasks.
    bool isTied = true;
    /// @brief True when the task was created with a true `final(...)` clause.
    bool isFinal = false;
};

/// @brief Logical OpenMP thread mapped onto its debugger thread ID and Linux OS TID.
struct OmpThreadInfo {
    /// @brief Operating system LWP / thread ID.
    qint64 osTid = 0;
    /// @brief Innermost enclosing OpenMP team identifier.
    uint64_t teamId = 0;
    /// @brief Current instruction pointer address.
    uint64_t pcAddress = 0;
    /// @brief Currently executing OpenMP task ID (`0` if none).
    uint64_t activeTaskId = 0;
    /// @brief Human-readable barrier label derived from runtime frames or `ompd_get_state`.
    QString barrierLabel;
    /// @brief Active non-runtime user function name.
    QString activeFunction;
    /// @brief Active user source file path.
    QString sourceFile;
    /// @brief Full enclosing team chain from outermost (Level 1) to innermost active team.
    QVector<uint64_t> enclosingTeamIds;
    /// @brief Thread-scoped ICV values (`ompd_scope_thread`).
    QVector<OmpIcvEntry> icvs;
    /// @brief Debugger-local thread identifier (`ThreadEntry::threadId`).
    int debuggerThreadId = 0;
    /// @brief Logical OpenMP thread index within its team, or `-1` if unknown.
    int ompThreadNum = -1;
    /// @brief Nesting depth (`0` outside parallel regions, `>= 1` inside).
    int parallelLevel = 0;
    /// @brief 1-based active user source line number.
    int sourceLine = 0;
    /// @brief Classified barrier or taskwait synchronization state.
    OmpBarrierState barrierState = OmpBarrierState::None;
    /// @brief True for the primary (`omp_get_thread_num() == 0`) thread of the team.
    bool isMaster = false;
};

/// @brief OpenMP team grouping logical threads and any nested `#pragma omp parallel` child teams.
struct OmpTeamInfo {
    /// @brief Runtime or synthesized team identifier.
    uint64_t teamId = 0;
    /// @brief Parallel nesting level (`1` for top-level parallel regions, `2+` for nested teams).
    int parallelLevel = 1;
    /// @brief Outlined parallel region function or display name.
    QString regionName;
    /// @brief Source `file:line` location of the parallel region entry.
    QString sourceLocation;
    /// @brief Member threads directly active in this team.
    QVector<OmpThreadInfo> threads;
    /// @brief Enclosing parent team identifier (`0` for outermost Level-1 teams).
    uint64_t parentTeamId = 0;
    /// @brief Child teams spawned by nested `#pragma omp parallel` regions within this team.
    QVector<OmpTeamInfo> nestedTeams;
    /// @brief Parallel-scoped ICV values (`ompd_scope_parallel`).
    QVector<OmpIcvEntry> icvs;

    /// @brief Returns the number of threads in this team currently waiting at a barrier or taskwait.
    int barrierWaitingCount() const;

    /// @brief Returns total thread count across this team and all recursively nested child teams.
    int totalThreadCount() const;

    /// @brief Returns total barrier waiters across this team and all recursively nested child teams.
    int totalBarrierWaitingCount() const;

    /// @brief Returns the maximum parallel nesting depth rooted at this team.
    int maxNestingDepth() const;

    /// @brief Recursively locates this team or a descendant nested team matching `id`.
    const OmpTeamInfo* findTeamById(uint64_t id) const;
};

/// @brief Top-level logical OpenMP parallel region containing one or more (potentially nested) teams.
struct OmpParallelRegion {
    /// @brief Unique region identifier within the snapshot.
    uint64_t regionId = 0;
    /// @brief Region display name.
    QString name;
    /// @brief Source `file:line` location of the parallel construct.
    QString location;
    /// @brief Top-level teams executing inside this parallel region (with nested teams in `nestedTeams`).
    QVector<OmpTeamInfo> teams;
};

/// @brief Complete OpenMP runtime inspection snapshot returned by `OmpdInspector`.
struct OmpdSnapshot {
    /// @brief True when an OpenMP runtime (`libgomp`, `libomp`, `libiomp5`) was verified in the target process.
    bool hasOpenmpRuntime = false;
    /// @brief True when `libompd.so` (or a custom OMPD ABI table) was loaded on the host.
    bool ompdLibraryLoaded = false;
    /// @brief OMPD API version reported by `ompd_get_api_version`, or `0` when absent.
    uint64_t ompdApiVersion = 0;
    /// @brief Active inspection mode (`"libompd"` or `"gdb-fallback"`).
    QString backendMode;
    /// @brief Filesystem path or label of loaded `libompd.so`, if any.
    QString libraryPath;
    /// @brief Human-readable status or degradation diagnostic.
    QString statusMessage;
    /// @brief Discovered logical OpenMP parallel regions and (possibly nested) teams.
    QVector<OmpParallelRegion> regions;
    /// @brief Discovered active, generating, or scheduling OpenMP tasks.
    QVector<OmpTaskInfo> tasks;
    /// @brief Consolidated multi-scope ICV values across Global, Parallel, Task, and Thread scopes.
    QVector<OmpIcvEntry> icvs;
    /// @brief Tracked OpenMP lock (`omp_lock_t`, `omp_nest_lock_t`) and `#pragma omp critical` records.
    QVector<OmpLockRecord> locks;

    /// @brief Returns the total number of OpenMP threads across all regions, teams, and nested teams.
    int totalOmpThreads() const;

    /// @brief Returns the total number of threads currently stalled at OpenMP barriers (including nested teams).
    int totalBarrierWaiters() const;

    /// @brief Returns the maximum parallel nesting level observed across all regions (`0` if empty).
    int maxParallelDepth() const;

    /// @brief Returns all ICV entries matching `scope`.
    QVector<OmpIcvEntry> icvsForScope(OmpIcvScope scope) const;

    /// @brief Returns all ICV entries matching `scope` and `entityId`.
    QVector<OmpIcvEntry> icvsForEntity(OmpIcvScope scope, uint64_t entityId) const;
};

/// @brief Input context for traversing an active target process through the `omp-tools.h` OMPD ABI.
struct OmpdTargetContext {
    /// @brief Opaque debugger address-space context passed to `ompd_process_initialize`.
    ompd_address_space_context_t* addressSpaceContext = nullptr;
    /// @brief Debugger threads belonging to the target process.
    QVector<ThreadEntry> threads;
    /// @brief Optional unwound call stacks keyed by `ThreadEntry::threadId`.
    QHash<int, QVector<StackFrameEntry>> perThreadStacks;
    /// @brief Optional symbol lookup map for resolving task/parallel entry addresses.
    QHash<uint64_t, QString> symbolNameByAddress;
    /// @brief Optional OMPD host callbacks table passed to `ompd_initialize` when `useCallbacks` is true.
    ompd_callbacks_t callbacks = {};
    /// @brief When true, calls `ompd_initialize` with `callbacks` before `ompd_process_initialize`.
    bool useCallbacks = false;
};

/// @brief Move-only RAII wrapper managing `dlopen` / `dlclose` lifetime and `dlsym` ABI table of `libompd.so`.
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

    /// @brief Attempts to open `customPath` or standard host `libompd.so` locations, resolving OMPD traversal and ICV symbols.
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

    /// @brief Returns the resolved OMPD C ABI function table.
    const OmpdFunctionTable& abi() const { return m_abi; }

    /// @brief Returns true when the loaded library exports full parallel/task handle traversal symbols.
    bool hasFullTraversalAbi() const { return m_handle != nullptr && m_abi.hasCoreTraversalSymbols(); }

private:
    void* m_handle = nullptr;
    QString m_loadedPath;
    uint64_t m_apiVersion = 0;
    QString m_lastError;
    OmpdFunctionTable m_abi;
};

/// @brief OpenMP logical region, nested team, task lineage, multi-scope ICV, and barrier inspector.
/// @par Fallback & False-Positive Guard
/// When `libompd.so` is unavailable on the host, `OmpdInspector` degrades cleanly to heuristic
/// thread-stack analysis that strips `GOMP_*` / `__kmp_*` / `ompc_*` runtime frames, discovers
/// nested outlined parallel regions, and classifies barrier waits. Region synthesis is gated on
/// verified OpenMP runtime presence so pure MPI or plain C/C++ binaries never misreport helper pthreads.
class OmpdInspector {
public:
    /// @brief Constructs the inspector without invoking `dlopen`; `libompd.so` is probed lazily on first `probe()` or inspection call.
    explicit OmpdInspector(const QString& customLibraryPath = QString());

    /// @brief Constructs an inspector bound to a caller-supplied OMPD C ABI table (for embedded adapters and unit tests).
    OmpdInspector(OmpdFunctionTable customAbi,
                  uint64_t apiVersion = kOmpdApiVersion50,
                  const QString& label = QStringLiteral("custom-ompd"));

    /// @brief Default destructor.
    ~OmpdInspector() = default;

    /// @brief Probes and loads `libompd.so` (if not already probed) and returns whether OMPD is available.
    bool probe() const;

    /// @brief Returns true once `probe()` has been executed (or a custom ABI table was supplied).
    [[nodiscard]] bool isLibraryProbed() const noexcept { return m_hasCustomAbi || m_libraryProbed; }

    /// @brief Returns true if `libompd.so` (or a custom OMPD ABI table) is loaded and active.
    bool isOmpdLibraryAvailable() const { return m_hasCustomAbi || probe(); }

    /// @brief Returns the resolved path of `libompd.so`, or custom adapter label when bound to a custom ABI.
    QString loadedLibraryPath() const {
        if (m_hasCustomAbi) return m_customLabel;
        (void)probe();
        return m_library.loadedPath();
    }

    /// @brief Returns the OMPD API version reported by `ompd_get_api_version`, or `0`.
    uint64_t ompdApiVersion() const {
        if (m_hasCustomAbi) return m_customApiVersion;
        (void)probe();
        return m_library.apiVersion();
    }

    /// @brief Returns the active OMPD C ABI function table.
    const OmpdFunctionTable& ompdAbi() const {
        if (m_hasCustomAbi) return m_customAbi;
        (void)probe();
        return m_library.abi();
    }

    /// @brief Returns true when full `omp-tools.h` handle traversal entry points are available.
    bool hasFullOmpdTraversal() const { return isOmpdLibraryAvailable() && ompdAbi().hasCoreTraversalSymbols(); }

    /// @brief Returns a human-readable summary of OMPD availability and active mode.
    QString availabilitySummary() const;

    /// @brief Returns the canonical OpenMP ICV names queried across Global, Parallel, Task, and Thread scopes.
    static QStringList trackedIcvNames();

    /// @brief Returns the display name for an `OmpIcvScope` (`"Global"`, `"Parallel"`, `"Task"`, `"Thread"`).
    static QString icvScopeName(OmpIcvScope scope);

    /// @brief Parses a textual scope label into `OmpIcvScope`.
    static OmpIcvScope parseIcvScope(const QString& text);

    /// @brief Returns true when `functionName` is internal OpenMP runtime boilerplate (`GOMP_*`, `__kmp_*`, `ompc_*`, etc.).
    static bool isOpenMpRuntimeFrame(const QString& functionName);

    /// @brief Collapses contiguous runs of internal OpenMP runtime frames in `frames` into compact summary markers.
    static QVector<StackFrameEntry> collapseRuntimeFrames(const QVector<StackFrameEntry>& frames,
                                                          int* outCollapsedCount = nullptr);

    /// @brief Classifies barrier, reduction, or taskwait synchronization state from a thread's unwound `frames`.
    static OmpBarrierState classifyBarrierFromFrames(const QVector<StackFrameEntry>& frames,
                                                     QString* outLabel = nullptr);

    /// @brief Returns the short UI badge text corresponding to `state`.
    static QString barrierBadgeText(OmpBarrierState state);

    /// @brief Returns true if `loadedLibraries` contains a recognized OpenMP runtime (`libgomp`, `libomp`, or `libiomp5`).
    static bool hasOpenMpLibrary(const QStringList& loadedLibraries);

    /// @brief Detects whether target `pid` (via `/proc/<pid>/maps`) or ELF `binaryPath` links an OpenMP runtime shared library.
    static bool detectOpenMpRuntimeForTarget(const QString& binaryPath, qint64 pid = 0);

    /// @brief Traverses live OMPD handles (`address_space` -> `thread` -> enclosing `parallel` chain -> generating/scheduling `task` handles) and queries multi-scope ICVs.
    OmpdSnapshot inspectFromOmpdAddressSpace(const OmpdTargetContext& ctx) const;

    /// @brief Builds an `OmpdSnapshot` from debugger `threads` and `perThreadStacks` (including nested outlined parallel teams).
    OmpdSnapshot inspectFromDebuggerThreads(const QVector<ThreadEntry>& threads,
                                            const QHash<int, QVector<StackFrameEntry>>& perThreadStacks,
                                            bool targetHasOpenMpRuntime = false,
                                            const QStringList& loadedLibraries = {}) const;

    /// @brief Parses a structured JSON OMPD telemetry payload (`jsonUtf8`) into an `OmpdSnapshot`, including nested teams, task lineage, and multi-scope ICVs.
    static OmpdSnapshot parseStructuredOmpdJson(const QByteArray& jsonUtf8, bool ompdLoaded = true);

private:
    QString m_customLibraryPath;
    QString m_customLabel;
    uint64_t m_customApiVersion = 0;
    mutable OmpdLibraryHandle m_library;
    OmpdFunctionTable m_customAbi;
    mutable bool m_libraryProbed = false;
    bool m_hasCustomAbi = false;
};

}  // namespace gridlock::core::hpc
