/**
 * @file test_hardware_topology.cpp
 * @brief Unit & offscreen UI tests for `HardwareTopologyProbe` (synthetic Linux sysfs/proc fixtures +
 *        live host probe), oversubscription/cross-NUMA/remote-memory/remote-PCIe auditing, and
 *        `ServerRackView` / `OpenMpInspectorWidget` topology rendering.
 */

#include <QDir>
#include <QFile>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/hpc/topology/HardwareTopologyProbe.hpp"
#include "ui/views/mpi/ServerRackView.hpp"
#include "ui/widgets/OpenMpInspectorWidget.hpp"

using namespace gridlock::core::hpc;

namespace {

void writeFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate), qPrintable(path));
  QCOMPARE(f.write(content), content.size());
}

}  // namespace

class TestHardwareTopology : public QObject {
  Q_OBJECT

 private slots:
  void testSysfsFixtureOversubscriptionCrossNumaAndUiWidgets() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString sys = tmp.filePath(QStringLiteral("sys"));
    const QString proc = tmp.filePath(QStringLiteral("proc"));

    // Build a 2-socket, 2-NUMA-node, 2-L3-domain, 4-core (4 PU) synthetic sysfs tree:
    //   Node 0 / Socket 0 / L3#0: PU 0 (Core 0), PU 1 (Core 1) + local GPU 0000:41:00.0
    //   Node 1 / Socket 1 / L3#1: PU 2 (Core 0), PU 3 (Core 1) (no local PCIe device)
    writeFile(sys + QStringLiteral("/devices/system/node/node0/cpulist"), "0-1\n");
    writeFile(sys + QStringLiteral("/devices/system/node/node0/distance"), "10 21\n");
    writeFile(sys + QStringLiteral("/devices/system/node/node1/cpulist"), "2-3\n");
    writeFile(sys + QStringLiteral("/devices/system/node/node1/distance"), "21 10\n");

    struct CpuSpec { int pu; int pkg; int core; const char* l3; };
    for (const CpuSpec& c : {CpuSpec{0, 0, 0, "0-1"}, CpuSpec{1, 0, 1, "0-1"},
                             CpuSpec{2, 1, 0, "2-3"}, CpuSpec{3, 1, 1, "2-3"}}) {
      const QString base = sys + QStringLiteral("/devices/system/cpu/cpu%1").arg(c.pu);
      writeFile(base + QStringLiteral("/topology/physical_package_id"), QByteArray::number(c.pkg) + "\n");
      writeFile(base + QStringLiteral("/topology/core_id"), QByteArray::number(c.core) + "\n");
      writeFile(base + QStringLiteral("/cache/index3/level"), "3\n");
      writeFile(base + QStringLiteral("/cache/index3/shared_cpu_list"), QByteArray(c.l3) + "\n");
    }

    writeFile(sys + QStringLiteral("/bus/pci/devices/0000:41:00.0/class"), "0x030200\n");
    writeFile(sys + QStringLiteral("/bus/pci/devices/0000:41:00.0/numa_node"), "0\n");

    const HardwareTopology topo = HardwareTopologyProbe::probeSysfsTopology(sys);
    QVERIFY(topo.valid);
    QCOMPARE(topo.socketCount, 2);
    QCOMPARE(topo.numaNodeCount, 2);
    QCOMPARE(topo.l3DomainCount, 2);
    QCOMPARE(topo.physicalCoreCount, 4);
    QCOMPARE(topo.logicalPuCount, 4);
    QCOMPARE(topo.numaDistance(0, 1), 21);
    QCOMPARE(topo.pcieDevices.size(), 1);
    QCOMPARE(topo.pcieDevices[0].deviceKind, QStringLiteral("GPU"));
    QCOMPARE(topo.localPcieSummary(0), QStringLiteral("GPU local"));

    // Synthetic /proc/<pid> fixtures:
    //   Rank 0 (pid 1001): PU 0, allowed 0, local memory N0=500
    //   Rank 1 (pid 1002): PU 0 (OVERSUBSCRIBED with Rank 0!), allowed 0-2 (CROSS-SOCKET!), remote memory N1=800
    //   Rank 2 (pid 1003): PU 2 (Node 1 -> REM-PCIe because GPU is on Node 0), allowed 2, local memory N1=400
    auto makeStatLine = [](int cpu) {
      QStringList fields;
      fields << QStringLiteral("1001") << QStringLiteral("(worker)") << QStringLiteral("R");
      for (int i = 0; i < 35; ++i) fields << QStringLiteral("0");
      fields << QString::number(cpu);
      return fields.join(QLatin1Char(' ')).toUtf8() + "\n";
    };
    writeFile(proc + QStringLiteral("/1001/stat"), makeStatLine(0));
    writeFile(proc + QStringLiteral("/1001/status"), "Name:\tworker\nCpus_allowed_list:\t0\n");
    writeFile(proc + QStringLiteral("/1001/numa_maps"), "55550000 default anon=500 dirty=500 N0=500\n");

    writeFile(proc + QStringLiteral("/1002/stat"), makeStatLine(0));
    writeFile(proc + QStringLiteral("/1002/status"), "Name:\tworker\nCpus_allowed_list:\t0-2\n");
    writeFile(proc + QStringLiteral("/1002/numa_maps"), "55550000 default anon=900 dirty=900 N0=100 N1=800\n");

    writeFile(proc + QStringLiteral("/1003/stat"), makeStatLine(2));
    writeFile(proc + QStringLiteral("/1003/status"), "Name:\tworker\nCpus_allowed_list:\t2\n");
    writeFile(proc + QStringLiteral("/1003/numa_maps"), "55550000 default anon=400 dirty=400 N1=400\n");

    const QVector<TopologyEntityBinding> raw = {
        HardwareTopologyProbe::probeProcessBinding(0, 1001, 0, false, proc),
        HardwareTopologyProbe::probeProcessBinding(1, 1002, 0, false, proc),
        HardwareTopologyProbe::probeProcessBinding(2, 1003, 0, false, proc),
    };
    const TopologyBindingAudit audit = HardwareTopologyProbe::auditBindings(topo, raw);
    QCOMPARE(audit.bindings.size(), 3);
    QCOMPARE(audit.oversubscribedCount, 2);  // Rank 0 & Rank 1 share S0:C0
    QCOMPARE(audit.crossSocketCount, 1);     // Rank 1 allowed 0-2 spans Node 0 & Node 1
    QCOMPARE(audit.remoteMemoryCount, 1);    // Rank 1 pinned on Node 0 with 800/900 pages on Node 1
    QCOMPARE(audit.remotePcieCount, 1);      // Rank 2 on Node 1 while GPU is on Node 0

    QVERIFY(audit.bindings[0].oversubscribed);
    QVERIFY(audit.bindings[1].oversubscribed && audit.bindings[1].crossSocketSplit &&
            audit.bindings[1].remoteNumaMemory);
    QVERIFY(audit.bindings[2].remotePcieRoot);
    QVERIFY(audit.bindings[0].badgeText.contains(QStringLiteral("S0 · N0 · L3#0 · C0")));

    // UI integration: ServerRackView & OpenMpInspectorWidget.
    gridlock::ui::ServerRackView rack;
    rack.resetRanks(3);
    rack.setTopologyOverlayEnabled(true);
    rack.setTopologyBindings(audit);
    QVERIFY(rack.isTopologyOverlayEnabled());
    QVERIFY(rack.topologyBindingForRank(1).has_value());
    QVERIFY(rack.topologyBindingForRank(1)->oversubscribed);
    QVERIFY(rack.item(1)->toolTip().contains(QStringLiteral("Core oversubscription")));
    rack.resize(360, 200);
    rack.grab();  // Exercise ServerNodeDelegate::paint() with topology overlay enabled.

    gridlock::ui::OpenMpInspectorWidget omp;
    omp.setHardwareTopologyAudit(audit);
    QVERIFY(omp.affinityTable() != nullptr);
    QCOMPARE(omp.affinityTable()->rowCount(), 3);
    QVERIFY(omp.affinityTable()->item(1, 5)->text().contains(QStringLiteral("OVERSUB")));
    QVERIFY(omp.hardwareTopologySummary().contains(QStringLiteral("2 socket(s)")));
  }

  void testLiveHostTopologyProbe() {
    HardwareTopologyProbe::invalidateHostTopologyCache();
    const HardwareTopology live = HardwareTopologyProbe::cachedHostTopology();
    QVERIFY(live.valid);
    QVERIFY(live.logicalPuCount >= 1);
    QVERIFY(live.physicalCoreCount >= 1);
    QVERIFY(live.numaNodeCount >= 1);
    QVERIFY(live.socketCount >= 1);

    // Verify range-list Cpus_allowed_list parsing (`0-3,8-11`).
    QCOMPARE(HardwareTopologyProbe::parseCpuRangeList(QStringLiteral("0-3,8-11")),
             (QVector<int>{0, 1, 2, 3, 8, 9, 10, 11}));

    // Verify single-socket / VM host with PCIe numa_node == -1 resolves to Node 0 with ZERO false Remote PCIe warnings,
    // and verify async /proc probing via probeBindingsAsync().
    QTemporaryDir vmTmp;
    QVERIFY(vmTmp.isValid());
    const QString vmSys = vmTmp.filePath(QStringLiteral("sys"));
    const QString vmProc = vmTmp.filePath(QStringLiteral("proc"));
    writeFile(vmSys + QStringLiteral("/devices/system/node/node0/cpulist"), "0-1\n");
    writeFile(vmSys + QStringLiteral("/devices/system/cpu/cpu0/topology/physical_package_id"), "0\n");
    writeFile(vmSys + QStringLiteral("/devices/system/cpu/cpu0/topology/core_id"), "0\n");
    writeFile(vmSys + QStringLiteral("/devices/system/cpu/cpu1/topology/physical_package_id"), "0\n");
    writeFile(vmSys + QStringLiteral("/devices/system/cpu/cpu1/topology/core_id"), "1\n");
    writeFile(vmSys + QStringLiteral("/bus/pci/devices/0000:00:03.0/class"), "0x020000\n");
    writeFile(vmSys + QStringLiteral("/bus/pci/devices/0000:00:03.0/numa_node"), "-1\n");

    const HardwareTopology vmTopo = HardwareTopologyProbe::probeSysfsTopology(vmSys);
    QVERIFY(vmTopo.valid);
    QCOMPARE(vmTopo.numaNodeCount, 1);
    QCOMPARE(vmTopo.pcieDevices.size(), 1);
    QCOMPARE(vmTopo.pcieDevices[0].numaNodeId, 0);

    QStringList statFields;
    statFields << QStringLiteral("2001") << QStringLiteral("(app)") << QStringLiteral("R");
    for (int i = 0; i < 35; ++i) statFields << QStringLiteral("0");
    statFields << QStringLiteral("0");
    writeFile(vmProc + QStringLiteral("/2001/stat"), statFields.join(QLatin1Char(' ')).toUtf8() + "\n");
    writeFile(vmProc + QStringLiteral("/2001/status"), "Name:\tapp\nCpus_allowed_list:\t0-1\n");
    writeFile(vmProc + QStringLiteral("/2001/numa_maps"), "55550000 default N0=128\n");

    QObject receiver;
    bool callbackFired = false;
    TopologyBindingAudit asyncAudit;
    HardwareTopologyProbe::probeBindingsAsync(
        {{0, 2001}}, vmTopo, &receiver,
        [&](TopologyBindingAudit res) {
          asyncAudit = std::move(res);
          callbackFired = true;
        },
        vmProc);
    QTRY_VERIFY_WITH_TIMEOUT(callbackFired, 3000);
    QCOMPARE(asyncAudit.bindings.size(), 1);
    QCOMPARE(asyncAudit.remotePcieCount, 0);
    QVERIFY(!asyncAudit.bindings[0].remotePcieRoot);
  }
};

QTEST_MAIN(TestHardwareTopology)
#include "test_hardware_topology.moc"
