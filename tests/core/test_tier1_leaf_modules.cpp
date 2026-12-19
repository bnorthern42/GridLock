/**
 * @file test_tier1_leaf_modules.cpp
 * @brief Focused unit tests for Tier 1 leaf modules: WorkspaceGitBranchProbe,
 *        ProcessScanner, HpcIpcCleaner, ProcSmapsCollector, GridlockMemtrackSource,
 *        DebugCommands, HpcBackend, and MockHpcBackend.
 */

#include <csignal>
#include <cstring>
#include <memory>
#include <unistd.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaType>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/commands/DebugCommands.hpp"
#include "core/hpc/HpcBackend.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "core/hpc/analysis/GridlockMemtrackSource.hpp"
#include "core/hpc/analysis/MockHpcBackend.hpp"
#include "core/hpc/analysis/ProcSmapsCollector.hpp"
#include "core/hpc/dap/DapCoordinator.hpp"
#include "core/hpc/system/HpcIpcCleaner.hpp"
#include "core/hpc/system/ProcessScanner.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/utils/WorkspaceGitBranchProbe.hpp"

namespace {

bool writeFileBytes(const QString& path, const QByteArray& bytes) {
  QFileInfo fi(path);
  if (!QDir().mkpath(fi.absolutePath())) return false;
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(bytes) == bytes.size();
}

pid_t findUnusedDeadPid() {
  for (pid_t candidate = 4194300; candidate > 300000; candidate -= 17) {
    errno = 0;
    if (::kill(candidate, 0) == -1 && errno == ESRCH) {
      return candidate;
    }
  }
  return 999999;
}

class StubBackendCoordinator final : public IBackendCoordinator {
 public:
  explicit StubBackendCoordinator(QObject* parent = nullptr) : IBackendCoordinator(parent) {}

  int continueCalls = 0;
  int lastContinueThread = -999;
  int stepOverCalls = 0;
  int lastStepOverThread = -999;
  int stepIntoCalls = 0;
  int lastStepIntoThread = -999;
  int pauseCalls = 0;
  int lastPauseThread = -999;
  int signalDispCalls = 0;
  QString lastSignalName;
  SignalDispositionFlags lastSignalFlags = SignalDispositionFlag::None;

  void stepOver(int threadId) override {
    ++stepOverCalls;
    lastStepOverThread = threadId;
  }
  void stepInto(int threadId) override {
    ++stepIntoCalls;
    lastStepIntoThread = threadId;
  }
  void stepInstruction(int) override {}
  void continueExecution(int threadId) override {
    ++continueCalls;
    lastContinueThread = threadId;
  }
  void pauseExecution(int threadId) override {
    ++pauseCalls;
    lastPauseThread = threadId;
  }
  void setSignalDisposition(const QString& signalName, SignalDispositionFlags flags) override {
    ++signalDispCalls;
    lastSignalName = signalName;
    lastSignalFlags = flags;
  }
  void evaluateExpression(int, const QString&) override {}
  void terminateSession() override {}
  void readMemory(int, const QString&, int) override {}
  void launchParallelSession(const QString&, int) override {}
  void setBreakpoint(const QString&, int, const QString&, int) override {}
  void clearBreakpoints() override {}
  QString activeEngineName() const override { return QStringLiteral("Stub"); }
  qint64 pidForRank(int) const override { return 0; }
  bool attachToProcess(qint64) override { return false; }
  QString currentBinaryPath() const override { return {}; }
  int processCount() const override { return 0; }
};

}  // namespace

class TestTier1LeafModules : public QObject {
  Q_OBJECT

 private slots:
  void testWorkspaceGitBranchProbeBranchesDetachedWorktreeAndFallbacks();
  void testProcessScannerMalformedEntriesFilteringAndPtraceScope();
  void testHpcIpcCleanerFifoSweepShmCleanupAndHostfileAnalysis();
  void testProcSmapsCollectorAndMemtrackTsvIntegration();
  void testDebugCommandsExecutionAndNullGuards();
  void testHpcBackendAndMockHpcBackendContract();
};

void TestTier1LeafModules::testWorkspaceGitBranchProbeBranchesDetachedWorktreeAndFallbacks() {
  using gridlock::core::utils::GitBranchSnapshot;
  using gridlock::core::utils::WorkspaceGitBranchProbe;

  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());

  // 1. Standard Git repo initialized via `git init` (or synthetic fallback if git absent).
  const QString repoDir = tmpDir.filePath(QStringLiteral("repo"));
  QVERIFY(QDir().mkpath(repoDir));
  const QString nestedDir = QDir(repoDir).filePath(QStringLiteral("src/deep/sub"));
  QVERIFY(QDir().mkpath(nestedDir));

  QProcess gitInit;
  gitInit.start(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("feature/hardening"), repoDir});
  const bool hasGit = gitInit.waitForFinished(5000) && gitInit.exitCode() == 0;
  if (!hasGit) {
    QVERIFY(writeFileBytes(QDir(repoDir).filePath(QStringLiteral(".git/HEAD")),
                           "ref: refs/heads/feature/hardening\n"));
  }

  const GitBranchSnapshot stdSnap = WorkspaceGitBranchProbe::inspectDirectory(nestedDir);
  QVERIFY(stdSnap.inGitRepo);
  QVERIFY(!stdSnap.detachedHead);
  QCOMPARE(stdSnap.vcsKind, QStringLiteral("GIT"));
  QCOMPARE(stdSnap.branchName, QStringLiteral("feature/hardening"));

  // 2. Detached HEAD state (40-char commit SHA).
  const QString detachedDir = tmpDir.filePath(QStringLiteral("detached_repo"));
  QVERIFY(writeFileBytes(QDir(detachedDir).filePath(QStringLiteral(".git/HEAD")),
                         "0123456789abcdef0123456789abcdef01234567\n"));
  const GitBranchSnapshot detSnap = WorkspaceGitBranchProbe::inspectDirectory(detachedDir);
  QVERIFY(detSnap.inGitRepo);
  QVERIFY(detSnap.detachedHead);
  QCOMPARE(detSnap.branchName, QStringLiteral("@0123456"));

  // Malformed HEAD content must be rejected cleanly.
  const QString badHeadDir = tmpDir.filePath(QStringLiteral("bad_head"));
  QVERIFY(writeFileBytes(QDir(badHeadDir).filePath(QStringLiteral(".git/HEAD")), "not_a_ref_or_sha\n"));
  QVERIFY(!WorkspaceGitBranchProbe::inspectDirectory(badHeadDir).inGitRepo);

  // 3. Git worktree (`.git` file pointing via relative `gitdir:`).
  const QString wtMeta = tmpDir.filePath(QStringLiteral("wt_store/worktrees/wt1"));
  QVERIFY(writeFileBytes(QDir(wtMeta).filePath(QStringLiteral("HEAD")), "ref: refs/heads/worktree-branch\n"));
  const QString wtCheckout = tmpDir.filePath(QStringLiteral("wt_checkout"));
  QVERIFY(writeFileBytes(QDir(wtCheckout).filePath(QStringLiteral(".git")),
                         "gitdir: ../wt_store/worktrees/wt1\n"));
  const GitBranchSnapshot wtSnap = WorkspaceGitBranchProbe::inspectDirectory(wtCheckout);
  QVERIFY(wtSnap.inGitRepo);
  QVERIFY(!wtSnap.detachedHead);
  QCOMPARE(wtSnap.branchName, QStringLiteral("worktree-branch"));

  // Broken worktree `.git` file pointing to a missing target must not crash.
  const QString brokenWt = tmpDir.filePath(QStringLiteral("broken_wt"));
  QVERIFY(writeFileBytes(QDir(brokenWt).filePath(QStringLiteral(".git")), "gitdir: ../does_not_exist\n"));
  QVERIFY(!WorkspaceGitBranchProbe::inspectDirectory(brokenWt).inGitRepo);

  // 4. Non-repo directory, non-existent path, and empty path.
  const QString plainDir = tmpDir.filePath(QStringLiteral("not_a_repo"));
  QVERIFY(QDir().mkpath(plainDir));
  QVERIFY(!WorkspaceGitBranchProbe::inspectDirectory(plainDir).inGitRepo);
  QVERIFY(!WorkspaceGitBranchProbe::inspectDirectory(tmpDir.filePath(QStringLiteral("missing_xyz"))).inGitRepo);
  QVERIFY(!WorkspaceGitBranchProbe::inspectDirectory(QString()).inGitRepo);

  // 5. Stripped PATH + missing git executable fallback: probe still resolves branch synchronously without hanging.
  const QByteArray oldPath = qgetenv("PATH");
  auto restorePath = qScopeGuard([&]() { qputenv("PATH", oldPath); });
  qputenv("PATH", QByteArray());

  WorkspaceGitBranchProbe probe;
  QSignalSpy spy(&probe, &WorkspaceGitBranchProbe::branchChanged);
  probe.setVcsExecutablePath(QStringLiteral("/nonexistent/bin/git_missing"));
  probe.setWorkspaceRoot(repoDir);
  QVERIFY(probe.isInGitRepo());
  QCOMPARE(probe.currentBranchDisplay(), QStringLiteral("feature/hardening"));
  QCOMPARE(probe.currentStatusBadgeText(), QStringLiteral("GIT: feature/hardening"));
  QVERIFY(spy.count() >= 1);

  // Disabling clears badge and emits (empty, false); switching to non-repo clears state cleanly.
  probe.setEnabled(false);
  QVERIFY(!probe.isInGitRepo());
  QVERIFY(probe.currentBranchDisplay().isEmpty());
  QVERIFY(probe.currentStatusBadgeText().isEmpty());

  probe.setEnabled(true);
  probe.setWorkspaceRoot(plainDir);
  QVERIFY(!probe.isInGitRepo());
  QVERIFY(probe.currentBranchDisplay().isEmpty());
}

void TestTier1LeafModules::testProcessScannerMalformedEntriesFilteringAndPtraceScope() {
  using gridlock::ProcessEntry;
  using gridlock::ProcessScanner;
  using gridlock::compareProcessEntriesForAttach;

  QTemporaryDir procTmp;
  QVERIFY(procTmp.isValid());
  const QString procRoot = procTmp.path();
  const uid_t myUid = ::geteuid();

  // Non-numeric procfs directories must be skipped silently.
  QVERIFY(QDir().mkpath(QDir(procRoot).filePath(QStringLiteral("self"))));
  QVERIFY(QDir().mkpath(QDir(procRoot).filePath(QStringLiteral("sys"))));

  // Empty/unreadable PID directory (no comm, no status) must be skipped without aborting scan.
  QVERIFY(QDir().mkpath(QDir(procRoot).filePath(QStringLiteral("1001"))));

  // PID 2001: Valid MPI rank 1 (OpenMPI NUL-delimited environ & cmdline).
  const QString p2001 = QDir(procRoot).filePath(QStringLiteral("2001"));
  QVERIFY(writeFileBytes(p2001 + QStringLiteral("/comm"), "solver_mpi\n"));
  QVERIFY(writeFileBytes(p2001 + QStringLiteral("/status"),
                         QStringLiteral("Name:\tsolver_mpi\nPPid:\t1999\nUid:\t%1\t%1\t%1\t%1\n").arg(myUid).toUtf8()));
  QVERIFY(writeFileBytes(p2001 + QStringLiteral("/cmdline"),
                         QByteArray("/opt/bin/solver_mpi\0--iter\0""50\0", 29)));
  QVERIFY(writeFileBytes(p2001 + QStringLiteral("/exe"), "/opt/bin/solver_mpi"));
  QVERIFY(writeFileBytes(p2001 + QStringLiteral("/environ"),
                         QByteArray("OMPI_COMM_WORLD_RANK=1\0OMPI_MCA_ess_base_jobid=job42\0", 53)));

  // PID 2000: Valid MPI rank 0 in same job (world size omitted -> backfilled to 2).
  const QString p2000 = QDir(procRoot).filePath(QStringLiteral("2000"));
  QVERIFY(writeFileBytes(p2000 + QStringLiteral("/comm"), "solver_mpi\n"));
  QVERIFY(writeFileBytes(p2000 + QStringLiteral("/status"),
                         QStringLiteral("Name:\tsolver_mpi\nPPid:\t1999\nUid:\t%1\t%1\t%1\t%1\n").arg(myUid).toUtf8()));
  QVERIFY(writeFileBytes(p2000 + QStringLiteral("/cmdline"), QByteArray("/opt/bin/solver_mpi\0", 20)));
  QVERIFY(writeFileBytes(p2000 + QStringLiteral("/environ"),
                         QByteArray("OMPI_COMM_WORLD_RANK=0\nOMPI_MCA_ess_base_jobid=job42\n")));

  // PID 3001: Empty/malformed cmdline and missing comm (falls back to status Name and `[name]`).
  const QString p3001 = QDir(procRoot).filePath(QStringLiteral("3001"));
  QVERIFY(writeFileBytes(p3001 + QStringLiteral("/status"),
                         QStringLiteral("Name:\tkworker_sim\nPPid:\t2\nUid:\t%1\t%1\t%1\t%1\n").arg(myUid).toUtf8()));
  QVERIFY(writeFileBytes(p3001 + QStringLiteral("/cmdline"), QByteArray()));

  // PID 4001: Other UID process (must be excluded when currentUserOnly == true).
  const uid_t otherUid = myUid + 12345u;
  const QString p4001 = QDir(procRoot).filePath(QStringLiteral("4001"));
  QVERIFY(writeFileBytes(p4001 + QStringLiteral("/comm"), "other_daemon\n"));
  QVERIFY(writeFileBytes(p4001 + QStringLiteral("/status"),
                         QStringLiteral("Name:\tother_daemon\nPPid:\t1\nUid:\t%1\t%1\t%1\t%1\n").arg(otherUid).toUtf8()));

  const QList<ProcessEntry> allProcs = ProcessScanner::scanRunningProcesses(procRoot, false);
  QCOMPARE(allProcs.size(), 4);
  // MPI processes sort ahead of standalone processes, ascending by rank.
  QCOMPARE(allProcs[0].pid, static_cast<pid_t>(2000));
  QCOMPARE(allProcs[0].mpiRank, 0);
  QCOMPARE(allProcs[0].mpiWorldSize, 2);
  QCOMPARE(allProcs[0].mpiJobTag, QStringLiteral("solver_mpi (job42)"));
  QCOMPARE(allProcs[1].pid, static_cast<pid_t>(2001));
  QCOMPARE(allProcs[1].mpiRank, 1);
  QCOMPARE(allProcs[1].mpiWorldSize, 2);
  QCOMPARE(allProcs[1].cmdline, QStringLiteral("/opt/bin/solver_mpi --iter 50"));

  // Standalone PID 4001 (newest PID) then PID 3001 with empty cmdline fallback `[kworker_sim]`.
  QCOMPARE(allProcs[2].pid, static_cast<pid_t>(4001));
  QCOMPARE(allProcs[3].pid, static_cast<pid_t>(3001));
  QCOMPARE(allProcs[3].name, QStringLiteral("kworker_sim"));
  QCOMPARE(allProcs[3].cmdline, QStringLiteral("[kworker_sim]"));

  const QList<ProcessEntry> userProcs = ProcessScanner::scanRunningProcesses(procRoot, true);
  QCOMPARE(userProcs.size(), 3);
  for (const ProcessEntry& e : userProcs) {
    QCOMPARE(e.uid, myUid);
  }

  // Comparator strict weak ordering: ranked before unranked, then rank, then pid.
  QVERIFY(compareProcessEntriesForAttach(allProcs[0], allProcs[1]));
  QVERIFY(compareProcessEntriesForAttach(allProcs[1], allProcs[3]));
  QVERIFY(!compareProcessEntriesForAttach(allProcs[3], allProcs[0]));

  // Non-existent procRoot returns empty cleanly.
  QVERIFY(ProcessScanner::scanRunningProcesses(procRoot + QStringLiteral("/missing")).isEmpty());

  // ptrace_scope parsing on valid, malformed, and missing sysctl files.
  const QString ptrace1 = procTmp.filePath(QStringLiteral("ptrace_1"));
  const QString ptraceBad = procTmp.filePath(QStringLiteral("ptrace_bad"));
  QVERIFY(writeFileBytes(ptrace1, "1\n"));
  QVERIFY(writeFileBytes(ptraceBad, "invalid_value\n"));
  QCOMPARE(ProcessScanner::checkPtraceScope(ptrace1), 1);
  QCOMPARE(ProcessScanner::checkPtraceScope(ptraceBad), 0);
  QCOMPARE(ProcessScanner::checkPtraceScope(procTmp.filePath(QStringLiteral("no_such_sysctl"))), 0);
}

void TestTier1LeafModules::testHpcIpcCleanerFifoSweepShmCleanupAndHostfileAnalysis() {
  using gridlock::core::FifoSweepResult;
  using gridlock::core::HostfileAnalysis;
  using gridlock::core::HpcIpcCleaner;
  using gridlock::core::ShmCleanupResult;

  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());

  // 1. Stale FIFO directory sweep in isolated temp dir.
  const pid_t selfPid = ::getpid();
  const pid_t deadPid = findUnusedDeadPid();
  const QString deadFifoDir = tmpDir.filePath(QStringLiteral("gridlock_mi_%1_0").arg(deadPid));
  const QString liveFifoDir = tmpDir.filePath(QStringLiteral("gridlock_mi_%1_1").arg(selfPid));
  const QString otherDir = tmpDir.filePath(QStringLiteral("unrelated_dir"));
  const QString symTarget = tmpDir.filePath(QStringLiteral("real_keep_dir"));
  const QString symFifoDir = tmpDir.filePath(QStringLiteral("gridlock_mi_%1_9").arg(deadPid));

  QVERIFY(writeFileBytes(deadFifoDir + QStringLiteral("/rank0.in"), "stale"));
  QVERIFY(writeFileBytes(liveFifoDir + QStringLiteral("/rank0.in"), "live"));
  QVERIFY(QDir().mkpath(otherDir));
  QVERIFY(QDir().mkpath(symTarget));
  QVERIFY(QFile::link(symTarget, symFifoDir));

  const FifoSweepResult sweep = HpcIpcCleaner::sweepStaleFifoDirectories(tmpDir.path(), selfPid);
  QCOMPARE(sweep.removedDirs, 1);
  QCOMPARE(sweep.preservedLiveDirs, 1);
  QVERIFY(!QFileInfo::exists(deadFifoDir));
  QVERIFY(QFileInfo::exists(liveFifoDir));
  QVERIFY(QFileInfo::exists(otherDir));
  QVERIFY(QFileInfo::exists(symTarget));

  // 2. PSM3 shared-memory cleanup in isolated temp dir (never touches real /dev/shm).
  QTemporaryDir shmTmp;
  QVERIFY(shmTmp.isValid());
  const QString shmOwned = shmTmp.filePath(QStringLiteral("psm3_shm.unit_test_1"));
  const QString shmKeep = shmTmp.filePath(QStringLiteral("other_segment.dat"));
  const QString shmSymTarget = shmTmp.filePath(QStringLiteral("target_secret.dat"));
  const QString shmSymLink = shmTmp.filePath(QStringLiteral("psm3_shm.symlink"));
  QVERIFY(writeFileBytes(shmOwned, QByteArray(128, 'x')));
  QVERIFY(writeFileBytes(shmKeep, QByteArray(64, 'k')));
  QVERIFY(writeFileBytes(shmSymTarget, QByteArray(32, 's')));
  QVERIFY(QFile::link(shmSymTarget, shmSymLink));

  // Mismatched UID must skip owned file without removing it.
  const uint myUid = static_cast<uint>(::geteuid());
  const ShmCleanupResult wrongUidRes = HpcIpcCleaner::cleanHpcFabricRemnants(shmTmp.path(), myUid + 1u);
  QCOMPARE(wrongUidRes.filesRemoved, 0);
  QCOMPARE(wrongUidRes.skippedOtherUser, 1);
  QVERIFY(QFileInfo::exists(shmOwned));

  // Matching UID removes psm3_shm.* regular file, skips symlink and unrelated files.
  const ShmCleanupResult cleanRes = HpcIpcCleaner::cleanHpcFabricRemnants(shmTmp.path(), myUid);
  QCOMPARE(cleanRes.filesRemoved, 1);
  QCOMPARE(cleanRes.bytesReclaimed, static_cast<qint64>(128));
  QVERIFY(!QFileInfo::exists(shmOwned));
  QVERIFY(QFileInfo::exists(shmKeep));
  QVERIFY(QFileInfo::exists(shmSymTarget));

  // 3. Hostname classification, hostfile analysis, arg extraction, and Slurm multi-node check.
  QVERIFY(HpcIpcCleaner::isLocalHostname(QStringLiteral("localhost"), QStringLiteral("login01.hpc.edu")));
  QVERIFY(HpcIpcCleaner::isLocalHostname(QStringLiteral("127.0.0.1:4"), QStringLiteral("login01.hpc.edu")));
  QVERIFY(HpcIpcCleaner::isLocalHostname(QStringLiteral("::1"), QStringLiteral("login01.hpc.edu")));
  QVERIFY(HpcIpcCleaner::isLocalHostname(QStringLiteral("alice@login01"), QStringLiteral("login01.hpc.edu")));
  QVERIFY(!HpcIpcCleaner::isLocalHostname(QStringLiteral("compute02.hpc.edu:8"), QStringLiteral("login01.hpc.edu")));

  const HostfileAnalysis hf = HpcIpcCleaner::analyzeHostfileContent(
      QStringLiteral("# comment\nlocalhost slots=4\ncompute02 slots=8\ncompute02 slots=8\n"),
      QStringLiteral("login01.hpc.edu"));
  QVERIFY(hf.hasRemoteHosts);
  QCOMPARE(hf.localHosts, QStringList{QStringLiteral("localhost")});
  QCOMPARE(hf.remoteHosts, QStringList{QStringLiteral("compute02")});

  QCOMPARE(HpcIpcCleaner::extractHostfileFromArgs({QStringLiteral("-np"), QStringLiteral("4"),
                                                   QStringLiteral("--hostfile=/tmp/hosts.txt")}),
           QStringLiteral("/tmp/hosts.txt"));
  QCOMPARE(HpcIpcCleaner::extractHostfileFromArgs({QStringLiteral("-f"), QStringLiteral("/tmp/mf")}),
           QStringLiteral("/tmp/mf"));

  QProcessEnvironment slurmEnv;
  slurmEnv.insert(QStringLiteral("SLURM_NNODES"), QStringLiteral("4"));
  QVERIFY(HpcIpcCleaner::isMultiNodeSlurmAllocation(slurmEnv));
  QVERIFY(HpcIpcCleaner::multiNodeFifoWarningMessage(hf.remoteHosts, false).contains(QStringLiteral("compute02")));
}

void TestTier1LeafModules::testProcSmapsCollectorAndMemtrackTsvIntegration() {
  using gridlock::core::MemoryProfileEntry;
  using gridlock::core::ProcSmapsCollector;

  QTemporaryDir procTmp;
  QTemporaryDir rtTmp;
  QVERIFY(procTmp.isValid() && rtTmp.isValid());

  const QByteArray oldXdgRuntime = qgetenv("XDG_RUNTIME_DIR");
  const QByteArray oldMemSo = qgetenv("GRIDLOCK_MEMTRACK_SO");
  const QByteArray oldMemDir = qgetenv("GRIDLOCK_MEMTRACK_DIR");
  auto restoreEnv = qScopeGuard([&]() {
    if (oldXdgRuntime.isEmpty()) qunsetenv("XDG_RUNTIME_DIR");
    else qputenv("XDG_RUNTIME_DIR", oldXdgRuntime);
    if (oldMemSo.isEmpty()) qunsetenv("GRIDLOCK_MEMTRACK_SO");
    else qputenv("GRIDLOCK_MEMTRACK_SO", oldMemSo);
    if (oldMemDir.isEmpty()) qunsetenv("GRIDLOCK_MEMTRACK_DIR");
    else qputenv("GRIDLOCK_MEMTRACK_DIR", oldMemDir);
  });
  qputenv("XDG_RUNTIME_DIR", rtTmp.path().toUtf8());

  // 1. Verify embedded GridlockMemtrackSource C99 interposer string and disable cleanup.
  const char* cSrc = gridlock::core::preloadTrackerCSource();
  QVERIFY(cSrc != nullptr && std::strlen(cSrc) > 1000);
  QVERIFY(std::strstr(cSrc, "MIN_TRACK_BYTES") != nullptr);
  QVERIFY(std::strstr(cSrc, "O_NOFOLLOW") != nullptr);
  QVERIFY(std::strstr(cSrc, "boot_alloc") != nullptr);
  QVERIFY(ProcSmapsCollector::syncPreloadTrackerEnvironment(false).isEmpty());
  QVERIFY(!qEnvironmentVariableIsSet("GRIDLOCK_MEMTRACK_SO"));

  // 2. Synthetic `/proc/<pid>/smaps` covering heap, anon mmap, hugepages/swap, zero-RSS, shared lib, /dev/shm, stack, vdso, and malformed lines.
  const qint64 pidA = 77101;
  const QByteArray smapsFixture =
      "00400000-00405000 r-xp 00000000 08:01 12345 /usr/lib64/libsolver.so\n"
      "Size:                 20 kB\n"
      "Rss:                  16 kB\n"
      "Private_Dirty:         4 kB\n"
      "00600000-00700000 rw-p 00000000 00:00 0 [heap]\n"
      "Size:               1024 kB\n"
      "Rss:                 512 kB\n"
      "Private_Dirty:       512 kB\n"
      "Swap:                 64 kB\n"
      "7f0000000000-7f0000400000 rw-p 00000000 00:00 0\n"
      "Size:               4096 kB\n"
      "Rss:                2048 kB\n"
      "Private_Dirty:      2048 kB\n"
      "AnonHugePages:      2048 kB\n"
      "7f0001000000-7f0001010000 rw-s 00000000 00:15 999 /dev/shm/psm3_shm.0\n"
      "Size:                 64 kB\n"
      "Rss:                  32 kB\n"
      "Private_Dirty:         0 kB\n"
      "7f0002000000-7f0002010000 r--p 00000000 08:01 888 /usr/lib64/libzero_rss.so\n"
      "Size:                 64 kB\n"
      "Rss:                   0 kB\n"
      "7ffd00000000-7ffd00021000 rw-p 00000000 00:00 0 [stack]\n"
      "Rss:                  12 kB\n"
      "Private_Dirty:        12 kB\n"
      "7ffd00100000-7ffd00102000 r-xp 00000000 00:00 0 [vdso]\n"
      "Rss:                   4 kB\n"
      "MALFORMED LINE WITHOUT ADDRESSES\n"
      "Rss: not_a_number\n";
  QVERIFY(writeFileBytes(QStringLiteral("%1/%2/smaps").arg(procTmp.path()).arg(pidA), smapsFixture));

  // Add sidecar memtrack TSV with valid mangled C++ symbol, zero-live row, and malformed row.
  const QString memDir = QDir(rtTmp.path()).filePath(QStringLiteral("gridlock_memtrack"));
  QVERIFY(QDir().mkpath(memDir));
  QFile::setPermissions(memDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  const QString tsvA = QDir(memDir).filePath(QStringLiteral("gridlock_mem_%1.tsv").arg(pidA));
  QVERIFY(writeFileBytes(tsvA,
                         "/usr/bin/app\t_ZN4demo6Solver5solveEv\t1048576\t2097152\t12\n"
                         "/usr/bin/app\tzero_live\t0\t65536\t1\n"
                         "malformed_only_two_cols\tbad\n"));

  const QVector<MemoryProfileEntry> entries = ProcSmapsCollector::collectEntriesForPid(pidA, procTmp.path());
  auto findByName = [&](const QString& needle) -> const MemoryProfileEntry* {
    for (const auto& e : entries) {
      if (e.name.contains(needle)) return &e;
    }
    return nullptr;
  };

  // Tracked heap entry demangled and deducted cleanly from anonRss (2048 kB - 1024 kB = 1024 kB).
  const auto* tracked = findByName(QStringLiteral("demo::Solver::solve()"));
  QVERIFY(tracked != nullptr);
  QCOMPARE(tracked->category, QStringLiteral("Heap / Call Site"));
  QCOMPARE(tracked->liveBytes, 1048576ULL);
  QCOMPARE(tracked->peakBytes, 2097152ULL);
  QCOMPARE(tracked->allocCount, 12ULL);

  const auto* anon = findByName(QStringLiteral("Anonymous mmap Arenas"));
  QVERIFY(anon != nullptr);
  QCOMPARE(anon->liveBytes, 1048576ULL);

  const auto* heap = findByName(QStringLiteral("Process Heap ([heap])"));
  QVERIFY(heap != nullptr);
  QCOMPARE(heap->liveBytes, 512ULL * 1024ULL);

  const auto* shared = findByName(QStringLiteral("libsolver.so"));
  QVERIFY(shared != nullptr);
  QCOMPARE(shared->category, QStringLiteral("Shared Lib"));
  QCOMPARE(shared->liveBytes, 16ULL * 1024ULL);

  const auto* shm = findByName(QStringLiteral("psm3_shm.0"));
  QVERIFY(shm != nullptr);
  QCOMPARE(shm->category, QStringLiteral("MPI /dev/shm"));

  QVERIFY(findByName(QStringLiteral("Thread Stacks")) != nullptr);
  QVERIFY(findByName(QStringLiteral("libzero_rss.so")) == nullptr);
  QVERIFY(findByName(QStringLiteral("[vdso]")) == nullptr);
  QVERIFY(findByName(QStringLiteral("zero_live")) == nullptr);

  // 3. Fallback to `/proc/<pid>/maps` when `smaps` is absent + symlink TSV rejection (`O_NOFOLLOW`).
  const qint64 pidB = 77102;
  QVERIFY(writeFileBytes(QStringLiteral("%1/%2/maps").arg(procTmp.path()).arg(pidB),
                         "00400000-00410000 r-xp 00000000 08:01 123 /usr/lib64/libsolver.so\n"));
  const QString realTarget = rtTmp.filePath(QStringLiteral("secret.tsv"));
  QVERIFY(writeFileBytes(realTarget, "/bin/evil\tsecret_fn\t999999\t999999\t1\n"));
  QVERIFY(QFile::link(realTarget, QDir(memDir).filePath(QStringLiteral("gridlock_mem_%1.tsv").arg(pidB))));

  const QVector<MemoryProfileEntry> entriesB = ProcSmapsCollector::collectEntriesForPid(pidB, procTmp.path());
  QCOMPARE(entriesB.size(), 1);
  QCOMPARE(entriesB[0].name, QStringLiteral("libsolver.so"));
  QCOMPARE(entriesB[0].liveBytes, 0x10000ULL);

  // 4. Merged multi-rank collection, invalid PID guard, demangle, and MB formatting.
  int sampledRanks = 0;
  const QVector<MemoryProfileEntry> merged =
      ProcSmapsCollector::collectMergedEntriesForPids({-1, 0, pidA, pidB}, &sampledRanks, procTmp.path());
  QCOMPARE(sampledRanks, 2);
  bool foundMergedLib = false;
  for (const auto& e : merged) {
    if (e.name == QStringLiteral("libsolver.so")) {
      QCOMPARE(e.liveBytes, (16ULL * 1024ULL) + 0x10000ULL);
      foundMergedLib = true;
    }
  }
  QVERIFY(foundMergedLib);
  QCOMPARE(ProcSmapsCollector::demangleSymbol(QStringLiteral("_ZN4demo6Solver5solveEv")),
           QStringLiteral("demo::Solver::solve()"));
  QCOMPARE(ProcSmapsCollector::demangleSymbol(QStringLiteral("plain_c_fn")), QStringLiteral("plain_c_fn"));
  QCOMPARE(ProcSmapsCollector::formatMegabytes(1024ULL * 1024ULL * 5ULL / 2ULL), QStringLiteral("2.50 MB"));
}

void TestTier1LeafModules::testDebugCommandsExecutionAndNullGuards() {
  using namespace gridlock::core::commands;

  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray oldCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  auto restoreCfg = qScopeGuard([&]() {
    if (oldCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", oldCfg);
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());

  StubBackendCoordinator stub;

  // 1. Null-coordinator and null-callback guards must be safe no-ops.
  LaunchCommand(nullptr, QStringLiteral("/bin/true"), 4).execute();
  LaunchCommand([](const QString&, int) -> IBackendCoordinator* { return nullptr; },
                QStringLiteral("/bin/true"), 4).execute();
  ContinueCommand(nullptr, -1).execute();
  StepCommand(nullptr, 1, false).execute();
  StepCommand(nullptr, 1, true).execute();
  PauseCommand(nullptr, -1).execute();
  TerminateCommand(nullptr).execute();
  ToggleBreakpointCommand(nullptr, QStringLiteral("main.cpp"), 12).execute();

  // 2. LaunchCommand forwards (binaryPath, ranks) and honors debuggerSettings().trapFpe.
  auto& cfg = gridlock::core::ConfigManager::instance();
  const auto prevDbg = cfg.debuggerSettings();
  auto restoreDbg = qScopeGuard([&]() { cfg.saveDebuggerSettings(prevDbg); });

  auto ds = prevDbg;
  ds.trapFpe = true;
  cfg.saveDebuggerSettings(ds);

  QString launchedBin;
  int launchedRanks = 0;
  LaunchCommand launchWithFpe(
      [&](const QString& bin, int ranks) -> IBackendCoordinator* {
        launchedBin = bin;
        launchedRanks = ranks;
        return &stub;
      },
      QStringLiteral("/tmp/mpi_app"), 8);
  launchWithFpe.execute();
  QCOMPARE(launchedBin, QStringLiteral("/tmp/mpi_app"));
  QCOMPARE(launchedRanks, 8);
  QCOMPARE(stub.signalDispCalls, 1);
  QCOMPARE(stub.lastSignalName, QStringLiteral("SIGFPE"));
  QCOMPARE(stub.lastSignalFlags, SignalDispositionFlags(SignalDispositionFlag::StopAndPrint));

  ds.trapFpe = false;
  cfg.saveDebuggerSettings(ds);
  launchWithFpe.execute();
  QCOMPARE(stub.signalDispCalls, 1);  // Unchanged when trapFpe is disabled.

  // 3. Continue, Step (over & into), Pause, Terminate, and ToggleBreakpoint commands.
  ContinueCommand(&stub, -1).execute();
  QCOMPARE(stub.continueCalls, 1);
  QCOMPARE(stub.lastContinueThread, -1);

  StepCommand(&stub, 2, false).execute();
  QCOMPARE(stub.stepOverCalls, 1);
  QCOMPARE(stub.lastStepOverThread, 2);

  StepCommand(&stub, 3, true).execute();
  QCOMPARE(stub.stepIntoCalls, 1);
  QCOMPARE(stub.lastStepIntoThread, 3);

  PauseCommand(&stub, 0).execute();
  QCOMPARE(stub.pauseCalls, 1);
  QCOMPARE(stub.lastPauseThread, 0);

  int termCount = 0;
  TerminateCommand([&]() { ++termCount; }).execute();
  QCOMPARE(termCount, 1);

  DapCoordinator dap;
  ToggleBreakpointCommand(&dap, QStringLiteral("/tmp/demo.cpp"), 42).execute();
  ToggleBreakpointCommand(&dap, QStringLiteral("/tmp/demo.cpp"), 42).execute();
}

void TestTier1LeafModules::testHpcBackendAndMockHpcBackendContract() {
  using gridlock::core::HpcBackend;
  using gridlock::core::HpcResult;
  using gridlock::core::MockHpcBackend;

  qRegisterMetaType<HpcResult>("HpcResult");

  MockHpcBackend mock;
  HpcBackend* backend = &mock;

  QSignalSpy pkgSpy(backend, &HpcBackend::packagesReady);
  QSignalSpy submitSpy(backend, &HpcBackend::slurmJobSubmitted);
  QSignalSpy cmdSpy(backend, &HpcBackend::commandFinished);

  // 1. Default package catalog via polymorphic HpcBackend interface.
  backend->fetchPackages();
  QTRY_COMPARE_WITH_TIMEOUT(pkgSpy.count(), 1, 2000);
  const HpcResult defaultPkg = pkgSpy.takeFirst().at(0).value<HpcResult>();
  QVERIFY(defaultPkg.success);
  QVERIFY(defaultPkg.output.contains(QStringLiteral("openmpi@")));

  // 2. Custom package override.
  mock.setFakePackages({QStringLiteral("mpich@4.2.0%gcc@14"), QStringLiteral("caliper@2.11.0")});
  backend->fetchPackages();
  QTRY_COMPARE_WITH_TIMEOUT(pkgSpy.count(), 1, 2000);
  const HpcResult customPkg = pkgSpy.takeFirst().at(0).value<HpcResult>();
  QVERIFY(customPkg.success);
  QVERIFY(customPkg.output.contains(QStringLiteral("caliper@2.11.0")));
  QVERIFY(!customPkg.output.contains(QStringLiteral("openmpi@")));

  // 3. Submit parses `#SBATCH --job-name` and falls back to `gridlock_job`.
  backend->submitSlurmJob(QStringLiteral("#!/bin/bash\n#SBATCH --job-name=fluid_sim\nsrun ./sim\n"));
  QTRY_COMPARE_WITH_TIMEOUT(submitSpy.count(), 1, 2000);
  const HpcResult namedJob = submitSpy.takeFirst().at(0).value<HpcResult>();
  QVERIFY(namedJob.success);
  QVERIFY(namedJob.output.contains(QStringLiteral("fluid_sim")));

  // 4. One-shot fault injection fails once then automatically resets.
  mock.setNextSubmitFails(true);
  backend->submitSlurmJob(QStringLiteral("#!/bin/bash\nsrun ./sim\n"));
  QTRY_COMPARE_WITH_TIMEOUT(submitSpy.count(), 1, 2000);
  const HpcResult failedJob = submitSpy.takeFirst().at(0).value<HpcResult>();
  QVERIFY(!failedJob.success);
  QVERIFY(failedJob.errorOutput.contains(QStringLiteral("Unable to connect")));

  backend->submitSlurmJob(QStringLiteral("#!/bin/bash\nsrun ./sim\n"));
  QTRY_COMPARE_WITH_TIMEOUT(submitSpy.count(), 1, 2000);
  const HpcResult recoveredJob = submitSpy.takeFirst().at(0).value<HpcResult>();
  QVERIFY(recoveredJob.success);
  QVERIFY(recoveredJob.output.contains(QStringLiteral("gridlock_job")));

  // 5. Cancel idempotency emits `commandFinished("scancel", ...)`.
  backend->cancelSlurmJob(10001);
  backend->cancelSlurmJob(10001);
  QTRY_COMPARE_WITH_TIMEOUT(cmdSpy.count(), 2, 2000);
  QCOMPARE(cmdSpy.at(0).at(0).toString(), QStringLiteral("scancel"));
  const HpcResult cancelRes = cmdSpy.at(0).at(1).value<HpcResult>();
  QVERIFY(cancelRes.success);
  QVERIFY(cancelRes.output.contains(QStringLiteral("10001")));
}

QTEST_GUILESS_MAIN(TestTier1LeafModules)
#include "test_tier1_leaf_modules.moc"
