/// @file ThreadAffinityProbe.cpp
/// @brief Implementation of single-host Linux `/proc`, `sched_getaffinity`, and sysfs NUMA probing for OpenMP threads.

#include "ThreadAffinityProbe.hpp"

#include <algorithm>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <utility>

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSet>

#ifdef __linux__
#include <sched.h>
#include <sys/types.h>
#endif

namespace gridlock::core::hpc {

namespace {

constexpr int kMaxSingleHostThreads = 1024;
constexpr int kMaxCpuCount = 4096;

void collectSnapshotThreads(const OmpTeamInfo& team,
                            QSet<qint64>& seenOsTids,
                            QSet<int>& seenDbgTids,
                            QVector<OmpThreadInfo>& out) {
    for (const auto& th : team.threads) {
        if (out.size() >= kMaxSingleHostThreads) return;
        if (th.osTid > 0) {
            if (seenOsTids.contains(th.osTid)) continue;
            seenOsTids.insert(th.osTid);
        } else if (th.debuggerThreadId > 0) {
            if (seenDbgTids.contains(th.debuggerThreadId)) continue;
            seenDbgTids.insert(th.debuggerThreadId);
        }
        out.append(th);
    }
    for (const auto& child : team.nestedTeams) {
        collectSnapshotThreads(child, seenOsTids, seenDbgTids, out);
    }
}

QByteArray readSmallFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return f.read(65536);
}

#ifdef __linux__
struct CpuSetDeleter {
    void operator()(cpu_set_t* ptr) const noexcept {
        if (ptr) CPU_FREE(ptr);
    }
};
#endif

NumaTopology loadHostNumaTopologyCached(const QString& sysNodeRoot) {
    if (sysNodeRoot != QLatin1String("/sys/devices/system/node")) {
        return ThreadAffinityProbe::loadNumaTopology(sysNodeRoot);
    }
    static std::mutex s_cacheMu;
    static std::optional<NumaTopology> s_cachedHostTopo = std::nullopt;
    std::lock_guard<std::mutex> lock(s_cacheMu);
    if (!s_cachedHostTopo.has_value()) {
        s_cachedHostTopo = ThreadAffinityProbe::loadNumaTopology(sysNodeRoot);
    }
    return *s_cachedHostTopo;
}

}  // namespace

int NumaTopology::nodeForCpu(int cpuId) const {
    if (cpuId < 0) return -1;
    const auto it = cpuToNode.constFind(cpuId);
    return (it != cpuToNode.constEnd()) ? it.value() : -1;
}

const ThreadAffinityInfo* AffinityReport::findByOsTid(qint64 osTid) const {
    if (osTid <= 0) return nullptr;
    for (const auto& th : threads) {
        if (th.osTid == osTid) return &th;
    }
    return nullptr;
}

const ThreadAffinityInfo* AffinityReport::findByDebuggerTid(int debuggerThreadId) const {
    if (debuggerThreadId <= 0) return nullptr;
    for (const auto& th : threads) {
        if (th.debuggerThreadId == debuggerThreadId) return &th;
    }
    return nullptr;
}

int ThreadAffinityProbe::parseProcStatProcessor(const QByteArray& statContents) {
    if (statContents.isEmpty()) return -1;
    // Field 2 `(comm)` may contain spaces and parentheses; locate the final `)`.
    const qsizetype rparen = statContents.lastIndexOf(')');
    if (rparen < 0 || rparen + 2 >= statContents.size()) return -1;

    const QByteArray tail = statContents.mid(rparen + 1).trimmed();
    const QList<QByteArray> fields = tail.split(' ');
    QList<QByteArray> nonEmpty;
    nonEmpty.reserve(fields.size());
    for (const QByteArray& tok : fields) {
        if (!tok.isEmpty()) nonEmpty.append(tok);
    }
    // Field 3 (`state`) is index 0 after `)`; field 39 (`processor`) is index 36.
    constexpr qsizetype kProcessorIndex = 36;
    if (nonEmpty.size() <= kProcessorIndex) return -1;
    bool ok = false;
    const int cpu = nonEmpty.at(kProcessorIndex).toInt(&ok);
    return (ok && cpu >= 0 && cpu < kMaxCpuCount) ? cpu : -1;
}

QVector<int> ThreadAffinityProbe::parseCpuList(const QString& cpuListText) {
    QVector<int> cpus;
    const QString trimmed = cpuListText.trimmed();
    if (trimmed.isEmpty()) return cpus;

    QSet<int> seen;
    const QStringList parts = trimmed.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        const QString tok = part.trimmed();
        const qsizetype dash = tok.indexOf(QLatin1Char('-'));
        if (dash >= 0) {
            bool okLo = false;
            bool okHi = false;
            const int lo = tok.left(dash).trimmed().toInt(&okLo);
            const int hi = tok.mid(dash + 1).trimmed().toInt(&okHi);
            if (!okLo || !okHi || lo < 0 || hi < lo || hi >= kMaxCpuCount) continue;
            for (int c = lo; c <= hi; ++c) {
                if (!seen.contains(c)) {
                    seen.insert(c);
                    cpus.append(c);
                }
            }
        } else {
            bool ok = false;
            const int c = tok.toInt(&ok);
            if (ok && c >= 0 && c < kMaxCpuCount && !seen.contains(c)) {
                seen.insert(c);
                cpus.append(c);
            }
        }
    }
    std::sort(cpus.begin(), cpus.end());
    return cpus;
}

QString ThreadAffinityProbe::formatCpuList(const QVector<int>& cpus) {
    if (cpus.isEmpty()) return {};
    QVector<int> sorted = cpus;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

    QStringList ranges;
    int runStart = sorted.first();
    int runEnd = runStart;
    for (qsizetype i = 1; i < sorted.size(); ++i) {
        if (sorted.at(i) == runEnd + 1) {
            runEnd = sorted.at(i);
        } else {
            ranges.append((runStart == runEnd) ? QString::number(runStart)
                                               : QStringLiteral("%1-%2").arg(runStart).arg(runEnd));
            runStart = sorted.at(i);
            runEnd = runStart;
        }
    }
    ranges.append((runStart == runEnd) ? QString::number(runStart)
                                       : QStringLiteral("%1-%2").arg(runStart).arg(runEnd));
    return ranges.join(QLatin1Char(','));
}

QVector<int> ThreadAffinityProbe::parseProcStatusCpusAllowedList(const QByteArray& statusContents) {
    if (statusContents.isEmpty()) return {};
    const QList<QByteArray> lines = statusContents.split('\n');
    for (const QByteArray& rawLine : lines) {
        if (rawLine.startsWith("Cpus_allowed_list:")) {
            const QString rhs = QString::fromLatin1(rawLine.mid(18)).trimmed();
            return parseCpuList(rhs);
        }
    }
    return {};
}

NumaTopology ThreadAffinityProbe::loadNumaTopology(const QString& sysNodeRoot) {
    NumaTopology topo;
    QDir rootDir(sysNodeRoot);
    QSet<int> onlineSet;

    if (rootDir.exists()) {
        static const QRegularExpression kNodeRe(QStringLiteral("^node([0-9]+)$"));
        const QStringList entries = rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        int discoveredNodes = 0;
        for (const QString& name : entries) {
            const QRegularExpressionMatch m = kNodeRe.match(name);
            if (!m.hasMatch()) continue;
            bool ok = false;
            const int nodeId = m.captured(1).toInt(&ok);
            if (!ok || nodeId < 0) continue;

            const QByteArray raw = readSmallFile(rootDir.filePath(name + QStringLiteral("/cpulist")));
            const QVector<int> nodeCpus = parseCpuList(QString::fromLatin1(raw));
            if (nodeCpus.isEmpty()) continue;

            ++discoveredNodes;
            for (int cpu : nodeCpus) {
                topo.cpuToNode.insert(cpu, nodeId);
                onlineSet.insert(cpu);
            }
        }
        topo.nodeCount = discoveredNodes;
    }

    if (onlineSet.isEmpty()) {
        const unsigned int hw = std::thread::hardware_concurrency();
        const int fallbackCount = (hw > 0 && hw <= static_cast<unsigned int>(kMaxCpuCount))
                                      ? static_cast<int>(hw)
                                      : 1;
        topo.nodeCount = 1;
        for (int c = 0; c < fallbackCount; ++c) {
            topo.cpuToNode.insert(c, 0);
            onlineSet.insert(c);
        }
    }

    topo.onlineCpus.reserve(onlineSet.size());
    for (int c : std::as_const(onlineSet)) topo.onlineCpus.append(c);
    std::sort(topo.onlineCpus.begin(), topo.onlineCpus.end());
    topo.totalLogicalCpus = topo.onlineCpus.size();
    return topo;
}

QVector<int> ThreadAffinityProbe::querySchedAffinity(qint64 tid) {
    QVector<int> cpus;
#ifdef __linux__
    if (tid < 0 || tid > static_cast<qint64>((std::numeric_limits<pid_t>::max)())) {
        return cpus;
    }
    // Allocate dynamically up to kMaxCpuCount so kernels with NR_CPUS > 1024 succeed cleanly.
    const size_t setSize = CPU_ALLOC_SIZE(kMaxCpuCount);
    std::unique_ptr<cpu_set_t, CpuSetDeleter> mask(CPU_ALLOC(kMaxCpuCount));
    if (!mask) return cpus;
    CPU_ZERO_S(setSize, mask.get());
    if (::sched_getaffinity(static_cast<pid_t>(tid), setSize, mask.get()) != 0) {
        return cpus;
    }
    for (int c = 0; c < kMaxCpuCount; ++c) {
        if (CPU_ISSET_S(static_cast<size_t>(c), setSize, mask.get())) cpus.append(c);
    }
#else
    Q_UNUSED(tid);
#endif
    return cpus;
}

QString ThreadAffinityProbe::statusLabel(OmpAffinityStatus status) {
    switch (status) {
        case OmpAffinityStatus::Pinned: return QStringLiteral("pinned");
        case OmpAffinityStatus::NodeBound: return QStringLiteral("node-bound");
        case OmpAffinityStatus::UnboundMigration: return QStringLiteral("unbound/migrated");
        case OmpAffinityStatus::Oversubscribed: return QStringLiteral("oversubscribed");
        case OmpAffinityStatus::Unknown: return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}

AffinityReport ThreadAffinityProbe::analyzeAffinity(const QVector<ThreadAffinityInfo>& rawSamples,
                                                    const NumaTopology& topology,
                                                    const QHash<qint64, int>& previousCpuByTid) {
    AffinityReport report;
    report.topology = topology;
    report.threads = rawSamples;

    QHash<int, int> pinnedTargetCount;
    QSet<int> unionAllowedCpus;
    int threadsWithMask = 0;

    for (qsizetype i = 0; i < report.threads.size(); ++i) {
        ThreadAffinityInfo& info = report.threads[i];
        if (info.activeCpu >= 0) {
            report.hasAffinityData = true;
            report.activeCountByCpu[info.activeCpu] = report.activeCountByCpu.value(info.activeCpu, 0) + 1;
            if (info.activeNumaNode < 0) {
                info.activeNumaNode = topology.nodeForCpu(info.activeCpu);
            }
        }
        if (!info.allowedCpus.isEmpty()) {
            report.hasAffinityData = true;
            ++threadsWithMask;
            std::sort(info.allowedCpus.begin(), info.allowedCpus.end());
            info.allowedCpus.erase(std::unique(info.allowedCpus.begin(), info.allowedCpus.end()),
                                   info.allowedCpus.end());
            if (info.allowedCpus.size() == 1) {
                const int onlyCpu = info.allowedCpus.first();
                pinnedTargetCount[onlyCpu] = pinnedTargetCount.value(onlyCpu, 0) + 1;
            }
            QSet<int> nodes;
            for (int c : std::as_const(info.allowedCpus)) {
                unionAllowedCpus.insert(c);
                const int n = topology.nodeForCpu(c);
                if (n >= 0) nodes.insert(n);
            }
            info.allowedNumaNodes.clear();
            for (int n : std::as_const(nodes)) info.allowedNumaNodes.append(n);
            std::sort(info.allowedNumaNodes.begin(), info.allowedNumaNodes.end());
        }

        if (info.osTid > 0 && previousCpuByTid.contains(info.osTid)) {
            info.previousCpu = previousCpuByTid.value(info.osTid, -1);
            if (info.previousCpu >= 0 && info.activeCpu >= 0 && info.previousCpu != info.activeCpu) {
                info.migratedSinceLastSample = true;
                const int prevNode = topology.nodeForCpu(info.previousCpu);
                info.crossNumaMigrated = (prevNode >= 0 && info.activeNumaNode >= 0 && prevNode != info.activeNumaNode);
            }
        }
    }

    const bool poolOversubscribed = (threadsWithMask > 1 && !unionAllowedCpus.isEmpty() &&
                                     threadsWithMask > unionAllowedCpus.size());

    for (qsizetype i = 0; i < report.threads.size(); ++i) {
        ThreadAffinityInfo& info = report.threads[i];
        const int activeSharing = (info.activeCpu >= 0) ? report.activeCountByCpu.value(info.activeCpu, 0) : 0;
        const int pinnedSharing =
            (info.allowedCpus.size() == 1) ? pinnedTargetCount.value(info.allowedCpus.first(), 0) : 0;
        info.sharingThreadCount = (std::max)(activeSharing, pinnedSharing);

        const bool isOversubscribed =
            (activeSharing > 1) || (pinnedSharing > 1) || poolOversubscribed;
        const bool spansMultipleNuma = (info.allowedNumaNodes.size() > 1);
        const bool fullHostUnbound =
            (topology.totalLogicalCpus > 1 && info.allowedCpus.size() >= topology.totalLogicalCpus);
        const bool isUnboundOrMigrated =
            info.migratedSinceLastSample || spansMultipleNuma || fullHostUnbound;

        if (info.activeCpu < 0 && info.allowedCpus.isEmpty()) {
            info.status = OmpAffinityStatus::Unknown;
        } else if (isOversubscribed) {
            info.status = OmpAffinityStatus::Oversubscribed;
            ++report.oversubscribedThreadCount;
        } else if (isUnboundOrMigrated) {
            info.status = OmpAffinityStatus::UnboundMigration;
            ++report.unboundOrMigratedCount;
        } else if (info.allowedCpus.size() == 1) {
            info.status = OmpAffinityStatus::Pinned;
        } else if (!info.allowedCpus.isEmpty() &&
                   (info.allowedNumaNodes.size() == 1 || topology.nodeCount <= 1)) {
            info.status = OmpAffinityStatus::NodeBound;
        } else {
            info.status = OmpAffinityStatus::Unknown;
        }

        const QString cpuPart = (info.activeCpu >= 0)
                                    ? QStringLiteral("CPU %1").arg(info.activeCpu)
                                    : QStringLiteral("CPU ?");
        const QString numaPart = (info.activeNumaNode >= 0)
                                     ? QStringLiteral("NUMA %1").arg(info.activeNumaNode)
                                     : QStringLiteral("NUMA ?");
        const QString baseLoc = QStringLiteral("%1 / %2").arg(cpuPart).arg(numaPart);

        switch (info.status) {
            case OmpAffinityStatus::Pinned:
                info.summaryLabel = QStringLiteral("%1 (pinned)").arg(baseLoc);
                break;
            case OmpAffinityStatus::NodeBound:
                info.summaryLabel = QStringLiteral("%1 (node-bound)").arg(baseLoc);
                break;
            case OmpAffinityStatus::Oversubscribed:
                if (activeSharing > 1 || pinnedSharing > 1) {
                    info.summaryLabel =
                        QStringLiteral("%1 [OVERSUBSCRIBED x%2]").arg(baseLoc).arg(info.sharingThreadCount);
                } else {
                    info.summaryLabel = QStringLiteral("%1 [OVERSUBSCRIBED %2T/%3C]")
                                            .arg(baseLoc)
                                            .arg(threadsWithMask)
                                            .arg(unionAllowedCpus.size());
                }
                break;
            case OmpAffinityStatus::UnboundMigration:
                if (info.crossNumaMigrated) {
                    info.summaryLabel = QStringLiteral("%1 [CROSS-NUMA MIGRATED %2->%3]")
                                            .arg(baseLoc)
                                            .arg(info.previousCpu)
                                            .arg(info.activeCpu);
                } else if (info.migratedSinceLastSample) {
                    info.summaryLabel = QStringLiteral("%1 [MIGRATED %2->%3]")
                                            .arg(baseLoc)
                                            .arg(info.previousCpu)
                                            .arg(info.activeCpu);
                } else {
                    info.summaryLabel = QStringLiteral("%1 [UNBOUND]").arg(baseLoc);
                }
                break;
            case OmpAffinityStatus::Unknown:
                info.summaryLabel = (info.activeCpu >= 0) ? baseLoc : QString();
                break;
        }

        QStringList details;
        if (!info.summaryLabel.isEmpty()) details.append(info.summaryLabel);
        if (!info.allowedCpus.isEmpty()) {
            details.append(QStringLiteral("Allowed CPUs: %1 (%2 core(s))")
                               .arg(formatCpuList(info.allowedCpus))
                               .arg(info.allowedCpus.size()));
        }
        if (!info.allowedNumaNodes.isEmpty()) {
            details.append(QStringLiteral("Allowed NUMA nodes: %1")
                               .arg(formatCpuList(info.allowedNumaNodes)));
        }
        if (info.migratedSinceLastSample) {
            details.append(QStringLiteral("Previous CPU: %1 -> Current CPU: %2")
                               .arg(info.previousCpu)
                               .arg(info.activeCpu));
        }
        info.detailTooltip = details.join(QLatin1Char('\n'));
    }

    return report;
}

AffinityReport ThreadAffinityProbe::probeProcessThreads(qint64 pid,
                                                        const QVector<OmpThreadInfo>& ompThreads,
                                                        const QHash<qint64, int>& previousCpuByTid,
                                                        const QString& procRoot,
                                                        const QString& sysNodeRoot) {
    if (pid <= 0 || ompThreads.isEmpty()) {
        AffinityReport empty;
        empty.pid = pid;
        return empty;
    }

    const NumaTopology topology = loadHostNumaTopologyCached(sysNodeRoot);
    const bool isRealProc = (procRoot == QLatin1String("/proc"));
    const std::span<const OmpThreadInfo> boundedThreads(
        ompThreads.constData(),
        static_cast<size_t>((std::min)(ompThreads.size(), static_cast<qsizetype>(kMaxSingleHostThreads))));

    QVector<ThreadAffinityInfo> rawSamples;
    rawSamples.reserve(static_cast<qsizetype>(boundedThreads.size()));

    for (const auto& th : boundedThreads) {
        ThreadAffinityInfo sample;
        sample.debuggerThreadId = th.debuggerThreadId;
        sample.osTid = th.osTid;
        sample.ompThreadNum = th.ompThreadNum;

        if (th.osTid > 0) {
            const QString taskDir = QStringLiteral("%1/%2/task/%3").arg(procRoot).arg(pid).arg(th.osTid);
            const QByteArray statBytes = readSmallFile(taskDir + QStringLiteral("/stat"));
            // If /proc/<pid>/task/<tid>/stat vanished mid-scan (ENOENT), avoid global sched_getaffinity(tid)
            // which could race against TID reuse in an unrelated process.
            if (!statBytes.isEmpty()) {
                sample.activeCpu = parseProcStatProcessor(statBytes);
                if (isRealProc) {
                    sample.allowedCpus = querySchedAffinity(th.osTid);
                }
                if (sample.allowedCpus.isEmpty()) {
                    const QByteArray statusBytes = readSmallFile(taskDir + QStringLiteral("/status"));
                    sample.allowedCpus = parseProcStatusCpusAllowedList(statusBytes);
                }
            }
        }
        rawSamples.append(std::move(sample));
    }

    AffinityReport report = analyzeAffinity(rawSamples, topology, previousCpuByTid);
    report.pid = pid;
    return report;
}

AffinityReport ThreadAffinityProbe::probeSnapshot(qint64 pid,
                                                  const OmpdSnapshot& snapshot,
                                                  const QHash<qint64, int>& previousCpuByTid,
                                                  const QString& procRoot,
                                                  const QString& sysNodeRoot) {
    QVector<OmpThreadInfo> allThreads;
    QSet<qint64> seenOsTids;
    QSet<int> seenDbgTids;
    for (const auto& reg : snapshot.regions) {
        for (const auto& team : reg.teams) {
            collectSnapshotThreads(team, seenOsTids, seenDbgTids, allThreads);
        }
    }
    return probeProcessThreads(pid, allThreads, previousCpuByTid, procRoot, sysNodeRoot);
}

}  // namespace gridlock::core::hpc
