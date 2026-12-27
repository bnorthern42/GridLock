/**
 * @file test_execution_targets.cpp
 * @brief Unit tests for IExecutionTargetProvider, ExecutionTargetRegistry, TOML round-trip
 *        and legacy migration, safe argv generation (with mocked IProcessRunner for LXD/LXC),
 *        injection rejection, and untrusted workspace gating.
 */
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

#include "core/execution/ContainerExecutionTarget.hpp"
#include "core/execution/ExecutionTargetRegistry.hpp"
#include "core/execution/ExecutionTargetSecurity.hpp"
#include "core/execution/ExecutionTargetTypes.hpp"
#include "core/execution/IExecutionTargetProvider.hpp"
#include "core/execution/LocalExecutionTarget.hpp"
#include "core/execution/LxdLxcExecutionTarget.hpp"
#include "core/execution/RemoteExecutionTarget.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/process/IProcessRunner.hpp"

namespace {

class MockProcessRunner final : public gridlock::core::process::IProcessRunner {
 public:
  bool trusted = true;
  QVector<gridlock::core::process::ProcessRequest> recordedRequests;
  std::function<gridlock::core::process::ProcessResult(
      const gridlock::core::process::ProcessRequest&)>
      handler;

  std::shared_ptr<gridlock::core::process::ProcessHandle> runAsync(
      const gridlock::core::process::ProcessRequest& request,
      std::function<void(gridlock::core::process::ProcessResult)> onDone) override {
    auto res = runBoundedSync(request);
    if (onDone) onDone(std::move(res));
    return std::make_shared<gridlock::core::process::ProcessHandle>();
  }

  gridlock::core::process::ProcessResult runBoundedSync(
      const gridlock::core::process::ProcessRequest& request) override {
    recordedRequests.append(request);
    if (request.trustPolicy == gridlock::core::process::ProcessTrustPolicy::WorkspaceTrustedRequired &&
        !trusted) {
      gridlock::core::process::ProcessResult blocked;
      blocked.trustBlocked = true;
      blocked.errorString = QStringLiteral("Workspace is untrusted.");
      return blocked;
    }
    if (handler) return handler(request);
    gridlock::core::process::ProcessResult ok;
    ok.started = true;
    ok.exitCode = 0;
    ok.exitStatus = QProcess::NormalExit;
    return ok;
  }

  bool isWorkspaceTrusted(const QString&) const override { return trusted; }
};

class CustomSlurmMockTarget final : public gridlock::core::execution::IExecutionTargetProvider {
 public:
  QString id() const override { return QStringLiteral("mock_apptainer"); }
  QString displayName() const override { return QStringLiteral("Mock Apptainer"); }
  gridlock::core::execution::TargetAvailabilityResult checkAvailability(
      const QString&, gridlock::core::process::IProcessRunner*) const override {
    return {true, false, QStringLiteral("apptainer"), QStringLiteral("mock available")};
  }
  gridlock::core::execution::ExecutionCommandSpec buildCommand(
      const gridlock::core::LaunchConfiguration& cfg,
      const QString&,
      gridlock::core::process::IProcessRunner*) const override {
    gridlock::core::execution::ExecutionCommandSpec spec;
    spec.valid = true;
    spec.program = QStringLiteral("apptainer");
    spec.args = {QStringLiteral("exec"), cfg.executionTarget.customOptions.value(QStringLiteral("sif")),
                 cfg.targetBinary};
    return spec;
  }
  gridlock::core::execution::ExecutionDebugAttachSpec debugAttachSpec(
      const gridlock::core::LaunchConfiguration&,
      const QString&,
      gridlock::core::process::IProcessRunner*) const override {
    gridlock::core::execution::ExecutionDebugAttachSpec spec;
    spec.valid = true;
    return spec;
  }
  QHash<QString, QString> serialize(
      const gridlock::core::execution::ExecutionTargetConfig& cfg) const override {
    return cfg.customOptions;
  }
  void deserialize(const QHash<QString, QString>& map,
                   gridlock::core::execution::ExecutionTargetConfig& cfg) const override {
    cfg.customOptions = map;
  }
};

}  // namespace

class TestExecutionTargets : public QObject {
  Q_OBJECT

 private slots:
  void testRegistryListsBuiltinsAndCustomProvider() {
    auto& reg = gridlock::core::execution::ExecutionTargetRegistry::instance();
    const QStringList ids = reg.providerIds();
    QVERIFY(ids.contains(QStringLiteral("local")));
    QVERIFY(ids.contains(QStringLiteral("container")));
    QVERIFY(ids.contains(QStringLiteral("lxd_lxc")));
    QVERIFY(ids.contains(QStringLiteral("remote")));

    auto custom = std::make_shared<CustomSlurmMockTarget>();
    reg.registerProvider(custom);
    QVERIFY(reg.providerById(QStringLiteral("mock_apptainer")) != nullptr);
    QVERIFY(reg.providerIds().contains(QStringLiteral("mock_apptainer")));

    reg.unregisterProvider(QStringLiteral("mock_apptainer"));
    QVERIFY(reg.providerById(QStringLiteral("mock_apptainer")) == nullptr);
  }

  void testTomlRoundTripAndLegacyMigration() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const bool hadPrev = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prev = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto restore = qScopeGuard([&]() {
      if (hadPrev) {
        qputenv("GRIDLOCK_TEST_CONFIG_DIR", prev);
      } else {
        qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      }
      gridlock::core::ConfigManager::instance().loadConfig();
    });
    gridlock::core::ConfigManager::instance().loadConfig();

    // 1. Legacy launch_config without execution_target defaults to "local".
    QVERIFY(QDir(wsDir.path()).mkpath(QStringLiteral(".gridlock")));
    {
      QFile f(QDir(wsDir.path()).filePath(QStringLiteral(".gridlock/settings.toml")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("[[launch_config]]\nid = \"legacy\"\nname = \"Legacy App\"\ntargetBinary = \"./app\"\n");
    }
    const auto migrated = gridlock::core::LaunchConfigManager::instance().loadForWorkspace(wsDir.path());
    QCOMPARE(migrated.size(), 1);
    QCOMPARE(migrated.first().executionTarget.targetId, QStringLiteral("local"));

    // 2. Round-trip Local, Container, LXD/LXC, and Remote configs.
    gridlock::core::LaunchConfiguration localCfg;
    localCfg.id = QStringLiteral("local_cfg");
    localCfg.name = QStringLiteral("Local");
    localCfg.targetBinary = QStringLiteral("./solver");
    localCfg.executionTarget.targetId = QStringLiteral("local");

    gridlock::core::LaunchConfiguration contCfg;
    contCfg.id = QStringLiteral("cont_cfg");
    contCfg.name = QStringLiteral("Docker Dev");
    contCfg.targetBinary = QStringLiteral("/workspace/build/solver");
    contCfg.executionTarget.targetId = QStringLiteral("container");
    contCfg.executionTarget.container.runtime = QStringLiteral("podman");
    contCfg.executionTarget.container.sourceMode = QStringLiteral("dockerfile");
    contCfg.executionTarget.container.image = QStringLiteral("gridlock-dev:latest");
    contCfg.executionTarget.container.dockerfilePath = QStringLiteral("docker/Dockerfile.dev");
    contCfg.executionTarget.container.buildContext = QStringLiteral(".");
    contCfg.executionTarget.container.buildTarget = QStringLiteral("debug");
    contCfg.executionTarget.container.bindMounts = {
        {wsDir.path(), QStringLiteral("/workspace"), false},
        {QStringLiteral("/opt/data"), QStringLiteral("/data"), true},
    };
    contCfg.executionTarget.container.portMappings = {QStringLiteral("2345:2345"),
                                                      QStringLiteral("8080:8080")};
    contCfg.executionTarget.container.containerWorkDir = QStringLiteral("/workspace/build");
    contCfg.executionTarget.container.userSpec = QStringLiteral("1000:1000");
    contCfg.executionTarget.container.extraFlags = QStringLiteral("--shm-size=2g --network=host");
    contCfg.executionTarget.container.runBuildInsideContainer = true;
    contCfg.executionTarget.container.debugServer = QStringLiteral("lldb-server");
    contCfg.executionTarget.container.debugPort = 2456;

    gridlock::core::LaunchConfiguration lxdCfg;
    lxdCfg.id = QStringLiteral("lxd_cfg");
    lxdCfg.name = QStringLiteral("LXD Node");
    lxdCfg.targetBinary = QStringLiteral("./build/app");
    lxdCfg.executionTarget.targetId = QStringLiteral("lxd_lxc");
    lxdCfg.executionTarget.lxdLxc.mode = QStringLiteral("lxd");
    lxdCfg.executionTarget.lxdLxc.instanceName = QStringLiteral("hpc-node-01");
    lxdCfg.executionTarget.lxdLxc.remoteName = QStringLiteral("cluster");
    lxdCfg.executionTarget.lxdLxc.projectName = QStringLiteral("cfd");
    lxdCfg.executionTarget.lxdLxc.containerWorkDir = QStringLiteral("/opt/cfd");
    lxdCfg.executionTarget.lxdLxc.remoteBinaryPath = QStringLiteral("/opt/cfd/app");
    lxdCfg.executionTarget.lxdLxc.pushBinaryBeforeLaunch = true;
    lxdCfg.executionTarget.lxdLxc.userSpec = QStringLiteral("1000");
    lxdCfg.executionTarget.lxdLxc.extraFlags = QStringLiteral("--mode=non-interactive");
    lxdCfg.executionTarget.lxdLxc.debugMode = QStringLiteral("gdbserver");
    lxdCfg.executionTarget.lxdLxc.debugPort = 2399;

    gridlock::core::LaunchConfiguration remCfg;
    remCfg.id = QStringLiteral("rem_cfg");
    remCfg.name = QStringLiteral("Cluster SSH");
    remCfg.targetBinary = QStringLiteral("./build/app");
    remCfg.executionTarget.targetId = QStringLiteral("remote");
    remCfg.executionTarget.remote.host = QStringLiteral("node01.cluster.local");
    remCfg.executionTarget.remote.sshPort = 2222;
    remCfg.executionTarget.remote.user = QStringLiteral("hpcuser");
    remCfg.executionTarget.remote.remoteWorkDir = QStringLiteral("/scratch/hpcuser/run");
    remCfg.executionTarget.remote.authMethod = QStringLiteral("identity_file");
    remCfg.executionTarget.remote.identityFile = QStringLiteral("/home/hpcuser/.ssh/id_ed25519");
    remCfg.executionTarget.remote.remoteBinaryPath = QStringLiteral("/scratch/hpcuser/run/app");
    remCfg.executionTarget.remote.deployMethod = QStringLiteral("rsync");
    remCfg.executionTarget.remote.debugMode = QStringLiteral("gdbserver");
    remCfg.executionTarget.remote.debugPort = 2388;

    QVERIFY(gridlock::core::LaunchConfigManager::instance().saveForWorkspace(
        wsDir.path(), {localCfg, contCfg, lxdCfg, remCfg}, contCfg.id));

    const auto loaded = gridlock::core::LaunchConfigManager::instance().loadForWorkspace(wsDir.path());
    QCOMPARE(loaded.size(), 4);

    QCOMPARE(loaded[0].executionTarget.targetId, QStringLiteral("local"));

    QCOMPARE(loaded[1].executionTarget.targetId, QStringLiteral("container"));
    QCOMPARE(loaded[1].executionTarget.container.runtime, QStringLiteral("podman"));
    QCOMPARE(loaded[1].executionTarget.container.sourceMode, QStringLiteral("dockerfile"));
    QCOMPARE(loaded[1].executionTarget.container.image, QStringLiteral("gridlock-dev:latest"));
    QCOMPARE(loaded[1].executionTarget.container.dockerfilePath, QStringLiteral("docker/Dockerfile.dev"));
    QCOMPARE(loaded[1].executionTarget.container.buildTarget, QStringLiteral("debug"));
    QCOMPARE(loaded[1].executionTarget.container.bindMounts.size(), 2);
    QCOMPARE(loaded[1].executionTarget.container.bindMounts[1].readOnly, true);
    QCOMPARE(loaded[1].executionTarget.container.portMappings,
             QStringList({QStringLiteral("2345:2345"), QStringLiteral("8080:8080")}));
    QCOMPARE(loaded[1].executionTarget.container.extraFlags, QStringLiteral("--shm-size=2g --network=host"));
    QCOMPARE(loaded[1].executionTarget.container.runBuildInsideContainer, true);
    QCOMPARE(loaded[1].executionTarget.container.debugServer, QStringLiteral("lldb-server"));
    QCOMPARE(loaded[1].executionTarget.container.debugPort, 2456);

    QCOMPARE(loaded[2].executionTarget.targetId, QStringLiteral("lxd_lxc"));
    QCOMPARE(loaded[2].executionTarget.lxdLxc.mode, QStringLiteral("lxd"));
    QCOMPARE(loaded[2].executionTarget.lxdLxc.instanceName, QStringLiteral("hpc-node-01"));
    QCOMPARE(loaded[2].executionTarget.lxdLxc.remoteName, QStringLiteral("cluster"));
    QCOMPARE(loaded[2].executionTarget.lxdLxc.projectName, QStringLiteral("cfd"));
    QCOMPARE(loaded[2].executionTarget.lxdLxc.pushBinaryBeforeLaunch, true);
    QCOMPARE(loaded[2].executionTarget.lxdLxc.debugPort, 2399);

    QCOMPARE(loaded[3].executionTarget.targetId, QStringLiteral("remote"));
    QCOMPARE(loaded[3].executionTarget.remote.host, QStringLiteral("node01.cluster.local"));
    QCOMPARE(loaded[3].executionTarget.remote.sshPort, 2222);
    QCOMPARE(loaded[3].executionTarget.remote.user, QStringLiteral("hpcuser"));
    QCOMPARE(loaded[3].executionTarget.remote.deployMethod, QStringLiteral("rsync"));
    QCOMPARE(loaded[3].executionTarget.remote.debugPort, 2388);
  }

  void testSafeArgvGenerationMockedLxdLxcAndInjectionRejection() {
    MockProcessRunner runner;
    runner.trusted = true;
    runner.handler = [](const gridlock::core::process::ProcessRequest& req) {
      gridlock::core::process::ProcessResult res;
      res.started = true;
      res.exitStatus = QProcess::NormalExit;
      res.exitCode = (req.program == QLatin1String("podman") ||
                      req.program == QLatin1String("lxc") ||
                      req.program == QLatin1String("lxc-attach") ||
                      req.program == QLatin1String("ssh"))
                         ? 0
                         : 1;
      return res;
    };

    auto& reg = gridlock::core::execution::ExecutionTargetRegistry::instance();
    const QString ws = QStringLiteral("/tmp/gridlock_exec_ws");

    // 1. LXD argv generation (mocked runner) + push step + gdbserver debug spec.
    auto* lxd = reg.providerById(QStringLiteral("lxd_lxc"));
    QVERIFY(lxd != nullptr);
    QVERIFY(lxd->checkAvailability(ws, &runner).available);

    gridlock::core::LaunchConfiguration lxdCfg;
    lxdCfg.targetBinary = QStringLiteral("/tmp/gridlock_exec_ws/build/sim");
    lxdCfg.programArgs = QStringLiteral("--steps 10");
    lxdCfg.environmentMap.insert(QStringLiteral("OMP_NUM_THREADS"), QStringLiteral("4"));
    lxdCfg.executionTarget.targetId = QStringLiteral("lxd_lxc");
    lxdCfg.executionTarget.lxdLxc.mode = QStringLiteral("lxd");
    lxdCfg.executionTarget.lxdLxc.instanceName = QStringLiteral("dev-c0");
    lxdCfg.executionTarget.lxdLxc.remoteName = QStringLiteral("local");
    lxdCfg.executionTarget.lxdLxc.projectName = QStringLiteral("hpc");
    lxdCfg.executionTarget.lxdLxc.containerWorkDir = QStringLiteral("/work");
    lxdCfg.executionTarget.lxdLxc.remoteBinaryPath = QStringLiteral("/work/sim");
    lxdCfg.executionTarget.lxdLxc.pushBinaryBeforeLaunch = true;
    lxdCfg.executionTarget.lxdLxc.debugMode = QStringLiteral("gdbserver");
    lxdCfg.executionTarget.lxdLxc.debugPort = 2345;

    const auto pushCmd = lxd->beforeLaunchCommand(lxdCfg, ws, &runner);
    QVERIFY(pushCmd.valid);
    QCOMPARE(pushCmd.program, QStringLiteral("lxc"));
    QVERIFY(pushCmd.args.contains(QStringLiteral("file")));
    QVERIFY(pushCmd.args.contains(QStringLiteral("push")));
    QVERIFY(pushCmd.args.contains(QStringLiteral("local:dev-c0/work/sim")));

    const auto lxdRun = lxd->buildCommand(lxdCfg, ws, &runner);
    QVERIFY(lxdRun.valid);
    QCOMPARE(lxdRun.program, QStringLiteral("lxc"));
    QVERIFY(lxdRun.args.contains(QStringLiteral("exec")));
    QVERIFY(lxdRun.args.contains(QStringLiteral("--")));
    QVERIFY(lxdRun.args.contains(QStringLiteral("/work/sim")));
    QVERIFY(lxdRun.args.contains(QStringLiteral("--steps")));

    const auto lxdDbg = lxd->debugAttachSpec(lxdCfg, ws, &runner);
    QVERIFY(lxdDbg.valid);
    QVERIFY(lxdDbg.usesRemoteDebugServer);
    QCOMPARE(lxdDbg.port, 2345);
    QCOMPARE(lxdDbg.launchServerCommand.program, QStringLiteral("lxc"));
    QVERIFY(lxdDbg.launchServerCommand.args.contains(QStringLiteral("gdbserver")));

    // LXC (lxc-attach) mode.
    lxdCfg.executionTarget.lxdLxc.mode = QStringLiteral("lxc");
    const auto lxcRun = lxd->buildCommand(lxdCfg, ws, &runner);
    QVERIFY(lxcRun.valid);
    QCOMPARE(lxcRun.program, QStringLiteral("lxc-attach"));
    QVERIFY(lxcRun.args.contains(QStringLiteral("-n")));
    QVERIFY(lxcRun.args.contains(QStringLiteral("dev-c0")));

    // 2. Reject leading '-' on LXD/LXC instance/remote/project names.
    lxdCfg.executionTarget.lxdLxc.mode = QStringLiteral("lxd");
    lxdCfg.executionTarget.lxdLxc.instanceName = QStringLiteral("--evil-flag");
    QVERIFY(!lxd->buildCommand(lxdCfg, ws, &runner).valid);
    lxdCfg.executionTarget.lxdLxc.instanceName = QStringLiteral("dev-c0");
    lxdCfg.executionTarget.lxdLxc.remoteName = QStringLiteral("-oProxyCommand=id");
    QVERIFY(!lxd->buildCommand(lxdCfg, ws, &runner).valid);

    // 3. Reject leading '-' on SSH host/user and shell metachars in container flags/paths.
    auto* remote = reg.providerById(QStringLiteral("remote"));
    QVERIFY(remote != nullptr);
    gridlock::core::LaunchConfiguration remCfg;
    remCfg.targetBinary = QStringLiteral("/work/app");
    remCfg.executionTarget.targetId = QStringLiteral("remote");
    remCfg.executionTarget.remote.host = QStringLiteral("-oProxyCommand=touch /tmp/pwn");
    remCfg.executionTarget.remote.user = QStringLiteral("alice");
    QVERIFY(!remote->buildCommand(remCfg, ws, &runner).valid);

    remCfg.executionTarget.remote.host = QStringLiteral("node01.example");
    remCfg.executionTarget.remote.user = QStringLiteral("-oProxyCommand=id");
    QVERIFY(!remote->buildCommand(remCfg, ws, &runner).valid);

    remCfg.executionTarget.remote.user = QStringLiteral("alice");
    remCfg.executionTarget.remote.remoteBinaryPath = QStringLiteral("/work/app");
    const auto sshCmd = remote->buildCommand(remCfg, ws, &runner);
    QVERIFY(sshCmd.valid);
    QCOMPARE(sshCmd.program, QStringLiteral("ssh"));
    QVERIFY(sshCmd.args.contains(QStringLiteral("--")));
    QVERIFY(sshCmd.args.contains(QStringLiteral("alice@node01.example")));

    auto* container = reg.providerById(QStringLiteral("container"));
    QVERIFY(container != nullptr);
    gridlock::core::LaunchConfiguration contCfg;
    contCfg.targetBinary = QStringLiteral("/workspace/app");
    contCfg.executionTarget.targetId = QStringLiteral("container");
    contCfg.executionTarget.container.runtime = QStringLiteral("auto");
    contCfg.executionTarget.container.image = QStringLiteral("ubuntu:24.04");
    contCfg.executionTarget.container.extraFlags = QStringLiteral("--shm-size=1g; rm -rf /");
    QVERIFY2(!container->buildCommand(contCfg, ws, &runner).valid,
             "Shell metacharacters in container extra flags must be rejected");

    contCfg.executionTarget.container.extraFlags = QStringLiteral("--shm-size=1g");
    contCfg.executionTarget.container.bindMounts = {
        {QStringLiteral("/tmp/a;id"), QStringLiteral("/workspace"), false}};
    QVERIFY2(!container->buildCommand(contCfg, ws, &runner).valid,
             "Shell metacharacters in container bind mount paths must be rejected");

    contCfg.executionTarget.container.bindMounts = {
        {ws, QStringLiteral("/workspace"), false}};
    const auto contRun = container->buildCommand(contCfg, ws, &runner);
    QVERIFY(contRun.valid);
    QCOMPARE(contRun.program, QStringLiteral("podman"));  // auto detected podman from mock handler
    QVERIFY(contRun.args.contains(QStringLiteral("run")));
    QVERIFY(!contRun.program.contains(QStringLiteral("sh")));
  }

  void testUntrustedWorkspaceBlocksExternalProbesAndLaunches() {
    MockProcessRunner untrustedRunner;
    untrustedRunner.trusted = false;
    auto& reg = gridlock::core::execution::ExecutionTargetRegistry::instance();
    const QString ws = QStringLiteral("/tmp/untrusted_exec_ws");

    for (const QString& id : {QStringLiteral("container"), QStringLiteral("lxd_lxc"),
                              QStringLiteral("remote")}) {
      auto* prov = reg.providerById(id);
      QVERIFY(prov != nullptr);
      const auto avail = prov->checkAvailability(ws, &untrustedRunner);
      QVERIFY2(!avail.available && avail.trustBlocked,
               qPrintable(QStringLiteral("Provider %1 must be blocked in untrusted workspace").arg(id)));
    }
    // Untrusted check must refuse before invoking any subprocess.
    QCOMPARE(untrustedRunner.recordedRequests.size(), 0);

    // Local host remains available without spawning any external probe.
    auto* local = reg.providerById(QStringLiteral("local"));
    QVERIFY(local != nullptr);
    QVERIFY(local->checkAvailability(ws, &untrustedRunner).available);
  }

  void testOptionalLiveLxdLxcProbeGatedByEnv() {
    if (qEnvironmentVariable("GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS") != QLatin1String("1")) {
      QSKIP("Set GRIDLOCK_TEST_EXTERNAL_TOOLCHAINS=1 to run live LXD/LXC host probe");
    }
    if (QStandardPaths::findExecutable(QStringLiteral("lxc")).isEmpty() &&
        QStandardPaths::findExecutable(QStringLiteral("lxc-attach")).isEmpty()) {
      QSKIP("Neither lxc nor lxc-attach is installed on this host");
    }
    auto* lxd = gridlock::core::execution::ExecutionTargetRegistry::instance().providerById(
        QStringLiteral("lxd_lxc"));
    QVERIFY(lxd != nullptr);
    MockProcessRunner liveTrust;
    liveTrust.trusted = true;
    QVERIFY(lxd->checkAvailability(QDir::tempPath(), &liveTrust).available);
  }
};

QTEST_MAIN(TestExecutionTargets)
#include "test_execution_targets.moc"
