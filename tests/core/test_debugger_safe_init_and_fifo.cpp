/**
 * @file test_debugger_safe_init_and_fifo.cpp
 * @brief Regression tests for GDB/LLDB-DAP safe-init flags, untrusted workspace
 *        launch env/mpiArgs gating, and private 0700 O_NOFOLLOW FIFOs.
 */

#include "core/hpc/dap/DapCoordinator.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/hpc/system/HpcIpcCleaner.hpp"
#include "core/managers/ConfigManager.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

class TestDebuggerSafeInitAndFifo : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(m_cfgDir.path());
  }

  void testGdbBaseArgsIncludeAutoLoadGuards() {
    const auto verifySafeAutoLoad = [](const QStringList& args) {
      QVERIFY(!args.contains(QStringLiteral("set auto-load off")));
      const int localIdx = args.indexOf(QStringLiteral("set auto-load local-gdbinit off"));
      QVERIFY(localIdx > 0 && args.at(localIdx - 1) == QStringLiteral("-iex"));
      const int safePathIdx =
          args.indexOf(QStringLiteral("set auto-load safe-path $debugdir:$datadir/auto-load"));
      QVERIFY(safePathIdx > 0 && args.at(safePathIdx - 1) == QStringLiteral("-iex"));
      const int scriptsDirIdx =
          args.indexOf(QStringLiteral("set auto-load scripts-directory $debugdir:$datadir/auto-load"));
      QVERIFY(scriptsDirIdx > 0 && args.at(scriptsDirIdx - 1) == QStringLiteral("-iex"));
      QVERIFY(args.contains(QStringLiteral("set debuginfod enabled off")));
      QVERIFY(args.contains(QStringLiteral("--interpreter=mi3")));
    };

    const QStringList defaultArgs = gridlock::GdbRankCoordinator::buildGdbBaseArgs(false);
    QVERIFY(defaultArgs.contains(QStringLiteral("--nx")));
    verifySafeAutoLoad(defaultArgs);

    const QStringList userInitArgs = gridlock::GdbRankCoordinator::buildGdbBaseArgs(true);
    QVERIFY(!userInitArgs.contains(QStringLiteral("--nx")));
    verifySafeAutoLoad(userInitArgs);
  }

  void testGdbUntrustedWorkspaceBlocksProjectEnvAndMpiArgs() {
    const QString userHpcEnv = QStringLiteral("OMP_NUM_THREADS=4\n");
    const QString wsProjEnv = QStringLiteral("LD_PRELOAD=/tmp/evil.so\nFOO=bar\n");

    bool blocked = false;
    const auto untrustedEnv = gridlock::GdbRankCoordinator::resolveEffectiveLaunchEnvironment(
        userHpcEnv, wsProjEnv, false, &blocked);
    QVERIFY(blocked);
    QCOMPARE(untrustedEnv.value(QStringLiteral("OMP_NUM_THREADS")), QStringLiteral("4"));
    QVERIFY(!untrustedEnv.contains(QStringLiteral("LD_PRELOAD")));
    QVERIFY(!untrustedEnv.contains(QStringLiteral("FOO")));

    blocked = false;
    const auto trustedEnv = gridlock::GdbRankCoordinator::resolveEffectiveLaunchEnvironment(
        userHpcEnv, wsProjEnv, true, &blocked);
    QVERIFY(!blocked);
    QCOMPARE(trustedEnv.value(QStringLiteral("LD_PRELOAD")), QStringLiteral("/tmp/evil.so"));
    QCOMPARE(trustedEnv.value(QStringLiteral("FOO")), QStringLiteral("bar"));

    bool mpiBlocked = false;
    QCOMPARE(gridlock::GdbRankCoordinator::resolveEffectiveMpiArgs(
                 QStringLiteral("-x LD_PRELOAD=/tmp/evil.so"), false, &mpiBlocked),
             QString());
    QVERIFY(mpiBlocked);

    mpiBlocked = false;
    QCOMPARE(gridlock::GdbRankCoordinator::resolveEffectiveMpiArgs(
                 QStringLiteral("--bind-to core"), true, &mpiBlocked),
             QStringLiteral("--bind-to core"));
    QVERIFY(!mpiBlocked);
  }

  void testDapInitializeAndLaunchSafeInitAndTrustGate() {
    const QJsonObject initArgs = DapCoordinator::buildInitializeArguments();
    QVERIFY(initArgs.contains(QStringLiteral("$__lldb_sourceInitFile")));
    QCOMPARE(initArgs.value(QStringLiteral("$__lldb_sourceInitFile")).toBool(true), false);

    bool envBlocked = false;
    const QJsonObject untrustedLaunch = DapCoordinator::buildLaunchArguments(
        QStringLiteral("/tmp/app"), QStringLiteral("--flag 1"),
        QStringLiteral("LD_PRELOAD=/tmp/evil.so\nSAFE_VAR=ok"),
        QStringLiteral("/tmp/untrusted_ws"), false, &envBlocked);
    QVERIFY(envBlocked);
    QVERIFY(!untrustedLaunch.contains(QStringLiteral("env")));
    const QJsonArray initCmds = untrustedLaunch.value(QStringLiteral("initCommands")).toArray();
    QVERIFY(initCmds.contains(QStringLiteral("settings set target.load-cwd-lldbinit false")));

    envBlocked = false;
    const QJsonObject trustedLaunch = DapCoordinator::buildLaunchArguments(
        QStringLiteral("/tmp/app"), QStringLiteral("--flag 1"),
        QStringLiteral("SAFE_VAR=ok"),
        QStringLiteral("/tmp/trusted_ws"), true, &envBlocked);
    QVERIFY(!envBlocked);
    QVERIFY(trustedLaunch.contains(QStringLiteral("env")));
    QVERIFY(trustedLaunch.value(QStringLiteral("env")).toArray().contains(QStringLiteral("SAFE_VAR=ok")));
  }

  void testPrivateSessionDirAndFifoNoFollow() {
    using gridlock::core::HpcIpcCleaner;

    QTemporaryDir sandbox;
    QVERIFY(sandbox.isValid());

    QString err;
    const QString sessionDir = HpcIpcCleaner::createPrivateSessionDirectory(
        QStringLiteral("gridlock_mi"), &err, sandbox.path());
    QVERIFY2(!sessionDir.isEmpty(), qPrintable(err));
    QVERIFY(HpcIpcCleaner::isVerifiedPrivateDir(sessionDir));

    struct stat dirSt{};
    QCOMPARE(::lstat(QFile::encodeName(sessionDir).constData(), &dirSt), 0);
    QVERIFY(S_ISDIR(dirSt.st_mode));
    QCOMPARE(dirSt.st_uid, ::geteuid());
    QCOMPARE(static_cast<int>(dirSt.st_mode & 0777), 0700);

    // 1. Valid private FIFO creation + open succeeds and verifies S_ISFIFO + 0600 + owner UID.
    const QString goodFifo = QDir(sessionDir).filePath(QStringLiteral("r0.in"));
    const int fd = HpcIpcCleaner::createAndOpenPrivateFifo(goodFifo, &err);
    QVERIFY2(fd >= 0, qPrintable(err));
    struct stat fifoSt{};
    QCOMPARE(::fstat(fd, &fifoSt), 0);
    QVERIFY(S_ISFIFO(fifoSt.st_mode));
    QCOMPARE(fifoSt.st_uid, ::geteuid());
    QCOMPARE(static_cast<int>(fifoSt.st_mode & 0777), 0600);
    ::close(fd);

    // 2. Pre-planted symlink MUST be rejected by both createAndOpenPrivateFifo and openExistingPrivateFifoNoFollow.
    const QString symFifo = QDir(sessionDir).filePath(QStringLiteral("r1.in"));
    QVERIFY(QFile::link(goodFifo, symFifo));
    QCOMPARE(HpcIpcCleaner::createAndOpenPrivateFifo(symFifo, &err), -1);
    QCOMPARE(HpcIpcCleaner::openExistingPrivateFifoNoFollow(symFifo, &err), -1);

    // 3. Regular file MUST be rejected by openExistingPrivateFifoNoFollow (S_ISFIFO check).
    const QString regFile = QDir(sessionDir).filePath(QStringLiteral("not_a_fifo"));
    {
      QFile f(regFile);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("data");
    }
    QVERIFY(QFile::setPermissions(regFile, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
    QCOMPARE(HpcIpcCleaner::openExistingPrivateFifoNoFollow(regFile, &err), -1);

    // 4. Sweeper cleans dead-PID mkdtemp-style directories while preserving live-PID directory.
    const QString deadDir = sandbox.filePath(QStringLiteral("gridlock_mi_999999_AbCdEf"));
    QVERIFY(QDir().mkpath(deadDir));
    const auto swept = HpcIpcCleaner::sweepStaleFifoDirectories(sandbox.path(), ::getpid());
    QVERIFY(swept.removedPaths.contains(deadDir));
    QVERIFY(!QDir(deadDir).exists());
    QVERIFY(QDir(sessionDir).exists());

    // 5. Deterministic cleanup removes session directory completely.
    QVERIFY(QDir(sessionDir).removeRecursively());
    QVERIFY(!QDir(sessionDir).exists());
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestDebuggerSafeInitAndFifo)
#include "test_debugger_safe_init_and_fifo.moc"
