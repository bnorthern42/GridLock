/// @file ThreadAffinityProbe.hpp
/// @brief Single-host Linux `/proc/<pid>/task/<tid>/stat`, `sched_getaffinity`, and `/sys/devices/system/node` OpenMP CPU/NUMA affinity probe.

#pragma once

#include <QHash>
#include <QString>
#include <QVector>

#include "OmpdInspector.hpp"

namespace gridlock::core::hpc {

/// @brief Local host NUMA node topology parsed from `/sys/devices/system/node/node*/cpulist`.
struct NumaTopology {
    /// @brief Maps logical CPU core ID to its owning NUMA node ID.
    QHash<int, int> cpuToNode;
    /// @brief Sorted list of logical CPU IDs discovered across all NUMA nodes.
    QVector<int> onlineCpus;
    /// @brief Number of NUMA nodes discovered (`>= 1` when host CPUs are known).
    int nodeCount = 0;
    /// @brief Total logical CPUs discovered on the local host.
    int totalLogicalCpus = 0;

    /// @brief Returns the NUMA node owning `cpuId`, or `-1` if unknown.
    int nodeForCpu(int cpuId) const;
};

/// @brief Classified CPU/NUMA pinning health for an OpenMP thread on the local host.
enum class OmpAffinityStatus {
    Unknown,           ///< Live `/proc` or affinity data unavailable for this thread.
    Pinned,            ///< Thread is pinned to a single logical CPU core with no contention.
    NodeBound,         ///< Thread is constrained to a single NUMA node with no oversubscription.
    UnboundMigration,  ///< Thread is allowed across multiple NUMA nodes / full machine or migrated CPUs.
    Oversubscribed     ///< Multiple OpenMP threads share the same active CPU core or exceed allowed cores.
};

/// @brief Sampled CPU core, NUMA node, allowed CPU mask, and migration/oversubscription status for one thread.
struct ThreadAffinityInfo {
    /// @brief Linux OS LWP / thread ID.
    qint64 osTid = 0;
    /// @brief Sorted logical CPU IDs allowed by `sched_getaffinity` or `/proc/.../status`.
    QVector<int> allowedCpus;
    /// @brief Sorted NUMA node IDs spanned by `allowedCpus`.
    QVector<int> allowedNumaNodes;
    /// @brief Compact display label (e.g. `"CPU 2 / NUMA 0 (pinned)"`, `"CPU 2 / NUMA 0 [OVERSUBSCRIBED x2]"`).
    QString summaryLabel;
    /// @brief Detailed tooltip string including allowed CPU list and migration history.
    QString detailTooltip;
    /// @brief Debugger-local thread identifier (`ThreadEntry::threadId`).
    int debuggerThreadId = 0;
    /// @brief Logical OpenMP thread number (`omp_get_thread_num()`), or `-1` if unknown.
    int ompThreadNum = -1;
    /// @brief Current logical CPU core from `/proc/<pid>/task/<tid>/stat` field 39 (`processor`), or `-1`.
    int activeCpu = -1;
    /// @brief NUMA node ID owning `activeCpu`, or `-1` if unknown.
    int activeNumaNode = -1;
    /// @brief Previously observed logical CPU core from the prior refresh, or `-1`.
    int previousCpu = -1;
    /// @brief Number of OpenMP threads currently running on `activeCpu`.
    int sharingThreadCount = 0;
    /// @brief Classified pinning health status.
    OmpAffinityStatus status = OmpAffinityStatus::Unknown;
    /// @brief True when `activeCpu` changed relative to `previousCpu`.
    bool migratedSinceLastSample = false;
    /// @brief True when `activeCpu` migrated across distinct NUMA nodes.
    bool crossNumaMigrated = false;
};

/// @brief Consolidated single-host CPU/NUMA pinning report across all inspected OpenMP threads.
struct AffinityReport {
    /// @brief Local target PID probed (`0` if synthetic or unprobed).
    qint64 pid = 0;
    /// @brief Local NUMA topology snapshot used to resolve CPU -> NUMA node mappings.
    NumaTopology topology;
    /// @brief Per-thread affinity samples and classifications.
    QVector<ThreadAffinityInfo> threads;
    /// @brief Count of inspected OpenMP threads currently scheduled on each logical CPU ID.
    QHash<int, int> activeCountByCpu;
    /// @brief Number of threads classified as `OmpAffinityStatus::Oversubscribed`.
    int oversubscribedThreadCount = 0;
    /// @brief Number of threads classified as `OmpAffinityStatus::UnboundMigration`.
    int unboundOrMigratedCount = 0;
    /// @brief True when at least one thread yielded live or fixture affinity data.
    bool hasAffinityData = false;

    /// @brief Looks up affinity info by Linux OS TID (`nullptr` if absent).
    const ThreadAffinityInfo* findByOsTid(qint64 osTid) const;

    /// @brief Looks up affinity info by debugger thread ID (`nullptr` if absent).
    const ThreadAffinityInfo* findByDebuggerTid(int debuggerThreadId) const;
};

/// @brief Single-host Linux CPU core and NUMA pinning probe for OpenMP threads.
class ThreadAffinityProbe {
public:
    /// @brief Parses field 39 (`processor`) from `/proc/<pid>/task/<tid>/stat`, handling spaces/parens in `comm`.
    static int parseProcStatProcessor(const QByteArray& statContents);

    /// @brief Parses a Linux sysfs/procfs CPU list string (e.g. `"0-3,8-11"`) into sorted unique CPU IDs.
    static QVector<int> parseCpuList(const QString& cpuListText);

    /// @brief Formats sorted CPU IDs into compact Linux cpulist notation (e.g. `{0,1,2,3,8,9}` -> `"0-3,8-9"`).
    static QString formatCpuList(const QVector<int>& cpus);

    /// @brief Parses `Cpus_allowed_list:` from `/proc/<pid>/task/<tid>/status`.
    static QVector<int> parseProcStatusCpusAllowedList(const QByteArray& statusContents);

    /// @brief Reads `/sys/devices/system/node/node*/cpulist` into a `NumaTopology`.
    static NumaTopology loadNumaTopology(
        const QString& sysNodeRoot = QStringLiteral("/sys/devices/system/node"));

    /// @brief Queries `sched_getaffinity` for a local Linux `tid` (`0` for calling thread).
    static QVector<int> querySchedAffinity(qint64 tid);

    /// @brief Classifies oversubscription, unbound masks, and CPU/NUMA migration across `rawSamples`.
    static AffinityReport analyzeAffinity(const QVector<ThreadAffinityInfo>& rawSamples,
                                          const NumaTopology& topology,
                                          const QHash<qint64, int>& previousCpuByTid = {});

    /// @brief Probes `/proc/<pid>/task/<tid>/stat`, `sched_getaffinity`, and `/sys/devices/system/node` for `ompThreads`.
    static AffinityReport probeProcessThreads(
        qint64 pid,
        const QVector<OmpThreadInfo>& ompThreads,
        const QHash<qint64, int>& previousCpuByTid = {},
        const QString& procRoot = QStringLiteral("/proc"),
        const QString& sysNodeRoot = QStringLiteral("/sys/devices/system/node"));

    /// @brief Collects all unique `OmpThreadInfo` records from an `OmpdSnapshot` and probes their local CPU/NUMA affinity.
    static AffinityReport probeSnapshot(
        qint64 pid,
        const OmpdSnapshot& snapshot,
        const QHash<qint64, int>& previousCpuByTid = {},
        const QString& procRoot = QStringLiteral("/proc"),
        const QString& sysNodeRoot = QStringLiteral("/sys/devices/system/node"));

    /// @brief Returns a short badge label for `status`.
    static QString statusLabel(OmpAffinityStatus status);
};

}  // namespace gridlock::core::hpc
