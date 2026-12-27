/**
 * @file test_cleanup_wiring.cpp
 * @brief Focused unit tests for Slice 4A wiring: LaunchConfiguration::buildProfile propagation,
 *        trust-gated ToolchainBuildRunner::resolveTrustedRustDebuggerPath, and
 *        BreakpointsDockWidget::logpointAddRequested end-to-end registration.
 */

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/execution_control/EventPointRegistry.hpp"
#include "core/hpc/dap/DapCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/project/ToolchainProjectDetector.hpp"
#include "core/project/ToolchainBuildRunner.hpp"
#include "support/FakeBackendCoordinator.hpp"
#include "ui/docks/BreakpointsDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"

namespace {

QString writeExecutableScript(const QString& dirPath, const QString& fileName) {
  const QString path = QDir(dirPath).filePath(fileName);
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return {};
  f.write("#!/bin/sh\nexit 0\n");
  f.close();
  f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  return path;
}

}  // namespace

class TestCleanupWiring : public QObject {
  Q_OBJECT

 private slots:
  void testLaunchConfigBuildProfilePropagatesToProjectSettings() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());

    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto restoreEnv = qScopeGuard([&]() {
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    });

    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setWorkspace(wsDir.path());

    gridlock::core::LaunchConfiguration cfg;
    cfg.id = QStringLiteral("sanitizers_cfg");
    cfg.name = QStringLiteral("Sanitizers Run");
    cfg.targetBinary = QStringLiteral("build/app");
    cfg.buildProfile = QStringLiteral("Sanitizers");
    cfg.mpiRanks = 2;

    auto& lcm = gridlock::core::LaunchConfigManager::instance();
    QVERIFY(lcm.saveForWorkspace(wsDir.path(), {cfg}, cfg.id));
    QVERIFY(lcm.setActiveConfigId(wsDir.path(), cfg.id));

    const auto ps = cm.loadProjectSettings();
    QCOMPARE(ps.buildProfile, QStringLiteral("Sanitizers"));
    QCOMPARE(ps.mpiRanks, 2);
  }

  void testRustDebuggerPathResolutionRespectsWorkspaceTrust() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QTemporaryDir nonRustDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid() && nonRustDir.isValid());

    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto restoreEnv = qScopeGuard([&]() {
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    });

    // Create a minimal Cargo.toml workspace with custom rust-gdb and rust-lldb executables.
    QFile cargoToml(QDir(wsDir.path()).filePath(QStringLiteral("Cargo.toml")));
    QVERIFY(cargoToml.open(QIODevice::WriteOnly | QIODevice::Truncate));
    cargoToml.write("[package]\nname = \"demo\"\nversion = \"0.1.0\"\n");
    cargoToml.close();

    const QString customGdb = writeExecutableScript(wsDir.path(), QStringLiteral("my-rust-gdb"));
    const QString customLldb = writeExecutableScript(wsDir.path(), QStringLiteral("my-rust-lldb-dap"));
    QVERIFY(!customGdb.isEmpty() && !customLldb.isEmpty());

    gridlock::core::ToolchainWorkspaceSettings pws;
    pws.rustGdbPath = customGdb;
    pws.rustLldbPath = customLldb;
    QVERIFY(gridlock::core::ToolchainProjectDetector::saveWorkspaceSettings(wsDir.path(), pws));

    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setWorkspace(wsDir.path());
    cm.revokeWorkspaceTrust(wsDir.path());

    // 1. Untrusted Rust workspace MUST NOT return workspace-configured debugger executables.
    QVERIFY(gridlock::core::ToolchainBuildRunner::resolveTrustedRustDebuggerPath(wsDir.path(), false).isEmpty());
    QVERIFY(gridlock::core::ToolchainBuildRunner::resolveTrustedRustDebuggerPath(wsDir.path(), true).isEmpty());

    // 2. Trusted Rust workspace returns the configured rust_gdb_path and rust_lldb_path.
    cm.trustWorkspace(wsDir.path());
    QCOMPARE(gridlock::core::ToolchainBuildRunner::resolveTrustedRustDebuggerPath(wsDir.path(), false),
             QFileInfo(customGdb).absoluteFilePath());
    QCOMPARE(gridlock::core::ToolchainBuildRunner::resolveTrustedRustDebuggerPath(wsDir.path(), true),
             QFileInfo(customLldb).absoluteFilePath());

    // 3. DapCoordinator::resolveAdapterExecutable honors trusted rust_lldb_path when global override is empty.
    const QString prevDap = cm.globalDapAdapterPath();
    cm.setGlobalDapAdapterPath(QString());
    auto restoreDap = qScopeGuard([&]() { cm.setGlobalDapAdapterPath(prevDap); });
    QString err;
    QCOMPARE(DapCoordinator::resolveAdapterExecutable(QString(), &err),
             QFileInfo(customLldb).absoluteFilePath());

    // 4. Non-Rust workspace returns empty even when trusted.
    cm.trustWorkspace(nonRustDir.path());
    QVERIFY(gridlock::core::ToolchainBuildRunner::resolveTrustedRustDebuggerPath(nonRustDir.path(), false).isEmpty());
  }

  void testBreakpointsDockLogpointAddRequestedIsWired() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    auto restoreEnv = qScopeGuard([&]() {
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    });

    auto& reg = gridlock::core::execution::EventPointRegistry::instance();
    reg.clear();

    gridlock::ui::MainWindow mw;
    gridlock::testing::FakeBackendCoordinator fake(2);
    mw.setCoordinator(&fake);

    auto* bpDock = mw.breakpointsDockWidget();
    QVERIFY(bpDock != nullptr);

    emit bpDock->logpointAddRequested(QStringLiteral("/tmp/solver.cpp"), 42, QStringLiteral("iter={iter}"));

    bool foundTracepoint = false;
    for (const auto& ep : reg.allEventPoints()) {
      if (ep.type == gridlock::core::execution::EventPointType::Tracepoint &&
          ep.file.endsWith(QStringLiteral("solver.cpp")) && ep.line == 42) {
        foundTracepoint = true;
        QVERIFY(!ep.actions.isEmpty());
        QCOMPARE(ep.actions.first().payload, QStringLiteral("iter={iter}"));
      }
    }
    QVERIFY2(foundTracepoint, "BreakpointsDockWidget::logpointAddRequested must register a Tracepoint in EventPointRegistry");
    QCOMPARE(fake.recordedBreakpoints.size(), 1);
    QCOMPARE(fake.recordedBreakpoints.first().line, 42);

    mw.setCoordinator(nullptr);
    reg.clear();
  }
};

QTEST_MAIN(TestCleanupWiring)
#include "test_cleanup_wiring.moc"
