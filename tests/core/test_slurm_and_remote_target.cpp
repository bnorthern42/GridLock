/**
 * @file test_slurm_and_remote_target.cpp
 * @brief Hardening tests for LocalSlurmBackend, SlurmScriptBuilder, and RemoteTargetConfig (Row #37):
 *        malformed squeue/scontrol output parsing, SSH tunnel failure/cleanup paths,
 *        and RemoteTargetConfig invalid port/host/empty-field/TOML edge cases.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaType>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <chrono>

#include "core/hpc/system/LocalSlurmBackend.hpp"
#include "core/hpc/system/RemoteTargetConfig.hpp"
#include "core/hpc/system/SlurmScriptBuilder.hpp"
#include "core/managers/ConfigManager.hpp"

namespace {

bool writeExecFile(const QString& path, const QByteArray& content) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
  if (f.write(content) != content.size()) return false;
  f.close();
  return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                                         QFileDevice::ReadGroup | QFileDevice::ExeGroup);
}

bool writeTextFile(const QString& path, const QByteArray& content) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
  const bool ok = (f.write(content) == content.size());
  f.close();
  return ok;
}

}  // namespace

class TestSlurmAndRemoteTarget : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::s_configDirOverride().clear();
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_cfgDir.path());
    qRegisterMetaType<gridlock::core::HpcResult>("gridlock::core::HpcResult");
    qRegisterMetaType<QList<gridlock::RemoteTargetSpec>>("QList<gridlock::RemoteTargetSpec>");
  }

  void testRemoteTargetConfigInvalidPortsHostsEmptyFieldsAndToml() {
    using gridlock::RemoteTargetConfig;
    using gridlock::RemoteTargetDialogState;

    // 1. Invalid endpoint strings must all expand to empty.
    for (const QString& badSpec : {
             QString(),
             QStringLiteral("   "),
             QStringLiteral("localhost"),
             QStringLiteral("localhost:"),
             QStringLiteral(":0"),
             QStringLiteral("localhost:65536"),
             QStringLiteral("localhost:-5"),
             QStringLiteral("localhost:1237..1234"),
             QStringLiteral("localhost:1237-1234"),
             QStringLiteral("localhost:1000..2500"),
             QStringLiteral("bad host:1234"),
             QStringLiteral("localhost:abc"),
             QStringLiteral("localhost:1234..1235..1236"),
             QStringLiteral("localhost:1234,"),
             QStringLiteral(",localhost:1234"),
         }) {
      QVERIFY2(RemoteTargetConfig::expandRemoteEndpoints(badSpec).isEmpty(), qPrintable(badSpec));
    }

    // 2. Valid edge cases: empty host defaults to localhost, empty gdbBinary defaults to "gdb",
    //    hyphen ranges and mixed comma lists assign sequential MPI ranks.
    const auto implicitHost = RemoteTargetConfig::expandRemoteEndpoints(QStringLiteral(":2345"), QString(), QString());
    QCOMPARE(implicitHost.size(), 1);
    QCOMPARE(implicitHost[0].endpoint, QStringLiteral("localhost:2345"));
    QCOMPARE(implicitHost[0].gdbBinary, QStringLiteral("gdb"));
    QCOMPARE(implicitHost[0].mpiRank, 0);

    const auto mixed = RemoteTargetConfig::expandRemoteEndpoints(
        QStringLiteral("node01:2345-2346, node02:3000..3001"),
        QStringLiteral("/tmp/app"), QStringLiteral("gdb-multiarch"), true,
        {{QStringLiteral("/remote/src"), QStringLiteral("/local/src")}});
    QCOMPARE(mixed.size(), 4);
    QCOMPARE(mixed[0].endpoint, QStringLiteral("node01:2345"));
    QCOMPARE(mixed[1].endpoint, QStringLiteral("node01:2346"));
    QCOMPARE(mixed[2].endpoint, QStringLiteral("node02:3000"));
    QCOMPARE(mixed[3].endpoint, QStringLiteral("node02:3001"));
    QCOMPARE(mixed[3].mpiRank, 3);
    QVERIFY(mixed[3].extendedRemote);
    QCOMPARE(mixed[3].pathSubstitutions.size(), 1);

    // 3. loadRemoteTomlPreset / saveRemoteTomlPreset error handling and escaping round-trip.
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    QString err;
    RemoteTargetDialogState loaded;

    QVERIFY(!RemoteTargetConfig::loadRemoteTomlPreset(tmpDir.filePath(QStringLiteral("missing.toml")), &loaded, &err));
    QVERIFY(!err.isEmpty());

    const QList<QByteArray> badTomls = {
        "[target\nbroken =",
        "version = 2\n[target]\nendpoints = \"localhost:1234\"\n",
        "version = 1\n[other]\nkey = 1\n",
        "version = 1\n[target]\nname = \"NoEndpoints\"\n",
        "version = 1\n[target]\nendpoints = []\n",
        "version = 1\n[target]\nendpoints = \"localhost:1234\"\nprotocol_mode = \"ssh\"\n",
        "version = 1\n[target]\nendpoints = \"localhost:99999\"\n",
        "version = 1\n[target]\nendpoints = \"localhost:1234\"\n[paths]\nsubstitute = [{ from = \"\", to = \"/b\" }]\n",
    };
    for (int i = 0; i < badTomls.size(); ++i) {
      const QString p = tmpDir.filePath(QStringLiteral("bad_%1.toml").arg(i));
      QVERIFY(writeTextFile(p, badTomls[i]));
      err.clear();
      QVERIFY2(!RemoteTargetConfig::loadRemoteTomlPreset(p, &loaded, &err),
               qPrintable(QStringLiteral("Expected failure for badTomls[%1]").arg(i)));
      QVERIFY(!err.isEmpty());
    }

    RemoteTargetDialogState badSave;
    badSave.endpoints = QStringLiteral("localhost:99999");
    err.clear();
    QVERIFY(!RemoteTargetConfig::saveRemoteTomlPreset(tmpDir.filePath(QStringLiteral("reject.toml")), badSave, &err));
    QVERIFY(!err.isEmpty());

    RemoteTargetDialogState goodSave;
    goodSave.targetName = QStringLiteral("Cluster \"Alpha\" \\ Main");
    goodSave.endpoints = QStringLiteral("compute01:2345..2346");
    goodSave.localSymbolBinary = QStringLiteral("/opt/build/solver");
    goodSave.gdbBinary = QString();
    goodSave.extendedRemote = true;
    goodSave.autoConnect = true;
    goodSave.pathSubstitutions = {{QStringLiteral("/cluster/src"), QStringLiteral("/home/dev/src")}};
    const QString roundTripPath = tmpDir.filePath(QStringLiteral("valid_remote.toml"));
    QVERIFY2(RemoteTargetConfig::saveRemoteTomlPreset(roundTripPath, goodSave, &err), qPrintable(err));
    QVERIFY2(RemoteTargetConfig::loadRemoteTomlPreset(roundTripPath, &loaded, &err), qPrintable(err));
    QCOMPARE(loaded.targetName, goodSave.targetName);
    QCOMPARE(loaded.endpoints, goodSave.endpoints);
    QCOMPARE(loaded.gdbBinary, QStringLiteral("gdb"));
    QVERIFY(loaded.extendedRemote && loaded.autoConnect);
    QCOMPARE(loaded.pathSubstitutions.size(), 1);
  }

  void testLocalSlurmMalformedSqueueAndScontrolFallbacks() {
    using gridlock::core::ConfigManager;
    using gridlock::core::LocalSlurmBackend;

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString binDir = tmpDir.filePath(QStringLiteral("bin"));
    const QString workDir = tmpDir.filePath(QStringLiteral("work"));
    QVERIFY(QDir().mkpath(binDir) && QDir().mkpath(workDir));

    const QString targetBin = QDir(workDir).filePath(QStringLiteral("app"));
    QVERIFY(writeExecFile(targetBin, "#!/bin/sh\nexit 0\n"));

    const QString sbatch = QDir(binDir).filePath(QStringLiteral("sbatch"));
    const QString squeue = QDir(binDir).filePath(QStringLiteral("squeue"));
    const QString scontrol = QDir(binDir).filePath(QStringLiteral("scontrol"));
    const QString scancel = QDir(binDir).filePath(QStringLiteral("scancel"));
    const QString modeFile = QDir(binDir).filePath(QStringLiteral("mode"));
    const QString pollFile = QDir(binDir).filePath(QStringLiteral("poll"));

    QVERIFY(writeExecFile(sbatch, "#!/bin/sh\necho '77100;hpc'\n"));
    QVERIFY(writeExecFile(scancel, "#!/bin/sh\nexit 0\n"));
    QVERIFY(writeExecFile(
        squeue,
        QStringLiteral(
            "#!/bin/sh\n"
            "mode=$(cat \"%1\" 2>/dev/null)\n"
            "for arg in \"$@\"; do\n"
            "  if [ \"$arg\" = \"%N\" ]; then\n"
            "    if [ \"$mode\" = \"bad_nodelist_fallback\" ]; then echo \"RUNNING bad whitespace\"; exit 0; fi\n"
            "    if [ \"$mode\" = \"unsafe_nodelist\" ]; then echo \"-oProxyCommand=id\"; exit 0; fi\n"
            "    echo \"compute[01-02]\"; exit 0\n"
            "  fi\n"
            "done\n"
            "if [ \"$mode\" = \"squeue_exit_err\" ]; then echo 'slurm_load_jobs error' >&2; exit 2; fi\n"
            "if [ \"$mode\" = \"squeue_empty\" ]; then exit 0; fi\n"
            "if [ \"$mode\" = \"garbage_then_cancelled\" ]; then\n"
            "  c=0; [ -f \"%2\" ] && c=$(cat \"%2\"); c=$((c + 1)); echo \"$c\" > \"%2\"\n"
            "  if [ \"$c\" -eq 1 ]; then echo '???CORRUPT_STATE!!!'; else echo 'CANCELLED+'; fi\n"
            "  exit 0\n"
            "fi\n"
            "echo 'RUNNING'\n")
            .arg(modeFile, pollFile)
            .toUtf8()));

    QVERIFY(writeExecFile(
        scontrol,
        QStringLiteral(
            "#!/bin/sh\n"
            "mode=$(cat \"%1\" 2>/dev/null)\n"
            "if [ \"$1\" = \"show\" ] && [ \"$2\" = \"job\" ]; then\n"
            "  echo 'JobId=77100 JobState=RUNNING NodeList=compute[01-02]'\n"
            "  exit 0\n"
            "fi\n"
            "if [ \"$1\" = \"show\" ] && [ \"$2\" = \"hostnames\" ]; then\n"
            "  if [ \"$mode\" = \"empty_hostnames\" ]; then exit 0; fi\n"
            "  printf 'compute01\\ncompute02\\n'\n"
            "  exit 0\n"
            "fi\n"
            "exit 1\n")
            .arg(modeFile)
            .toUtf8()));

    auto& cfg = ConfigManager::instance();
    cfg.saveSshSettings(gridlock::core::SshSettings{});
    auto sl = cfg.slurmSettings();
    sl.sbatchPath = sbatch;
    sl.squeuePath = squeue;
    sl.scontrolPath = scontrol;
    cfg.saveSlurmSettings(sl);

    const QString script = QStringLiteral("#!/bin/bash\n#SBATCH --nodes=2\n#SBATCH --ntasks-per-node=1\nsrun \"{FILE}\"\n");
    LocalSlurmBackend backend;
    backend.setPollInterval(std::chrono::milliseconds(15));

    // 1. Non-zero squeue exit emits jobFailed with stderr diagnostic.
    QVERIFY(writeTextFile(modeFile, "squeue_exit_err"));
    QSignalSpy failSpy(&backend, &LocalSlurmBackend::jobFailed);
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 3000);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("slurm_load_jobs error")));

    // 2. Empty squeue output across 3 polls emits disappeared-from-squeue failure.
    QVERIFY(writeTextFile(modeFile, "squeue_empty"));
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 3000);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("disappeared from squeue")));

    // 3. Garbage squeue token followed by CANCELLED+ transitions cleanly to jobFailed without crashing.
    QFile::remove(pollFile);
    QVERIFY(writeTextFile(modeFile, "garbage_then_cancelled"));
    QSignalSpy stateSpy(&backend, &LocalSlurmBackend::jobStateChanged);
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 3000);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("CANCELLED")));

    // 4. Malformed squeue %N output ("RUNNING bad whitespace") falls back to `scontrol show job` NodeList.
    QVERIFY(writeTextFile(modeFile, "bad_nodelist_fallback"));
    QSignalSpy readySpy(&backend, &LocalSlurmBackend::attachTargetsReady);
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 3000);
    QCOMPARE(backend.resolvedComputeEndpoints().size(), 2);
    backend.cancelActiveJob();

    // 5. Unsafe nodelist token from squeue is rejected before invoking scontrol.
    QVERIFY(writeTextFile(modeFile, "unsafe_nodelist"));
    failSpy.clear();
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 3000);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("Rejected unsafe Slurm nodelist")));

    // 6. Empty scontrol show hostnames output fails cleanly.
    QVERIFY(writeTextFile(modeFile, "empty_hostnames"));
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 3000);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("zero compute nodes")));
  }

  void testLocalSlurmSshTunnelFailuresAndLifecycleCleanup() {
    using gridlock::core::ConfigManager;
    using gridlock::core::LocalSlurmBackend;

    QTemporaryDir tmpDir;
    QTemporaryDir emptyPathDir;
    QVERIFY(tmpDir.isValid() && emptyPathDir.isValid());
    const QString binDir = tmpDir.filePath(QStringLiteral("bin"));
    const QString workDir = tmpDir.filePath(QStringLiteral("work"));
    QVERIFY(QDir().mkpath(binDir) && QDir().mkpath(workDir));

    const QString targetBin = QDir(workDir).filePath(QStringLiteral("app"));
    QVERIFY(writeExecFile(targetBin, "#!/bin/sh\nexit 0\n"));
    const QString sbatch = QDir(binDir).filePath(QStringLiteral("sbatch"));
    const QString squeue = QDir(binDir).filePath(QStringLiteral("squeue"));
    const QString scontrol = QDir(binDir).filePath(QStringLiteral("scontrol"));
    const QString scancel = QDir(binDir).filePath(QStringLiteral("scancel"));
    QVERIFY(writeExecFile(sbatch, "#!/bin/sh\necho '88200'\n"));
    QVERIFY(writeExecFile(squeue,
                          "#!/bin/sh\n"
                          "for arg in \"$@\"; do [ \"$arg\" = \"%N\" ] && { echo 'node01'; exit 0; }; done\n"
                          "echo 'RUNNING'\n"));
    QVERIFY(writeExecFile(scontrol, "#!/bin/sh\necho 'node01'\n"));
    QVERIFY(writeExecFile(scancel, "#!/bin/sh\nexit 0\n"));

    auto& cfg = ConfigManager::instance();
    const auto savedSsh = cfg.sshSettings();
    const QByteArray savedPath = qgetenv("PATH");
    const bool hadPath = qEnvironmentVariableIsSet("PATH");
    const auto restoreEnv = qScopeGuard([&]() {
      cfg.saveSshSettings(savedSsh);
      if (hadPath) qputenv("PATH", savedPath);
      else qunsetenv("PATH");
    });

    auto sl = cfg.slurmSettings();
    sl.sbatchPath = sbatch;
    sl.squeuePath = squeue;
    sl.scontrolPath = scontrol;
    cfg.saveSlurmSettings(sl);

    const QString script = QStringLiteral("#!/bin/bash\n#SBATCH --nodes=1\n#SBATCH --ntasks-per-node=2\nsrun \"{FILE}\"\n");
    LocalSlurmBackend backend;
    backend.setPollInterval(std::chrono::milliseconds(15));
    QSignalSpy failSpy(&backend, &LocalSlurmBackend::jobFailed);
    QSignalSpy readySpy(&backend, &LocalSlurmBackend::attachTargetsReady);

    // 1. Missing ssh executable (stripped PATH) emits clean jobFailed.
    qputenv("PATH", emptyPathDir.path().toUtf8());
    gridlock::core::SshSettings sshCfg;
    sshCfg.host = QStringLiteral("login.cluster.edu");
    sshCfg.user = QStringLiteral("hpcuser");
    cfg.saveSshSettings(sshCfg);
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 3000);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("not found"), Qt::CaseInsensitive));

    // 2. Unsafe SSH host token and unsafe key path rejected before starting ssh.
    const QString sshShim = QDir(binDir).filePath(QStringLiteral("ssh"));
    const QString sshArgsLog = QDir(binDir).filePath(QStringLiteral("ssh_args.log"));
    QVERIFY(writeExecFile(sshShim,
                          QStringLiteral("#!/bin/sh\nprintf '%s\\n' \"$@\" > \"%1\"\nexec sleep 10\n")
                              .arg(sshArgsLog)
                              .toUtf8()));

    sshCfg.host = QStringLiteral("-oProxyCommand=id");
    cfg.saveSshSettings(sshCfg);
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 3000);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("Rejected unsafe SSH login target")));

    sshCfg.host = QStringLiteral("login.cluster.edu");
    sshCfg.keyPath = QStringLiteral("-oIdentityFile=/tmp/evil");
    cfg.saveSshSettings(sshCfg);
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 3000);
    QVERIFY(failSpy.takeFirst().at(1).toString().contains(QStringLiteral("Rejected unsafe SSH identity file path")));

    // 3. Valid SSH tunnel launches with ephemeral local forwards and cleans up on cancelActiveJob().
    sshCfg.keyPath.clear();
    cfg.saveSshSettings(sshCfg);
    backend.submitDebugJob(script, targetBin, QString(), workDir);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 3000);
    const auto specs = readySpy.takeFirst().at(1).value<QList<gridlock::RemoteTargetSpec>>();
    QCOMPARE(specs.size(), 2);
    QVERIFY(specs[0].endpoint.startsWith(QStringLiteral("127.0.0.1:")));
    QVERIFY(specs[1].endpoint.startsWith(QStringLiteral("127.0.0.1:")));
    QVERIFY(specs[0].endpoint != specs[1].endpoint);

    backend.cancelActiveJob();
    QVERIFY(!backend.isJobActive());
  }

 private:
  QTemporaryDir m_cfgDir;
};

QTEST_MAIN(TestSlurmAndRemoteTarget)
#include "test_slurm_and_remote_target.moc"
