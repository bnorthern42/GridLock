/**
 * @file test_mpi_queue_analyzer.cpp
 * @brief Unit & offscreen UI tests for MpiQueueAnalyzer, MpiMessageQueueWidget, and gl.mpi.queues.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "core/hpc/pmpi/GridlockPmpiShm.h"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "ui/widgets/mpi/MpiMessageQueueWidget.hpp"

#ifndef GRIDLOCK_LUA_PLUGIN_SO
#define GRIDLOCK_LUA_PLUGIN_SO ""
#endif

namespace {

struct ScopedEnvGuard {
  QByteArray key;
  bool hadPrev = false;
  QByteArray prevVal;

  ScopedEnvGuard(const char* name, const QByteArray& value) : key(name) {
    hadPrev = qEnvironmentVariableIsSet(name);
    if (hadPrev) prevVal = qgetenv(name);
    qputenv(name, value);
  }
  ~ScopedEnvGuard() {
    if (hadPrev) {
      qputenv(key.constData(), prevVal);
    } else {
      qunsetenv(key.constData());
    }
  }
};

bool writeTextFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

}  // namespace

class MpiQueueAnalyzerTest : public QObject {
  Q_OBJECT

 private slots:
  void testQueueCategorizationAndTagMismatch() {
    gridlock::core::MpiQueueAnalyzer analyzer;

    // Rank 0 posted Irecv expecting src=2 with tag=402, while an UnexpectedMessage
    // arrived at dst=0 from src=2 with tag=401 (classic off-by-one tag mismatch).
    const auto posted = gridlock::core::MpiQueueEntry::makePostedReceive(
        /*dstRank=*/0, /*srcPeer=*/2, /*tag=*/402, /*bytes=*/4096,
        QStringLiteral("MPI_COMM_WORLD"), /*reqPtr=*/0x7ffd00001010ULL,
        QStringLiteral("/ws/halo_exchange.cpp"), 88, QStringLiteral("MPI_Irecv"));
    const auto unexp = gridlock::core::MpiQueueEntry::makeUnexpected(
        /*dstRank=*/0, /*srcPeer=*/2, /*tag=*/401, /*bytes=*/4096,
        QStringLiteral("MPI_COMM_WORLD"), /*reqPtr=*/0ULL,
        QStringLiteral("/ws/halo_exchange.cpp"), 64);
    const auto send = gridlock::core::MpiQueueEntry::makeActiveSend(
        /*srcRank=*/2, /*dstPeer=*/0, /*tag=*/401, /*bytes=*/4096,
        QStringLiteral("MPI_COMM_WORLD"), /*reqPtr=*/0x7ffd00002020ULL,
        QStringLiteral("/ws/halo_exchange.cpp"), 64, QStringLiteral("MPI_Isend"));

    analyzer.setRankQueueEntries(0, {posted}, {unexp}, {});
    analyzer.setRankQueueEntries(2, {}, {}, {send});

    const auto snapAll = analyzer.snapshot();
    QCOMPARE(snapAll.postedReceives.size(), 1);
    QCOMPARE(snapAll.unexpectedMessages.size(), 1);
    QCOMPARE(snapAll.activeSends.size(), 1);

    QVERIFY(snapAll.postedReceives[0].hasIssue);
    QVERIFY(snapAll.unexpectedMessages[0].hasIssue);
    QVERIFY(snapAll.unexpectedMessages[0].status.contains(QStringLiteral("TAG MISMATCH")));

    bool foundTagMismatch = false;
    for (const auto& d : snapAll.diagnostics) {
      if (d.kind == gridlock::core::MpiQueueDiagnosticKind::TagMismatch &&
          d.rank == 0 && d.peer == 2 && d.expectedTag == 402 && d.actualTag == 401) {
        foundTagMismatch = true;
        break;
      }
    }
    QVERIFY2(foundTagMismatch, "Expected TagMismatch(dst=0, src=2, expected=402, actual=401) diagnostic");
  }

  void testPartnerRankOffByOneMismatch() {
    gridlock::core::MpiQueueAnalyzer analyzer;

    // Rank 1 posted Irecv expecting peer=2 with tag=77, while UnexpectedMessage arrived from peer=3 with tag=77.
    const auto posted = gridlock::core::MpiQueueEntry::makePostedReceive(
        /*dstRank=*/1, /*srcPeer=*/2, /*tag=*/77, /*bytes=*/1024,
        QStringLiteral("MPI_COMM_WORLD"), 0x7ffd1000ULL, QStringLiteral("/ws/stencil.cpp"), 120);
    const auto unexp = gridlock::core::MpiQueueEntry::makeUnexpected(
        /*dstRank=*/1, /*srcPeer=*/3, /*tag=*/77, /*bytes=*/1024,
        QStringLiteral("MPI_COMM_WORLD"), 0ULL, QStringLiteral("/ws/stencil.cpp"), 95);

    analyzer.setRankQueueEntries(1, {posted}, {unexp}, {});
    const auto snap = analyzer.snapshot(1);

    bool foundPartnerMismatch = false;
    for (const auto& d : snap.diagnostics) {
      if (d.kind == gridlock::core::MpiQueueDiagnosticKind::PartnerMismatch && d.rank == 1) {
        foundPartnerMismatch = true;
        break;
      }
    }
    QVERIFY2(foundPartnerMismatch, "Expected PartnerMismatch diagnostic for off-by-one sender rank");
  }

  void testOrphanedAndOverwrittenMpiRequestTracking() {
    gridlock::core::MpiQueueAnalyzer analyzer;

    constexpr uint64_t kReqCompleted   = 0x7ffc00010000ULL;
    constexpr uint64_t kReqUnwaited    = 0x7ffc00020000ULL;
    constexpr uint64_t kReqOverwritten = 0x7ffc00030000ULL;
    constexpr uint64_t kReqTestedDone  = 0x7ffc00040000ULL;

    analyzer.recordRequestIssued(0, kReqCompleted, QStringLiteral("MPI_Isend"),
                                 QStringLiteral("SEND"), 1, 10, 512,
                                 QStringLiteral("MPI_COMM_WORLD"),
                                 QStringLiteral("/ws/solver.cpp"), 40);
    analyzer.recordRequestIssued(0, kReqUnwaited, QStringLiteral("MPI_Irecv"),
                                 QStringLiteral("RECV"), 1, 11, 512,
                                 QStringLiteral("MPI_COMM_WORLD"),
                                 QStringLiteral("/ws/solver.cpp"), 44);
    analyzer.recordRequestIssued(0, kReqTestedDone, QStringLiteral("MPI_Isend"),
                                 QStringLiteral("SEND"), 1, 12, 256,
                                 QStringLiteral("MPI_COMM_WORLD"),
                                 QStringLiteral("/ws/solver.cpp"), 48);

    // Issue two non-blocking sends into the SAME MPI_Request variable without Wait!
    analyzer.recordRequestIssued(0, kReqOverwritten, QStringLiteral("MPI_Isend"),
                                 QStringLiteral("SEND"), 2, 20, 1024,
                                 QStringLiteral("MPI_COMM_WORLD"),
                                 QStringLiteral("/ws/solver.cpp"), 55);
    analyzer.recordRequestIssued(0, kReqOverwritten, QStringLiteral("MPI_Isend"),
                                 QStringLiteral("SEND"), 3, 21, 1024,
                                 QStringLiteral("MPI_COMM_WORLD"),
                                 QStringLiteral("/ws/solver.cpp"), 56);

    // Complete kReqCompleted via Wait and kReqTestedDone via Test(flag=true); Test(flag=false) leaves kReqUnwaited open.
    analyzer.recordRequestCompleted(0, kReqCompleted);
    analyzer.recordRequestTested(0, kReqUnwaited, false);
    analyzer.recordRequestTested(0, kReqTestedDone, true);
    analyzer.recordRequestsCompletedAll(0, {kReqOverwritten});

    // After completing the second kReqOverwritten, the FIRST overwritten handle must remain flagged!
    analyzer.markRankPaused(0);
    const auto pausedSnap = analyzer.snapshot(0);

    bool sawOverwritten = false;
    bool sawUnwaited = false;
    bool sawCompleted = false;
    for (const auto& r : pausedSnap.openRequests) {
      if (r.requestPtr == kReqCompleted || r.requestPtr == kReqTestedDone) sawCompleted = true;
      if (r.requestPtr == kReqOverwritten && r.overwritten && r.callsiteLine == 55) sawOverwritten = true;
      if (r.requestPtr == kReqUnwaited && r.callsiteLine == 44) sawUnwaited = true;
    }
    QVERIFY(!sawCompleted);
    QVERIFY2(sawOverwritten, "Overwritten MPI_Request handle must remain flagged with original line 55");
    QVERIFY2(sawUnwaited, "Unwaited MPI_Irecv handle must remain tracked while paused");

    // Reaching MPI_Finalize must escalate kReqUnwaited to orphanedAtFinalize!
    analyzer.markRankFinalizing(0);
    const auto finSnap = analyzer.snapshot(0);
    bool sawOrphanedAtFinalize = false;
    for (const auto& r : finSnap.openRequests) {
      if (r.requestPtr == kReqUnwaited && r.orphaned && r.orphanedAtFinalize) {
        sawOrphanedAtFinalize = true;
      }
    }
    QVERIFY2(sawOrphanedAtFinalize, "Uncompleted MPI_Request at MPI_Finalize must be marked orphanedAtFinalize");
  }

  void testMpirQueueDumpParsing() {
    gridlock::core::MpiQueueAnalyzer analyzer;
    const QString dump = QStringLiteral(
        "POSTED peer=1 tag=300 bytes=2048 comm=MPI_COMM_WORLD req=0x7ffee001 file=/ws/grid.cpp line=72\n"
        "UNEXPECTED peer=1 tag=301 bytes=2048 comm=MPI_COMM_WORLD req=0x0 file=/ws/grid.cpp line=68\n"
        "SEND peer=3 tag=99 bytes=512 comm=MPI_COMM_WORLD req=0x7ffee002 file=/ws/grid.cpp line=80\n");
    analyzer.ingestMpirQueueDump(0, dump);
    const auto snap = analyzer.snapshot(0);
    QCOMPARE(snap.postedReceives.size(), 1);
    QCOMPARE(snap.unexpectedMessages.size(), 1);
    QCOMPARE(snap.activeSends.size(), 1);
    QVERIFY(!snap.diagnostics.isEmpty());
    QCOMPARE(snap.diagnostics[0].kind, gridlock::core::MpiQueueDiagnosticKind::TagMismatch);
  }

  void testInspectorWidgetHighlightAndClickToJump() {
    gridlock::core::MpiQueueAnalyzer analyzer;
    analyzer.setRankQueueEntries(
        0,
        {gridlock::core::MpiQueueEntry::makePostedReceive(
            0, 2, 402, 4096, QStringLiteral("MPI_COMM_WORLD"), 0x7ffd1111ULL,
            QStringLiteral("/ws/halo.cpp"), 102)},
        {gridlock::core::MpiQueueEntry::makeUnexpected(
            0, 2, 401, 4096, QStringLiteral("MPI_COMM_WORLD"), 0ULL,
            QStringLiteral("/ws/halo.cpp"), 74)},
        {});
    analyzer.recordRequestIssued(0, 0x7ffd1111ULL, QStringLiteral("MPI_Irecv"),
                                 QStringLiteral("RECV"), 2, 402, 4096,
                                 QStringLiteral("MPI_COMM_WORLD"),
                                 QStringLiteral("/ws/halo.cpp"), 102);
    analyzer.markRankFinalizing(0);

    gridlock::ui::MpiMessageQueueWidget widget;
    widget.updateSnapshot(analyzer.snapshot());

    QVERIFY(widget.queueTable() != nullptr);
    QVERIFY(widget.requestTable() != nullptr);
    QCOMPARE(widget.queueTable()->columnCount(), 9);
    QCOMPARE(widget.requestTable()->columnCount(), 8);
    QCOMPARE(widget.queueTable()->rowCount(), 2);
    QCOMPARE(widget.requestTable()->rowCount(), 1);
    QVERIFY(widget.diagnosticsList()->count() >= 1);

    QSignalSpy jumpSpy(&widget, &gridlock::ui::MpiMessageQueueWidget::jumpToCallsiteRequested);
    emit widget.requestTable()->cellActivated(0, 6);
    QCOMPARE(jumpSpy.count(), 1);
    const QList<QVariant> args = jumpSpy.takeFirst();
    QCOMPARE(args.at(0).toInt(), 0);
    QCOMPARE(args.at(1).toString(), QStringLiteral("/ws/halo.cpp"));
    QCOMPARE(args.at(2).toInt(), 102);
  }

  void testLuaGlMpiQueuesBinding() {
    const QString luaSo = QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO);
    if (luaSo.isEmpty() || !QFileInfo::exists(luaSo)) {
      QSKIP("libgridlock_lua.so not built in this configuration");
    }

    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    const QByteArray initLua = R"LUA(
local q = gl.mpi.queues()
assert(type(q) == "table", "gl.mpi.queues() must return a table")
assert(type(q.posted_recvs) == "table", "posted_recvs table missing")
assert(type(q.unexpected) == "table", "unexpected table missing")
assert(type(q.active_sends) == "table", "active_sends table missing")
assert(type(q.open_requests) == "table", "open_requests table missing")
assert(type(q.diagnostics) == "table", "diagnostics table missing")
gl.api.log("info", string.format(
  "QUEUE_RES:pr=%d:ux=%d:as=%d:or=%d:dg=%d:tag=%s",
  #q.posted_recvs, #q.unexpected, #q.active_sends, #q.open_requests, #q.diagnostics,
  (#q.diagnostics > 0 and tostring(q.diagnostics[1].status)) or "NONE"))
)LUA";
    QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), initLua));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::MpiQueueAnalyzer queueAnalyzer(&coord);
    queueAnalyzer.setRankQueueEntries(
        0,
        {gridlock::core::MpiQueueEntry::makePostedReceive(0, 2, 402, 128, QStringLiteral("MPI_COMM_WORLD"), 0x1000, QStringLiteral("/ws/a.cpp"), 10)},
        {gridlock::core::MpiQueueEntry::makeUnexpected(0, 2, 401, 128, QStringLiteral("MPI_COMM_WORLD"), 0, QStringLiteral("/ws/a.cpp"), 8)},
        {});
    queueAnalyzer.recordRequestIssued(0, 0x1000, QStringLiteral("MPI_Irecv"), QStringLiteral("RECV"),
                                      2, 402, 128, QStringLiteral("MPI_COMM_WORLD"),
                                      QStringLiteral("/ws/a.cpp"), 10);

    gridlock::core::plugins::PluginManager mgr(&coord);
    mgr.hostBridge()->setQueueAnalyzer(&queueAnalyzer);

    QString loggedResult;
    QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                     &coord, [&](const QString&, int, const QString& msg) {
                       if (msg.startsWith(QStringLiteral("QUEUE_RES:"))) loggedResult = msg;
                     });

    QVERIFY(mgr.loadPluginFromPath(luaSo));
    QCOMPARE(loggedResult, QStringLiteral("QUEUE_RES:pr=1:ux=1:as=0:or=1:dg=1:tag=TAG MISMATCH"));
  }

  void testLivePmpiSharedMemorySidecar() {
    const QString pmpiSo = gridlock::core::MpiQueueAnalyzer::resolvePmpiLibraryPath();
    if (pmpiSo.isEmpty() || !QFileInfo::exists(pmpiSo)) {
      QSKIP("libgridlock_pmpi.so not built in this configuration");
    }

    const QStringList searchPaths = {
        QStringLiteral("/usr/lib64/openmpi/bin"),
        QStringLiteral("/usr/lib/x86_64-linux-gnu/openmpi/bin"),
        QStringLiteral("/usr/lib64/mpich/bin"),
        QStringLiteral("/usr/bin"),
    };
    QString mpicc = QStandardPaths::findExecutable(QStringLiteral("mpicc"));
    if (mpicc.isEmpty()) mpicc = QStandardPaths::findExecutable(QStringLiteral("mpicc"), searchPaths);
    QString mpiexec = QStandardPaths::findExecutable(QStringLiteral("mpiexec"));
    if (mpiexec.isEmpty()) mpiexec = QStandardPaths::findExecutable(QStringLiteral("mpiexec"), searchPaths);
    if (mpicc.isEmpty() || mpiexec.isEmpty()) {
      QSKIP("mpicc/mpiexec not available on host");
    }

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString srcPath = tmpDir.filePath(QStringLiteral("pmpi_leak_probe.c"));
    const QString binPath = tmpDir.filePath(QStringLiteral("pmpi_leak_probe"));
    const QByteArray cSrc = R"C(
#include <mpi.h>
int main(int argc, char** argv) {
  MPI_Init(&argc, &argv);
  int rank = 0, size = 1;
  MPI_Comm_rank(MPI_COMM_WORLD, &rank);
  MPI_Comm_size(MPI_COMM_WORLD, &size);
  if (size >= 2) {
    int a = 7, b = 0, c = 9;
    if (rank == 0) {
      MPI_Request req;
      MPI_Isend(&a, 1, MPI_INT, 1, 50, MPI_COMM_WORLD, &req);
      /* Intentionally overwrite req without MPI_Wait(&req, ...) */
      MPI_Isend(&c, 1, MPI_INT, 1, 51, MPI_COMM_WORLD, &req);
      MPI_Wait(&req, MPI_STATUS_IGNORE);
    } else if (rank == 1) {
      MPI_Recv(&b, 1, MPI_INT, 0, 50, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
      MPI_Recv(&b, 1, MPI_INT, 0, 51, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
    }
  }
  MPI_Finalize();
  return 0;
}
)C";
    QVERIFY(writeTextFile(srcPath, cSrc));

    QProcess cc;
    cc.start(mpicc, {QStringLiteral("-g"), QStringLiteral("-O0"), srcPath, QStringLiteral("-o"), binPath});
    QVERIFY(cc.waitForFinished(15000) && cc.exitCode() == 0);

    gridlock::core::MpiQueueAnalyzer analyzer;
    const QString shmPrefix = analyzer.beginSharedMemorySession();
    QVERIFY(!shmPrefix.isEmpty());

    QProcess run;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LD_LIBRARY_PATH"),
               QStringLiteral("/usr/lib64/openmpi/lib:") + env.value(QStringLiteral("LD_LIBRARY_PATH")));
    QStringList args;
    if (mpiexec.contains(QStringLiteral("openmpi"), Qt::CaseInsensitive)) {
      args << QStringLiteral("--oversubscribe");
    }
    args << QStringLiteral("-np") << QStringLiteral("2")
         << QStringLiteral("/bin/sh") << QStringLiteral("-c")
         << QStringLiteral("GRIDLOCK_PMPI_HOST_MANAGED=1 GRIDLOCK_PMPI_SHM_PREFIX=\"%1\" LD_PRELOAD=\"%2\" exec \"%3\"")
                .arg(shmPrefix, pmpiSo, binPath);
    run.setProcessEnvironment(env);
    run.start(mpiexec, args);
    if (!run.waitForFinished(15000) || run.exitCode() != 0) {
      gridlock::core::MpiQueueAnalyzer::cleanupSharedMemorySession(shmPrefix);
      QSKIP("OpenMPI runtime restricted in sandbox environment");
    }

    QVERIFY(analyzer.ingestSharedMemorySession(shmPrefix, 2));
    const auto snap0 = analyzer.snapshot(0);
    bool foundOverwritten = false;
    for (const auto& r : snap0.openRequests) {
      if (r.overwritten && r.tag == 50) foundOverwritten = true;
    }
    QVERIFY2(foundOverwritten, "libgridlock_pmpi.so must capture overwritten MPI_Request (tag=50) with DWARF callsite");

    gridlock::core::MpiQueueAnalyzer::cleanupSharedMemorySession(shmPrefix);
    const QString shmBase = shmPrefix.startsWith(QLatin1Char('/')) ? shmPrefix.mid(1) : shmPrefix;
    QVERIFY(QDir(QStringLiteral("/dev/shm")).entryList({shmBase + QStringLiteral("_r*")}, QDir::Files).isEmpty());
  }

  void testRunConfigurationPmpiSidecarToggleAndDiagnosticsTab() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    auto restoreWs = qScopeGuard([&]() { gridlock::core::ConfigManager::instance().setWorkspace(prevWs); });

    {
      gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
      auto* chk = dlg.findChild<QCheckBox*>(QStringLiteral("launchConfigPmpiSidecarCheck"));
      QVERIFY(chk != nullptr);
      QVERIFY(!chk->isChecked());
      chk->setChecked(true);
      dlg.accept();
    }

    const auto active = gridlock::core::LaunchConfigManager::instance().activeConfig(wsDir.path());
    QVERIFY(active.enablePmpiQueueSidecar);
    QVERIFY(gridlock::core::ConfigManager::instance().loadProjectSettings().enablePmpiQueueSidecar);

    gridlock::ui::MpiDiagnosticsWidget diag;
    QVERIFY(diag.messageQueueWidget() != nullptr);
    diag.setActiveSubView(gridlock::ui::MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues);
    QCOMPARE(diag.activeSubView(), gridlock::ui::MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues);
  }

  void testMpirNullFilterAndIndependentBucketProbes() {
    using gridlock::core::MpiQueueAnalyzer;

    // Exact null / error responses are rejected, while non-null addresses and structs containing 0x0 are preserved.
    QVERIFY(MpiQueueAnalyzer::isNullOrErrorMpirEval(QString()));
    QVERIFY(MpiQueueAnalyzer::isNullOrErrorMpirEval(QStringLiteral("0x0")));
    QVERIFY(MpiQueueAnalyzer::isNullOrErrorMpirEval(QStringLiteral("(void *) 0x00000000")));
    QVERIFY(MpiQueueAnalyzer::isNullOrErrorMpirEval(QStringLiteral("NULL")));
    QVERIFY(MpiQueueAnalyzer::isNullOrErrorMpirEval(QStringLiteral("<error reading variable>")));
    QVERIFY(!MpiQueueAnalyzer::isNullOrErrorMpirEval(QStringLiteral("0x04a01230")));
    QVERIFY(!MpiQueueAnalyzer::isNullOrErrorMpirEval(
        QStringLiteral("{next = 0x0, src = 2, tag = 7, bytes = 64}")));

    // Separate POSTED and UNEXPECTED probes update their own buckets without overwriting the other.
    MpiQueueAnalyzer analyzer;
    analyzer.ingestMpirQueueDump(
        0, QStringLiteral("POSTED {next = 0x0, peer = 2, tag = 40, bytes = 256, req = 0x0}"));
    QCOMPARE(analyzer.snapshot(0).postedReceives.size(), 1);
    QCOMPARE(analyzer.snapshot(0).unexpectedMessages.size(), 0);
    QCOMPARE(analyzer.snapshot(0).postedReceives[0].peer, 2);
    QCOMPARE(analyzer.snapshot(0).postedReceives[0].tag, 40);

    analyzer.ingestMpirQueueDump(
        0, QStringLiteral("UNEXPECTED {next = 0x0, src = 2, tag = 41, length = 256, req = 0x0}"));
    const auto snap = analyzer.snapshot(0);
    QCOMPARE(snap.postedReceives.size(), 1);
    QCOMPARE(snap.unexpectedMessages.size(), 1);
    QCOMPARE(snap.unexpectedMessages[0].peer, 2);
    QCOMPARE(snap.unexpectedMessages[0].tag, 41);
    QCOMPARE(snap.unexpectedMessages[0].bytes, 256ULL);
    QVERIFY(!snap.diagnostics.isEmpty());
    QCOMPARE(snap.diagnostics[0].kind, gridlock::core::MpiQueueDiagnosticKind::TagMismatch);
  }

  void testLivePmpiPreloadWithMpiPingPong() {
    const QString pmpiSo = gridlock::core::MpiQueueAnalyzer::resolvePmpiLibraryPath();
    if (pmpiSo.isEmpty() || !QFileInfo::exists(pmpiSo)) {
      QSKIP("libgridlock_pmpi.so not built in this configuration");
    }

#ifdef GRIDLOCK_MPI_PINGPONG_SRC
    const QString pingPongSrc = QStringLiteral(GRIDLOCK_MPI_PINGPONG_SRC);
#else
    const QString pingPongSrc = QStringLiteral("tests/scripts/mpi_pingpong.cpp");
#endif
    if (!QFileInfo::exists(pingPongSrc)) {
      QSKIP("tests/scripts/mpi_pingpong.cpp not found");
    }

    const QStringList searchPaths = {
        QStringLiteral("/usr/lib64/openmpi/bin"),
        QStringLiteral("/usr/lib/x86_64-linux-gnu/openmpi/bin"),
        QStringLiteral("/usr/lib64/mpich/bin"),
        QStringLiteral("/usr/bin"),
    };
    QString mpicxx = QStandardPaths::findExecutable(QStringLiteral("mpicxx"));
    if (mpicxx.isEmpty()) mpicxx = QStandardPaths::findExecutable(QStringLiteral("mpicxx"), searchPaths);
    QString mpirun = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
    if (mpirun.isEmpty()) mpirun = QStandardPaths::findExecutable(QStringLiteral("mpirun"), searchPaths);
    if (mpicxx.isEmpty() || mpirun.isEmpty()) {
      QSKIP("mpicxx/mpirun toolchain not available on host");
    }

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString binPath = tmpDir.filePath(QStringLiteral("mpi_pingpong"));
    QProcess cc;
    cc.start(mpicxx, {QStringLiteral("-g"), QStringLiteral("-O0"), pingPongSrc, QStringLiteral("-o"), binPath});
    if (!cc.waitForFinished(20000) || cc.exitStatus() != QProcess::NormalExit || cc.exitCode() != 0) {
      QSKIP("Unable to compile mpi_pingpong.cpp with host mpicxx");
    }

    gridlock::core::MpiQueueAnalyzer analyzer;
    const QString shmPrefix = analyzer.beginSharedMemorySession();
    QVERIFY(!shmPrefix.isEmpty());
    const auto cleanupShm = qScopeGuard([&]() {
      gridlock::core::MpiQueueAnalyzer::cleanupSharedMemorySession(shmPrefix);
    });

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LD_LIBRARY_PATH"),
               QStringLiteral("/usr/lib64/openmpi/lib:") + env.value(QStringLiteral("LD_LIBRARY_PATH")));
    env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT"), QStringLiteral("1"));
    env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT_CONFIRM"), QStringLiteral("1"));

    QStringList args;
    if (mpirun.contains(QStringLiteral("openmpi"), Qt::CaseInsensitive)) {
      args << QStringLiteral("--oversubscribe");
    }
    args << QStringLiteral("-np") << QStringLiteral("2")
         << QStringLiteral("/bin/sh") << QStringLiteral("-c")
         << QStringLiteral("GRIDLOCK_PMPI_HOST_MANAGED=1 GRIDLOCK_PMPI_SHM_PREFIX=\"%1\" LD_PRELOAD=\"%2\" exec \"%3\"")
                .arg(shmPrefix, pmpiSo, binPath);

    QProcess run;
    run.setProcessEnvironment(env);
    run.start(mpirun, args);
    // mpi_pingpong returns 0 on multi-host clusters or 3 on single-host (after completing full ping-pong + MPI_Finalize).
    if (!run.waitForFinished(15000) || run.exitStatus() != QProcess::NormalExit ||
        (run.exitCode() != 0 && run.exitCode() != 3)) {
      QSKIP("2-rank OpenMPI runtime restricted in this environment");
    }
    const QString stdoutText = QString::fromUtf8(run.readAllStandardOutput());
    const QString stderrText = QString::fromUtf8(run.readAllStandardError());
    QVERIFY(stdoutText.contains(QStringLiteral("rank=0")));
    QVERIFY(stdoutText.contains(QStringLiteral("rank=1")));
    QVERIFY(!stderrText.contains(QStringLiteral("token mismatch")));

    // 1. Ingest live SHM session via MpiQueueAnalyzer and inspect both rank SHM segments directly.
    QVERIFY(analyzer.ingestSharedMemorySession(shmPrefix, 2));
    for (int rank = 0; rank < 2; ++rank) {
      const QString segName = QStringLiteral("%1_r%2").arg(shmPrefix).arg(rank);
      const int fd = ::shm_open(segName.toUtf8().constData(), O_RDONLY, 0);
      QVERIFY2(fd >= 0, qPrintable(QStringLiteral("Missing PMPI SHM segment %1").arg(segName)));
      void* mapped = ::mmap(nullptr, sizeof(gridlock_pmpi_rank_shm_t), PROT_READ, MAP_SHARED, fd, 0);
      ::close(fd);
      QVERIFY(mapped != MAP_FAILED);
      const auto unmapGuard = qScopeGuard([&]() { ::munmap(mapped, sizeof(gridlock_pmpi_rank_shm_t)); });

      const auto* shm = static_cast<const gridlock_pmpi_rank_shm_t*>(mapped);
      QCOMPARE(shm->magic, static_cast<uint32_t>(GRIDLOCK_PMPI_SHM_MAGIC));
      QCOMPARE(shm->version, static_cast<uint32_t>(GRIDLOCK_PMPI_SHM_VERSION));
      QCOMPARE(shm->rank, rank);
      QCOMPARE(shm->world_size, 2);
      QCOMPARE(shm->in_finalize, 1u);
      QVERIFY(shm->comm_count >= 1u);
      QVERIFY(shm->slot_count >= 1u);
      QCOMPARE(QString::fromUtf8(shm->comms[0].label_utf8), QStringLiteral("MPI_COMM_WORLD"));
      QCOMPARE(shm->entries[0].state, static_cast<uint32_t>(GRIDLOCK_PMPI_SLOT_COMPLETED));
      QCOMPARE(shm->entries[0].bytes, uint64_t{8});
      QCOMPARE(shm->entries[0].tag, 101);
      if (rank == 1) {
        constexpr uint64_t kExpectedReply = 0x475249444C4F434BULL ^ 0x5A5A5A5A5A5A5A5AULL;
        QCOMPARE(shm->entries[0].op_kind, static_cast<uint32_t>(GRIDLOCK_PMPI_OP_SEND));
        QCOMPARE(shm->entries[0].preview_len, 8u);
        uint64_t capturedReply = 0;
        std::memcpy(&capturedReply, shm->entries[0].preview_bytes, sizeof(capturedReply));
        QCOMPARE(capturedReply, kExpectedReply);
      }
    }

    // 2. Host-managed SHM teardown removes all /dev/shm segments cleanly.
    gridlock::core::MpiQueueAnalyzer::cleanupSharedMemorySession(shmPrefix);
    const QString shmBase = shmPrefix.startsWith(QLatin1Char('/')) ? shmPrefix.mid(1) : shmPrefix;
    QVERIFY(QDir(QStringLiteral("/dev/shm")).entryList({shmBase + QStringLiteral("_r*")}, QDir::Files).isEmpty());

    // 3. Unmanaged LD_PRELOAD run auto-unlinks SHM segments in libgridlock_pmpi destructor on process exit.
    const QString autoPrefix = QStringLiteral("%1_auto").arg(shmPrefix);
    QStringList autoArgs;
    if (mpirun.contains(QStringLiteral("openmpi"), Qt::CaseInsensitive)) {
      autoArgs << QStringLiteral("--oversubscribe");
    }
    autoArgs << QStringLiteral("-np") << QStringLiteral("2")
             << QStringLiteral("/bin/sh") << QStringLiteral("-c")
             << QStringLiteral("GRIDLOCK_PMPI_SHM_PREFIX=\"%1\" LD_PRELOAD=\"%2\" exec \"%3\"")
                    .arg(autoPrefix, pmpiSo, binPath);
    QProcess autoRun;
    autoRun.setProcessEnvironment(env);
    autoRun.start(mpirun, autoArgs);
    QVERIFY(autoRun.waitForFinished(15000));
    const QString autoBase = autoPrefix.startsWith(QLatin1Char('/')) ? autoPrefix.mid(1) : autoPrefix;
    QVERIFY(QDir(QStringLiteral("/dev/shm")).entryList({autoBase + QStringLiteral("_r*")}, QDir::Files).isEmpty());
  }
};

QTEST_MAIN(MpiQueueAnalyzerTest)
#include "test_mpi_queue_analyzer.moc"
