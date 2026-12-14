/// @file HardwareTopologyProbe.hpp
/// @brief Single-host NUMA, socket, L3 cache domain, core/PU, and PCIe locality topology probe (`libhwloc` + Linux `/sys` & `/proc` fallback) with oversubscription and cross-socket auditing.

#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>
#include <utility>

class QObject;

namespace gridlock::core::hpc {

/// @brief Topology coordinates for a single logical CPU (hardware thread / PU).
struct LogicalPuInfo {
  int puId = -1;
  int socketId = 0;
  int numaNodeId = 0;
  int l3DomainId = 0;
  int coreId = 0;
};

/// @brief Single NUMA memory node with its local PUs and distance row.
struct NumaNodeInfo {
  int nodeId = 0;
  QVector<int> logicalPUs;
  QVector<int> distances;  ///< Distance to every NUMA node (`10` = local, `> 10` = remote).
};

/// @brief Local PCIe accelerator or network device mapped to its closest NUMA node.
struct PcieDeviceLocality {
  QString bdf;         ///< PCIe Bus:Device.Function address (e.g., `"0000:41:00.0"`).
  QString deviceKind;  ///< `"GPU"`, `"NIC"`, `"InfiniBand"`, or `"PCIe"`.
  QString label;       ///< Short human-readable label (e.g., `"GPU (0000:41:00.0)"`).
  int numaNodeId = -1; ///< Closest NUMA node (`-1` if unassociated / single-node UMA).
};

/// @brief Complete single-host hardware topology snapshot.
struct HardwareTopology {
  bool valid = false;
  bool usedHwloc = false;
  int socketCount = 1;
  int numaNodeCount = 1;
  int l3DomainCount = 1;
  int physicalCoreCount = 0;
  int logicalPuCount = 0;
  QHash<int, LogicalPuInfo> puById;
  QVector<NumaNodeInfo> numaNodes;
  QVector<PcieDeviceLocality> pcieDevices;

  /// @brief Returns NUMA distance between `fromNode` and `toNode` (`10` for local, `20` fallback if unknown).
  [[nodiscard]] int numaDistance(int fromNode, int toNode) const noexcept;

  /// @brief Returns short PCIe locality tag for `numaNodeId` (e.g., `"GPU/NIC local"` or empty).
  [[nodiscard]] QString localPcieSummary(int numaNodeId) const;
};

/// @brief Binding snapshot for one MPI rank or OpenMP thread (`<= 256` single-host scope).
struct TopologyEntityBinding {
  int entityId = 0;             ///< MPI rank ID or OpenMP thread ID.
  bool isOpenMpThread = false;
  qint64 pid = 0;
  qint64 tid = 0;
  int activePu = -1;            ///< Last scheduled logical CPU from `/proc/.../stat`.
  QVector<int> allowedPUs;      ///< Sorted allowed PUs from `Cpus_allowed_list`.
  QHash<int, uint64_t> numaPageCounts;  ///< Resident pages per NUMA node from `/proc/<pid>/numa_maps`.

  // Resolved topology coordinates (populated by `auditBindings`):
  int socketId = 0;
  int numaNodeId = 0;
  int l3DomainId = 0;
  int coreId = 0;
  int dominantMemoryNumaNode = -1;
  bool oversubscribed = false;
  bool crossSocketSplit = false;
  bool remoteNumaMemory = false;
  bool remotePcieRoot = false;
  QString badgeText;            ///< Compact blade label (`"S0 · N0 · L3#0 · C4"`).
  QString warningBadge;         ///< Short alert tag (`"OVERSUB"`, `"X-NUMA"`, `"REM-MEM"`, `"REM-PCIe"`).
  QString detailTooltip;
};

/// @brief Aggregated audit report across all active MPI ranks or OpenMP threads.
struct TopologyBindingAudit {
  HardwareTopology topology;
  QVector<TopologyEntityBinding> bindings;
  int oversubscribedCount = 0;
  int crossSocketCount = 0;
  int remoteMemoryCount = 0;
  int remotePcieCount = 0;
  QString summaryText;
};

/// @brief Stateless `libhwloc` + Linux `/sys` & `/proc` hardware topology and binding auditor.
class HardwareTopologyProbe {
 public:
  static constexpr int kMaxSingleHostEntities = 256;

  /// @brief Returns true when GridLock was compiled with `libhwloc` support.
  [[nodiscard]] static bool isHwlocCompiledIn() noexcept;

  /// @brief Parses a Linux CPU/node list string (`"0-3,8-11"`) into sorted integer IDs.
  [[nodiscard]] static QVector<int> parseCpuRangeList(const QString& text);

  /// @brief Probes the live host topology (using `libhwloc` when compiled in, else Linux `/sys` fallback).
  [[nodiscard]] static HardwareTopology probeHostTopology();

  /// @brief Returns the cached static host topology (probing once per process unless invalidated).
  [[nodiscard]] static HardwareTopology cachedHostTopology();

  /// @brief Clears the cached static host topology so the next `cachedHostTopology()` call re-probes.
  static void invalidateHostTopologyCache();

  /// @brief Probes hardware topology from a Linux sysfs root (`"/sys"` or a unit-test fixture root).
  [[nodiscard]] static HardwareTopology probeSysfsTopology(
      const QString& sysRoot = QStringLiteral("/sys"));

  /// @brief Parses `/proc/<pid>/numa_maps` text into a `numaNodeId -> pageCount` map.
  [[nodiscard]] static QHash<int, uint64_t> parseNumaMapsPages(const QString& numaMapsText);

  /// @brief Probes a single live process or thread's CPU/NUMA binding from `/proc`.
  [[nodiscard]] static TopologyEntityBinding probeProcessBinding(
      int entityId,
      qint64 pid,
      qint64 tid = 0,
      bool isOpenMpThread = false,
      const QString& procRoot = QStringLiteral("/proc"));

  /// @brief Audits a set of MPI rank or OpenMP thread bindings against `topo`, flagging oversubscription, cross-socket splits, remote NUMA memory, and remote PCIe locality.
  [[nodiscard]] static TopologyBindingAudit auditBindings(
      const HardwareTopology& topo,
      const QVector<TopologyEntityBinding>& rawBindings);

  /// @brief Runs per-rank `/proc/<pid>/numa_maps` + `/proc/<pid>/status` sampling off the GUI thread via `QtConcurrent::run` and marshals the audited result back onto `receiver`'s thread via `QPointer` + `Qt::QueuedConnection`.
  static void probeBindingsAsync(
      const QVector<std::pair<int, qint64>>& entityPids,
      const HardwareTopology& topo,
      QObject* receiver,
      std::function<void(TopologyBindingAudit)> callback,
      const QString& procRoot = QStringLiteral("/proc"));
};

}  // namespace gridlock::core::hpc
