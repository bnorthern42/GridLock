/**
 * @file HardwareTopologyProbe.cpp
 * @brief Implementation of `HardwareTopologyProbe` (`libhwloc` + Linux `/sys` & `/proc` fallback)
 *        and single-host (`<= 256`) oversubscription, cross-socket NUMA, and PCIe locality auditing.
 */

#include "HardwareTopologyProbe.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <mutex>
#include <utility>

#if defined(GRIDLOCK_HAS_HWLOC) && GRIDLOCK_HAS_HWLOC
#include <hwloc.h>
#endif

namespace gridlock::core::hpc {

namespace {

QString readTrimmedFile(const QString& path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
  return QString::fromUtf8(f.read(65536)).trimmed();
}

int parseStatLastCpu(const QString& statText) {
  const int closeParen = statText.lastIndexOf(QLatin1Char(')'));
  if (closeParen < 0) return -1;
  const QStringList fields = statText.mid(closeParen + 1).trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
  // Field 39 (1-based) in /proc/<pid>/stat is index 36 after ')'.
  if (fields.size() <= 36) return -1;
  bool ok = false;
  const int cpu = fields[36].toInt(&ok);
  return ok ? cpu : -1;
}

QString classifyPciClassCode(const QString& classHex) {
  const QString norm = classHex.trimmed().toLower();
  if (norm.startsWith(QStringLiteral("0x0300")) || norm.startsWith(QStringLiteral("0x0302"))) {
    return QStringLiteral("GPU");
  }
  if (norm.startsWith(QStringLiteral("0x0207"))) {
    return QStringLiteral("InfiniBand");
  }
  if (norm.startsWith(QStringLiteral("0x0200")) || norm.startsWith(QStringLiteral("0x0280"))) {
    return QStringLiteral("NIC");
  }
  return {};
}

}  // namespace

int HardwareTopology::numaDistance(int fromNode, int toNode) const noexcept {
  if (fromNode == toNode) return 10;
  for (const auto& n : numaNodes) {
    if (n.nodeId == fromNode && toNode >= 0 && toNode < n.distances.size()) {
      return n.distances[toNode];
    }
  }
  return 20;
}

QString HardwareTopology::localPcieSummary(int numaNodeId) const {
  if (numaNodeId < 0 || pcieDevices.isEmpty()) return {};
  QStringList kinds;
  for (const auto& dev : pcieDevices) {
    if (dev.numaNodeId == numaNodeId && !kinds.contains(dev.deviceKind)) {
      kinds << dev.deviceKind;
    }
  }
  return kinds.isEmpty() ? QString() : (kinds.join(QLatin1Char('/')) + QStringLiteral(" local"));
}

bool HardwareTopologyProbe::isHwlocCompiledIn() noexcept {
#if defined(GRIDLOCK_HAS_HWLOC) && GRIDLOCK_HAS_HWLOC
  return true;
#else
  return false;
#endif
}

QVector<int> HardwareTopologyProbe::parseCpuRangeList(const QString& text) {
  QSet<int> cpus;
  const QStringList parts = text.trimmed().split(QLatin1Char(','), Qt::SkipEmptyParts);
  for (const QString& part : parts) {
    const QString tok = part.trimmed();
    const int dash = tok.indexOf(QLatin1Char('-'));
    if (dash > 0) {
      bool okA = false, okB = false;
      const int a = tok.left(dash).toInt(&okA);
      const int b = tok.mid(dash + 1).toInt(&okB);
      if (okA && okB && a >= 0 && b >= a && (b - a) <= 4096) {
        for (int c = a; c <= b; ++c) cpus.insert(c);
      }
    } else {
      bool ok = false;
      const int c = tok.toInt(&ok);
      if (ok && c >= 0) cpus.insert(c);
    }
  }
  QVector<int> out = QVector<int>(cpus.begin(), cpus.end());
  std::sort(out.begin(), out.end());
  return out;
}

HardwareTopology HardwareTopologyProbe::probeHostTopology() {
#if defined(GRIDLOCK_HAS_HWLOC) && GRIDLOCK_HAS_HWLOC
  hwloc_topology_t topo = nullptr;
  if (hwloc_topology_init(&topo) == 0) {
    hwloc_topology_set_io_types_filter(topo, HWLOC_TYPE_FILTER_KEEP_IMPORTANT);
    if (hwloc_topology_load(topo) == 0) {
      HardwareTopology result;
      result.valid = true;
      result.usedHwloc = true;
      const int nPu = hwloc_get_nbobjs_by_type(topo, HWLOC_OBJ_PU);
      const int nNuma = hwloc_get_nbobjs_by_type(topo, HWLOC_OBJ_NUMANODE);
      const int nPkg = hwloc_get_nbobjs_by_type(topo, HWLOC_OBJ_PACKAGE);
      const int nL3 = hwloc_get_nbobjs_by_type(topo, HWLOC_OBJ_L3CACHE);
      const int nCore = hwloc_get_nbobjs_by_type(topo, HWLOC_OBJ_CORE);
      result.socketCount = (std::max)(1, nPkg);
      result.numaNodeCount = (std::max)(1, nNuma);
      result.l3DomainCount = (std::max)(1, nL3);
      result.physicalCoreCount = (std::max)(1, nCore);
      result.logicalPuCount = (std::max)(1, nPu);

      for (int i = 0; i < nNuma; ++i) {
        hwloc_obj_t nodeObj = hwloc_get_obj_by_type(topo, HWLOC_OBJ_NUMANODE, static_cast<unsigned>(i));
        if (!nodeObj) continue;
        NumaNodeInfo ni;
        ni.nodeId = static_cast<int>(nodeObj->os_index);
        unsigned puIdx = 0;
        hwloc_bitmap_foreach_begin(puIdx, nodeObj->cpuset) {
          ni.logicalPUs.append(static_cast<int>(puIdx));
        } hwloc_bitmap_foreach_end();
        result.numaNodes.append(std::move(ni));
      }

      for (int i = 0; i < nPu; ++i) {
        hwloc_obj_t puObj = hwloc_get_obj_by_type(topo, HWLOC_OBJ_PU, static_cast<unsigned>(i));
        if (!puObj) continue;
        LogicalPuInfo info;
        info.puId = static_cast<int>(puObj->os_index);
        if (hwloc_obj_t pkg = hwloc_get_ancestor_obj_by_type(topo, HWLOC_OBJ_PACKAGE, puObj)) {
          info.socketId = static_cast<int>(pkg->logical_index);
        }
        if (hwloc_obj_t l3 = hwloc_get_ancestor_obj_by_type(topo, HWLOC_OBJ_L3CACHE, puObj)) {
          info.l3DomainId = static_cast<int>(l3->logical_index);
        }
        if (hwloc_obj_t core = hwloc_get_ancestor_obj_by_type(topo, HWLOC_OBJ_CORE, puObj)) {
          info.coreId = static_cast<int>(core->logical_index);
        }
        for (const auto& nn : std::as_const(result.numaNodes)) {
          if (nn.logicalPUs.contains(info.puId)) {
            info.numaNodeId = nn.nodeId;
            break;
          }
        }
        result.puById.insert(info.puId, info);
      }

      hwloc_obj_t pci = nullptr;
      while ((pci = hwloc_get_next_pcidev(topo, pci)) != nullptr) {
        const unsigned classId = pci->attr ? pci->attr->pcidev.class_id : 0u;
        const QString kind = (classId == 0x0300u || classId == 0x0302u)
                                 ? QStringLiteral("GPU")
                                 : (classId == 0x0207u
                                        ? QStringLiteral("InfiniBand")
                                        : ((classId == 0x0200u || classId == 0x0280u)
                                               ? QStringLiteral("NIC")
                                               : QString()));
        if (kind.isEmpty()) continue;
        PcieDeviceLocality dev;
        dev.deviceKind = kind;
        dev.bdf = QStringLiteral("%1:%2:%3.%4")
                      .arg(pci->attr->pcidev.domain, 4, 16, QLatin1Char('0'))
                      .arg(pci->attr->pcidev.bus, 2, 16, QLatin1Char('0'))
                      .arg(pci->attr->pcidev.dev, 2, 16, QLatin1Char('0'))
                      .arg(pci->attr->pcidev.func, 1, 16, QLatin1Char('0'));
        dev.label = QStringLiteral("%1 (%2)").arg(kind, dev.bdf);
        if (hwloc_obj_t nonIo = hwloc_get_non_io_ancestor_obj(topo, pci)) {
          for (const auto& nn : std::as_const(result.numaNodes)) {
            if (!nn.logicalPUs.isEmpty() && nonIo->cpuset &&
                hwloc_bitmap_isset(nonIo->cpuset, static_cast<unsigned>(nn.logicalPUs.first()))) {
              dev.numaNodeId = nn.nodeId;
              break;
            }
          }
        }
        result.pcieDevices.append(std::move(dev));
      }

      hwloc_topology_destroy(topo);
      return result;
    }
    hwloc_topology_destroy(topo);
  }
#endif
  return probeSysfsTopology(QStringLiteral("/sys"));
}

namespace {
std::mutex g_hostTopoMutex;
HardwareTopology g_cachedHostTopo;
}  // namespace

HardwareTopology HardwareTopologyProbe::cachedHostTopology() {
  {
    std::lock_guard<std::mutex> lock(g_hostTopoMutex);
    if (g_cachedHostTopo.valid) return g_cachedHostTopo;
  }
  HardwareTopology probed = probeHostTopology();
  {
    std::lock_guard<std::mutex> lock(g_hostTopoMutex);
    g_cachedHostTopo = probed;
  }
  return probed;
}

void HardwareTopologyProbe::invalidateHostTopologyCache() {
  std::lock_guard<std::mutex> lock(g_hostTopoMutex);
  g_cachedHostTopo = HardwareTopology{};
}

HardwareTopology HardwareTopologyProbe::probeSysfsTopology(const QString& sysRoot) {
  HardwareTopology topo;
  const QDir nodeDir(sysRoot + QStringLiteral("/devices/system/node"));
  const QDir cpuDir(sysRoot + QStringLiteral("/devices/system/cpu"));

  QHash<int, int> cpuToNuma;
  if (nodeDir.exists()) {
    static const QRegularExpression kNodeRe(QStringLiteral("^node(\\d+)$"));
    const QStringList entries = nodeDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& entry : entries) {
      const auto m = kNodeRe.match(entry);
      if (!m.hasMatch()) continue;
      NumaNodeInfo ni;
      ni.nodeId = m.captured(1).toInt();
      ni.logicalPUs = parseCpuRangeList(readTrimmedFile(nodeDir.filePath(entry + QStringLiteral("/cpulist"))));
      for (int pu : std::as_const(ni.logicalPUs)) cpuToNuma.insert(pu, ni.nodeId);
      const QString distText = readTrimmedFile(nodeDir.filePath(entry + QStringLiteral("/distance")));
      for (const QString& tok : distText.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        bool ok = false;
        const int d = tok.toInt(&ok);
        if (ok) ni.distances.append(d);
      }
      topo.numaNodes.append(std::move(ni));
    }
    std::sort(topo.numaNodes.begin(), topo.numaNodes.end(),
              [](const NumaNodeInfo& a, const NumaNodeInfo& b) { return a.nodeId < b.nodeId; });
  }

  QSet<int> sockets;
  QSet<QString> physicalCoreKeys;
  QHash<QString, int> l3KeyToId;
  int nextL3Id = 0;

  if (cpuDir.exists()) {
    static const QRegularExpression kCpuRe(QStringLiteral("^cpu(\\d+)$"));
    const QStringList cpuEntries = cpuDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QVector<int> puIds;
    for (const QString& entry : cpuEntries) {
      const auto m = kCpuRe.match(entry);
      if (m.hasMatch()) puIds.append(m.captured(1).toInt());
    }
    std::sort(puIds.begin(), puIds.end());

    for (int pu : puIds) {
      const QString base = cpuDir.filePath(QStringLiteral("cpu%1").arg(pu));
      LogicalPuInfo info;
      info.puId = pu;
      bool okPkg = false, okCore = false;
      const int pkg = readTrimmedFile(base + QStringLiteral("/topology/physical_package_id")).toInt(&okPkg);
      const int core = readTrimmedFile(base + QStringLiteral("/topology/core_id")).toInt(&okCore);
      info.socketId = okPkg && pkg >= 0 ? pkg : 0;
      info.coreId = okCore && core >= 0 ? core : pu;
      info.numaNodeId = cpuToNuma.value(pu, 0);

      // Discover shared L3 cache domain (`index*/level == 3`).
      QString l3Key = QStringLiteral("socket:%1").arg(info.socketId);
      const QDir cacheDir(base + QStringLiteral("/cache"));
      if (cacheDir.exists()) {
        for (const QString& idxDir : cacheDir.entryList({QStringLiteral("index*")}, QDir::Dirs, QDir::Name)) {
          if (readTrimmedFile(cacheDir.filePath(idxDir + QStringLiteral("/level"))) == QLatin1String("3")) {
            const QString sharedList = readTrimmedFile(cacheDir.filePath(idxDir + QStringLiteral("/shared_cpu_list")));
            if (!sharedList.isEmpty()) l3Key = sharedList;
            break;
          }
        }
      }
      if (!l3KeyToId.contains(l3Key)) l3KeyToId.insert(l3Key, nextL3Id++);
      info.l3DomainId = l3KeyToId.value(l3Key);

      sockets.insert(info.socketId);
      physicalCoreKeys.insert(QStringLiteral("%1:%2").arg(info.socketId).arg(info.coreId));
      topo.puById.insert(pu, info);
    }
  }

  // PCIe device locality from /sys/bus/pci/devices/*/numa_node.
  const QDir pciDir(sysRoot + QStringLiteral("/bus/pci/devices"));
  if (pciDir.exists()) {
    const QStringList devs = pciDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& bdf : devs) {
      const QString devPath = pciDir.filePath(bdf);
      const QString kind = classifyPciClassCode(readTrimmedFile(devPath + QStringLiteral("/class")));
      if (kind.isEmpty()) continue;
      bool okNode = false;
      const int numaNode = readTrimmedFile(devPath + QStringLiteral("/numa_node")).toInt(&okNode);
      PcieDeviceLocality loc;
      loc.bdf = bdf;
      loc.deviceKind = kind;
      loc.label = QStringLiteral("%1 (%2)").arg(kind, bdf);
      loc.numaNodeId = okNode ? numaNode : -1;
      topo.pcieDevices.append(std::move(loc));
    }
  }

  if (topo.puById.isEmpty()) {
    const int fallbackCpus = (std::max)(1, QThread::idealThreadCount());
    for (int i = 0; i < fallbackCpus; ++i) {
      topo.puById.insert(i, LogicalPuInfo{i, 0, 0, 0, i});
    }
    topo.logicalPuCount = fallbackCpus;
    topo.physicalCoreCount = fallbackCpus;
  } else {
    topo.logicalPuCount = static_cast<int>(topo.puById.size());
    topo.physicalCoreCount = (std::max)(1, static_cast<int>(physicalCoreKeys.size()));
  }

  topo.socketCount = (std::max)(1, static_cast<int>(sockets.size()));
  topo.numaNodeCount = (std::max)(1, static_cast<int>(topo.numaNodes.size()));
  topo.l3DomainCount = (std::max)(1, nextL3Id);
  // Single-socket desktops / VMs without ACPI _PXM expose PCIe numa_node == -1;
  // normalize to Node 0 on single-NUMA hosts so they never trigger false Remote PCIe warnings.
  if (topo.numaNodeCount <= 1) {
    for (auto& dev : topo.pcieDevices) {
      if (dev.numaNodeId < 0) dev.numaNodeId = 0;
    }
  }
  topo.valid = true;
  return topo;
}

QHash<int, uint64_t> HardwareTopologyProbe::parseNumaMapsPages(const QString& numaMapsText) {
  QHash<int, uint64_t> pagesByNode;
  static const QRegularExpression kNodePagesRe(QStringLiteral(R"(\bN(\d+)=(\d+)\b)"));
  auto it = kNodePagesRe.globalMatch(numaMapsText);
  while (it.hasNext()) {
    const auto m = it.next();
    const int nodeId = m.captured(1).toInt();
    const uint64_t pages = m.captured(2).toULongLong();
    pagesByNode[nodeId] += pages;
  }
  return pagesByNode;
}

TopologyEntityBinding HardwareTopologyProbe::probeProcessBinding(int entityId,
                                                                 qint64 pid,
                                                                 qint64 tid,
                                                                 bool isOpenMpThread,
                                                                 const QString& procRoot) {
  TopologyEntityBinding b;
  b.entityId = entityId;
  b.isOpenMpThread = isOpenMpThread;
  b.pid = pid;
  b.tid = (tid > 0) ? tid : pid;
  if (pid <= 0) return b;

  const QString base = (tid > 0 && tid != pid)
                           ? QStringLiteral("%1/%2/task/%3").arg(procRoot).arg(pid).arg(tid)
                           : QStringLiteral("%1/%2").arg(procRoot).arg(pid);

  b.activePu = parseStatLastCpu(readTrimmedFile(base + QStringLiteral("/stat")));

  const QString statusText = readTrimmedFile(base + QStringLiteral("/status"));
  for (const QString& ln : statusText.split(QLatin1Char('\n'))) {
    if (ln.startsWith(QStringLiteral("Cpus_allowed_list:"))) {
      b.allowedPUs = parseCpuRangeList(ln.mid(18));
      break;
    }
  }

  const QString numaMaps = readTrimmedFile(QStringLiteral("%1/%2/numa_maps").arg(procRoot).arg(pid));
  if (!numaMaps.isEmpty()) {
    b.numaPageCounts = parseNumaMapsPages(numaMaps);
  }
  return b;
}

TopologyBindingAudit HardwareTopologyProbe::auditBindings(
    const HardwareTopology& topo,
    const QVector<TopologyEntityBinding>& rawBindings) {
  TopologyBindingAudit audit;
  audit.topology = topo;
  const int count = (std::min)(static_cast<int>(rawBindings.size()), kMaxSingleHostEntities);
  audit.bindings.reserve(count);

  // Track core and PU occupancy across all entities to detect oversubscription.
  QHash<QString, QVector<int>> coreOccupants;
  QHash<int, QVector<int>> puOccupants;

  QSet<int> pcieNodes;
  for (const auto& dev : topo.pcieDevices) {
    if (dev.numaNodeId >= 0) pcieNodes.insert(dev.numaNodeId);
  }

  for (int i = 0; i < count; ++i) {
    TopologyEntityBinding b = rawBindings[i];
    const int primaryPu = (b.activePu >= 0) ? b.activePu
                                            : (!b.allowedPUs.isEmpty() ? b.allowedPUs.first() : -1);
    if (primaryPu >= 0 && topo.puById.contains(primaryPu)) {
      const LogicalPuInfo& pu = topo.puById[primaryPu];
      b.socketId = pu.socketId;
      b.numaNodeId = pu.numaNodeId;
      b.l3DomainId = pu.l3DomainId;
      b.coreId = pu.coreId;
      puOccupants[primaryPu].append(b.entityId);
      coreOccupants[QStringLiteral("%1:%2").arg(pu.socketId).arg(pu.coreId)].append(b.entityId);
    }

    // Check if allowed mask spans multiple NUMA nodes.
    QSet<int> allowedNumaNodes;
    for (int pu : std::as_const(b.allowedPUs)) {
      if (topo.puById.contains(pu)) allowedNumaNodes.insert(topo.puById[pu].numaNodeId);
    }
    if (allowedNumaNodes.size() > 1) {
      b.crossSocketSplit = true;
    }

    // Check dominant NUMA memory residency vs pinned CPU NUMA node.
    uint64_t bestPages = 0;
    int bestNode = -1;
    uint64_t totalPages = 0;
    for (auto it = b.numaPageCounts.constBegin(); it != b.numaPageCounts.constEnd(); ++it) {
      totalPages += it.value();
      if (it.value() > bestPages) {
        bestPages = it.value();
        bestNode = it.key();
      }
    }
    b.dominantMemoryNumaNode = bestNode;
    if (bestNode >= 0 && bestNode != b.numaNodeId && totalPages > 0 &&
        (bestPages * 2ULL) >= totalPages) {
      b.remoteNumaMemory = true;
    }

    // Check PCIe locality when host has multi-NUMA PCIe devices.
    if (topo.numaNodeCount > 1 && !pcieNodes.isEmpty() && !pcieNodes.contains(b.numaNodeId)) {
      b.remotePcieRoot = true;
    }

    const QString pcieTag = topo.localPcieSummary(b.numaNodeId);
    b.badgeText = QStringLiteral("S%1 · N%2 · L3#%3 · C%4%5")
                      .arg(b.socketId)
                      .arg(b.numaNodeId)
                      .arg(b.l3DomainId)
                      .arg(b.coreId)
                      .arg(pcieTag.isEmpty() ? QString() : (QStringLiteral(" · ") + pcieTag));
    audit.bindings.append(std::move(b));
  }

  for (auto& b : audit.bindings) {
    const QString coreKey = QStringLiteral("%1:%2").arg(b.socketId).arg(b.coreId);
    const QVector<int> peers = coreOccupants.value(coreKey);
    if (peers.size() > 1) {
      b.oversubscribed = true;
      ++audit.oversubscribedCount;
    }
    if (b.crossSocketSplit) ++audit.crossSocketCount;
    if (b.remoteNumaMemory) ++audit.remoteMemoryCount;
    if (b.remotePcieRoot) ++audit.remotePcieCount;

    QStringList warns;
    QStringList details;
    details << QStringLiteral("Socket %1 · NUMA %2 · L3#%3 · Core %4 (PU %5)")
                   .arg(b.socketId)
                   .arg(b.numaNodeId)
                   .arg(b.l3DomainId)
                   .arg(b.coreId)
                   .arg(b.activePu);
    if (b.oversubscribed) {
      warns << QStringLiteral("OVERSUB");
      QStringList peerStrs;
      for (int p : peers) peerStrs << QString::number(p);
      details << QStringLiteral("Core oversubscription: shared by entities [%1]").arg(peerStrs.join(QStringLiteral(", ")));
    }
    if (b.crossSocketSplit) {
      warns << QStringLiteral("X-NUMA");
      details << QStringLiteral("Allowed CPU mask spans multiple NUMA nodes");
    }
    if (b.remoteNumaMemory) {
      warns << QStringLiteral("REM-MEM");
      details << QStringLiteral("Remote NUMA memory: dominant pages on Node %1 (distance %2 from Node %3)")
                     .arg(b.dominantMemoryNumaNode)
                     .arg(topo.numaDistance(b.numaNodeId, b.dominantMemoryNumaNode))
                     .arg(b.numaNodeId);
    }
    if (b.remotePcieRoot) {
      warns << QStringLiteral("REM-PCIe");
      details << QStringLiteral("Remote PCIe root: no local GPU/NIC attached to NUMA Node %1").arg(b.numaNodeId);
    }
    b.warningBadge = warns.join(QLatin1Char(' '));
    b.detailTooltip = details.join(QLatin1Char('\n'));
  }

  audit.summaryText = QStringLiteral("%1 socket(s) · %2 NUMA · %3 L3 · %4 cores | %5 oversub · %6 X-NUMA · %7 rem-mem")
                          .arg(topo.socketCount)
                          .arg(topo.numaNodeCount)
                          .arg(topo.l3DomainCount)
                          .arg(topo.physicalCoreCount)
                          .arg(audit.oversubscribedCount)
                          .arg(audit.crossSocketCount)
                          .arg(audit.remoteMemoryCount);
  return audit;
}

void HardwareTopologyProbe::probeBindingsAsync(
    const QVector<std::pair<int, qint64>>& entityPids,
    const HardwareTopology& topo,
    QObject* receiver,
    std::function<void(TopologyBindingAudit)> callback,
    const QString& procRoot) {
  if (!receiver || !callback) return;
  const QPointer<QObject> guard(receiver);
  (void)QtConcurrent::run(
      [entityPids, topo, guard, cb = std::move(callback), procRoot]() mutable {
        QVector<TopologyEntityBinding> raw;
        const int cap = (std::min)(static_cast<int>(entityPids.size()), kMaxSingleHostEntities);
        raw.reserve(cap);
        for (int i = 0; i < cap; ++i) {
          raw.append(probeProcessBinding(entityPids[i].first, entityPids[i].second, 0, false, procRoot));
        }
        TopologyBindingAudit audit = auditBindings(topo, raw);
        if (!guard) return;
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, cb = std::move(cb), audit = std::move(audit)]() mutable {
              if (guard && cb) cb(std::move(audit));
            },
            Qt::QueuedConnection);
      });
}

}  // namespace gridlock::core::hpc
