/**
 * @file test_launch_config.cpp
 * @brief Headless core unit tests for LaunchConfigManager TOML persistence, env var parsing, and legacy migration.
 */

#include <QDir>
#include <QFile>
#include <QObject>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/LaunchConfigTemplates.hpp"
#include "core/project/providers/BuildSystemRegistry.hpp"
#include "core/project/providers/IBuildSystemProvider.hpp"

using gridlock::core::BuildContext;
using gridlock::core::BuildDetectionMatch;
using gridlock::core::BuildSystemRegistry;
using gridlock::core::ConfigManager;
using gridlock::core::IBuildSystemProvider;
using gridlock::core::LaunchBeforeStep;
using gridlock::core::LaunchConfigManager;
using gridlock::core::LaunchConfiguration;
using gridlock::core::ProjectFileSnapshot;

namespace {

class MockPluginBuildProvider final : public IBuildSystemProvider {
 public:
  QString id() const override { return QStringLiteral("mock_plugin_wmake"); }
  QString displayName() const override { return QStringLiteral("Mock Plugin Wmake"); }
  int precedence() const override { return 85; }
  QStringList manifestMarkers() const override { return {QStringLiteral("Make/files")}; }
  BuildDetectionMatch detect(const QString&, const ProjectFileSnapshot&) const override {
    return {};
  }
  QVector<gridlock::core::BuildCommandSpec> buildSteps(const BuildContext&) const override {
    return {};
  }
  QVector<gridlock::core::BuildCommandSpec> cleanSteps(const BuildContext&) const override {
    return {};
  }
};

}  // namespace

class TestLaunchConfig : public QObject {
  Q_OBJECT

 private slots:
  void testLaunchConfigPersistenceAndEnvParsing();
  void testTemplatePickerFromBuildSystemRegistryIncludingMockPlugin();
  void testTypedProviderConfigsAndBeforeLaunchRoundTrip();
  void testBackwardCompatibilityLoadingLegacyDefaultTarget();
};

void TestLaunchConfig::testLaunchConfigPersistenceAndEnvParsing() {
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());

  auto& cfg = ConfigManager::instance();
  cfg.setWorkspace(wsTmp.path());

  // 1. Legacy single-target ProjectSettings migrates cleanly when [[launch_config]] is absent.
  {
    gridlock::core::ProjectSettings legacy;
    legacy.projectName = QStringLiteral("LegacySolver");
    legacy.targetBinary = wsTmp.filePath(QStringLiteral("build/solver")).toStdString();
    legacy.targetArguments = QStringLiteral("--nx 32 --ny 32");
    legacy.programArguments = legacy.targetArguments.toStdString();
    legacy.workingDirectory = wsTmp.path().toStdString();
    legacy.environmentVariables = "OMP_NUM_THREADS=4\nMY_FLAG=\"a=b c\"";
    legacy.mpiRanks = 6;
    legacy.mpiArgs = QStringLiteral("--oversubscribe");
    cfg.saveProjectSettings(legacy);

    auto& lcm = LaunchConfigManager::instance();
    const QList<LaunchConfiguration> migrated = lcm.loadForWorkspace(wsTmp.path());
    QCOMPARE(migrated.size(), 1);
    QCOMPARE(QString::fromStdString(legacy.targetBinary), migrated.first().targetBinary);
    QCOMPARE(migrated.first().programArgs, QStringLiteral("--nx 32 --ny 32"));
    QCOMPARE(migrated.first().mpiRanks, 6);
    QCOMPARE(migrated.first().mpiArgs, QStringLiteral("--oversubscribe"));
    QCOMPARE(migrated.first().environmentMap.value(QStringLiteral("OMP_NUM_THREADS")),
             QStringLiteral("4"));
    QCOMPARE(migrated.first().environmentMap.value(QStringLiteral("MY_FLAG")),
             QStringLiteral("a=b c"));
  }

  // 2. Unknown TOML sections are preserved and multiple [[launch_config]] entries round-trip cleanly.
  const QString settingsPath = QDir(wsTmp.path()).filePath(QStringLiteral(".gridlock/settings.toml"));
  {
    QFile f(settingsPath);
    QVERIFY(f.open(QIODevice::Append | QIODevice::Text));
    f.write("\n[custom_user_section]\nnote = \"preserve_me\"\nanswer = 42\n");
  }

  LaunchConfiguration cfgA;
  cfgA.id = QStringLiteral("solver_small");
  cfgA.name = QStringLiteral("Solver 4-Rank Small");
  cfgA.targetBinary = wsTmp.filePath(QStringLiteral("build/solver_dbg"));
  cfgA.programArgs = QStringLiteral("--mesh small.msh --tol 1e-6");
  cfgA.workingDirectory = wsTmp.path();
  cfgA.mpiRanks = 4;
  cfgA.mpiArgs = QStringLiteral("--bind-to core");
  cfgA.buildProfile = QStringLiteral("Debug");
  cfgA.environmentMap.insert(QStringLiteral("OMP_NUM_THREADS"), QStringLiteral("2"));
  cfgA.environmentMap.insert(QStringLiteral("SOLVER_EXPR"), QStringLiteral("x=1+2 y='quoted'"));
  cfgA.environmentMap.insert(QStringLiteral("LABEL_MSG"), QStringLiteral("hello \"mpi\" world"));

  LaunchConfiguration cfgB;
  cfgB.id = QStringLiteral("solver_release");
  cfgB.name = QStringLiteral("Solver 16-Rank Release");
  cfgB.targetBinary = wsTmp.filePath(QStringLiteral("build/solver_rel"));
  cfgB.programArgs = QStringLiteral("--mesh fine.msh");
  cfgB.workingDirectory = wsTmp.path();
  cfgB.mpiRanks = 16;
  cfgB.mpiArgs = QStringLiteral("--oversubscribe");
  cfgB.buildProfile = QStringLiteral("Release");
  cfgB.environmentMap.insert(QStringLiteral("MPI_OPT"), QStringLiteral("fast=1"));

  auto& lcm = LaunchConfigManager::instance();
  QVERIFY(lcm.saveForWorkspace(wsTmp.path(), {cfgA, cfgB}, cfgB.id));

  // Verify unknown section is still intact on disk.
  {
    QFile f(settingsPath);
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString raw = QString::fromUtf8(f.readAll());
    QVERIFY2(raw.contains(QStringLiteral("[custom_user_section]")), qPrintable(raw));
    QVERIFY2(raw.contains(QStringLiteral("preserve_me")), qPrintable(raw));
  }

  const QList<LaunchConfiguration> reloaded = lcm.loadForWorkspace(wsTmp.path());
  QCOMPARE(reloaded.size(), 2);
  QCOMPARE(lcm.activeConfigId(wsTmp.path()), QStringLiteral("solver_release"));
  QCOMPARE(reloaded.at(0).name, QStringLiteral("Solver 4-Rank Small"));
  QCOMPARE(reloaded.at(0).buildProfile, QStringLiteral("Debug"));
  QCOMPARE(reloaded.at(0).environmentMap.value(QStringLiteral("SOLVER_EXPR")),
           QStringLiteral("x=1+2 y='quoted'"));
  QCOMPARE(reloaded.at(0).environmentMap.value(QStringLiteral("LABEL_MSG")),
           QStringLiteral("hello \"mpi\" world"));
  QCOMPARE(reloaded.at(1).mpiRanks, 16);
  QCOMPARE(reloaded.at(1).buildProfile, QStringLiteral("Release"));

  // Active configuration syncs into ConfigManager::loadProjectSettings().
  const auto ps = cfg.loadProjectSettings();
  QCOMPARE(QString::fromStdString(ps.targetBinary), cfgB.targetBinary);
  QCOMPARE(ps.mpiRanks, 16);
  QCOMPARE(ps.targetArguments, QStringLiteral("--mesh fine.msh"));
}

void TestLaunchConfig::testTemplatePickerFromBuildSystemRegistryIncludingMockPlugin() {
  auto& reg = BuildSystemRegistry::instance();
  auto mockProvider = std::make_shared<MockPluginBuildProvider>();
  QVERIFY(reg.registerProvider(mockProvider));
  auto cleanup = qScopeGuard([&reg]() { (void)reg.unregisterProvider(QStringLiteral("mock_plugin_wmake")); });

  const auto templates = gridlock::core::buildLaunchConfigTemplates(reg);
  QStringList ids;
  bool foundMock = false;
  bool foundNative = false;
  bool foundMake = false;
  bool foundCargo = false;
  bool foundOdin = false;
  bool foundZig = false;
  bool foundFpm = false;
  bool foundGeneric = false;
  bool foundAttach = false;
  for (const auto& t : templates) {
    ids.append(t.templateId);
    if (t.templateId == QLatin1String("native_cpp")) foundNative = true;
    if (t.templateId == QLatin1String("make_autotools")) foundMake = true;
    if (t.templateId == QLatin1String("cargo")) foundCargo = true;
    if (t.templateId == QLatin1String("odin")) foundOdin = true;
    if (t.templateId == QLatin1String("zig")) foundZig = true;
    if (t.templateId == QLatin1String("fpm")) foundFpm = true;
    if (t.templateId == QLatin1String("generic_script")) foundGeneric = true;
    if (t.templateId == QLatin1String("attach_remote")) foundAttach = true;
    if (t.templateId == QLatin1String("mock_plugin_wmake")) {
      foundMock = true;
      QVERIFY(t.isPluginProvider);
      QCOMPARE(t.displayName, QStringLiteral("Mock Plugin Wmake"));
      QCOMPARE(t.providerId, QStringLiteral("mock_plugin_wmake"));
    }
  }
  QVERIFY2(foundNative, qPrintable(ids.join(QLatin1Char(','))));
  QVERIFY2(foundMake, qPrintable(ids.join(QLatin1Char(','))));
  QVERIFY2(foundCargo, qPrintable(ids.join(QLatin1Char(','))));
  QVERIFY2(foundOdin, qPrintable(ids.join(QLatin1Char(','))));
  QVERIFY2(foundZig, qPrintable(ids.join(QLatin1Char(','))));
  QVERIFY2(foundFpm, qPrintable(ids.join(QLatin1Char(','))));
  QVERIFY2(foundGeneric, qPrintable(ids.join(QLatin1Char(','))));
  QVERIFY2(foundAttach, qPrintable(ids.join(QLatin1Char(','))));
  QVERIFY2(foundMock, qPrintable(ids.join(QLatin1Char(','))));
}

void TestLaunchConfig::testTypedProviderConfigsAndBeforeLaunchRoundTrip() {
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(wsTmp.path());

  LaunchConfiguration odinCfg;
  odinCfg.id = QStringLiteral("odin_main");
  odinCfg.name = QStringLiteral("Odin Solver");
  odinCfg.providerId = QStringLiteral("odin");
  odinCfg.buildTarget = QStringLiteral("solver.odin");
  odinCfg.extraBuildArgs = QStringLiteral("-microarch:native");
  odinCfg.workingDirectory = wsTmp.path();
  odinCfg.providerOptions.insert(QStringLiteral("odin_path"), QStringLiteral("/opt/odin/odin"));
  odinCfg.providerOptions.insert(QStringLiteral("odin_vet"), QStringLiteral("true"));
  odinCfg.providerOptions.insert(QStringLiteral("odin_opt_mode"), QStringLiteral("none"));
  odinCfg.beforeLaunchSteps = {
      LaunchBeforeStep{QStringLiteral("check"), QStringLiteral("Odin Check"), QString(), true},
      LaunchBeforeStep{QStringLiteral("build"), QStringLiteral("Build"), QStringLiteral("exe"), true},
      LaunchBeforeStep{QStringLiteral("test"), QStringLiteral("Run Tests"), QString(), false},
  };

  LaunchConfiguration cargoCfg;
  cargoCfg.id = QStringLiteral("cargo_app");
  cargoCfg.name = QStringLiteral("Rust App");
  cargoCfg.providerId = QStringLiteral("cargo");
  cargoCfg.buildTarget = QStringLiteral("demo_bin");
  cargoCfg.providerOptions.insert(QStringLiteral("rust_toolchain"), QStringLiteral("nightly"));
  cargoCfg.providerOptions.insert(QStringLiteral("cargo_profile"), QStringLiteral("dev"));
  cargoCfg.beforeLaunchSteps = {
      LaunchBeforeStep{QStringLiteral("build"), QStringLiteral("Build"), QString(), true},
  };

  LaunchConfiguration zigCfg;
  zigCfg.id = QStringLiteral("zig_app");
  zigCfg.name = QStringLiteral("Zig App");
  zigCfg.providerId = QStringLiteral("zig");
  zigCfg.buildTarget = QStringLiteral("install");
  zigCfg.providerOptions.insert(QStringLiteral("zig_optimize"), QStringLiteral("Debug"));
  zigCfg.beforeLaunchSteps = {
      LaunchBeforeStep{QStringLiteral("build"), QStringLiteral("Build"), QStringLiteral("install"), true},
  };

  LaunchConfiguration makeCfg;
  makeCfg.id = QStringLiteral("make_app");
  makeCfg.name = QStringLiteral("Make Target");
  makeCfg.providerId = QStringLiteral("make");
  makeCfg.buildTarget = QStringLiteral("all");
  makeCfg.providerOptions.insert(QStringLiteral("jobs"), QStringLiteral("8"));
  makeCfg.providerOptions.insert(QStringLiteral("trace"), QStringLiteral("true"));
  makeCfg.beforeLaunchSteps = {
      LaunchBeforeStep{QStringLiteral("configure"), QStringLiteral("Configure"), QString(), true},
      LaunchBeforeStep{QStringLiteral("build"), QStringLiteral("Build"), QStringLiteral("all"), true},
  };

  LaunchConfiguration cmakeCfg;
  cmakeCfg.id = QStringLiteral("cmake_native");
  cmakeCfg.name = QStringLiteral("CMake Native");
  cmakeCfg.providerId = QStringLiteral("cmake");
  cmakeCfg.buildProfile = QStringLiteral("Sanitizers");
  cmakeCfg.beforeLaunchSteps = {
      LaunchBeforeStep{QStringLiteral("build"), QStringLiteral("Build"), QString(), true},
  };

  auto& lcm = LaunchConfigManager::instance();
  QVERIFY(lcm.saveForWorkspace(wsTmp.path(), {odinCfg, cargoCfg, zigCfg, makeCfg, cmakeCfg}, odinCfg.id));

  const QList<LaunchConfiguration> loaded = lcm.loadForWorkspace(wsTmp.path());
  QCOMPARE(loaded.size(), 5);
  QCOMPARE(loaded.at(0).providerId, QStringLiteral("odin"));
  QCOMPARE(loaded.at(0).buildTarget, QStringLiteral("solver.odin"));
  QCOMPARE(loaded.at(0).extraBuildArgs, QStringLiteral("-microarch:native"));
  QCOMPARE(loaded.at(0).providerOptions.value(QStringLiteral("odin_path")), QStringLiteral("/opt/odin/odin"));
  QCOMPARE(loaded.at(0).providerOptions.value(QStringLiteral("odin_vet")), QStringLiteral("true"));
  QCOMPARE(loaded.at(0).beforeLaunchSteps.size(), 3);
  QCOMPARE(loaded.at(0).beforeLaunchSteps.at(0).kind, QStringLiteral("check"));
  QCOMPARE(loaded.at(0).beforeLaunchSteps.at(1).argument, QStringLiteral("exe"));
  QCOMPARE(loaded.at(0).beforeLaunchSteps.at(2).enabled, false);

  QCOMPARE(loaded.at(1).providerId, QStringLiteral("cargo"));
  QCOMPARE(loaded.at(1).providerOptions.value(QStringLiteral("rust_toolchain")), QStringLiteral("nightly"));
  QCOMPARE(loaded.at(2).providerId, QStringLiteral("zig"));
  QCOMPARE(loaded.at(2).providerOptions.value(QStringLiteral("zig_optimize")), QStringLiteral("Debug"));
  QCOMPARE(loaded.at(3).providerId, QStringLiteral("make"));
  QCOMPARE(loaded.at(3).providerOptions.value(QStringLiteral("jobs")), QStringLiteral("8"));
  QCOMPARE(loaded.at(3).beforeLaunchSteps.size(), 2);
  QCOMPARE(loaded.at(3).beforeLaunchSteps.at(0).kind, QStringLiteral("configure"));
  QCOMPARE(loaded.at(4).providerId, QStringLiteral("cmake"));
  QCOMPARE(loaded.at(4).buildProfile, QStringLiteral("Sanitizers"));
}

void TestLaunchConfig::testBackwardCompatibilityLoadingLegacyDefaultTarget() {
  QTemporaryDir cfgTmp;
  QTemporaryDir wsTmp;
  QVERIFY(cfgTmp.isValid() && wsTmp.isValid());
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(wsTmp.path());

  const QString gridlockDir = QDir(wsTmp.path()).filePath(QStringLiteral(".gridlock"));
  QVERIFY(QDir().mkpath(gridlockDir));
  QFile f(QDir(gridlockDir).filePath(QStringLiteral("settings.toml")));
  QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
  f.write(
      "[project]\n"
      "activeLaunchConfigId = \"default\"\n\n"
      "[[launch_config]]\n"
      "id = \"default\"\n"
      "name = \"Default Target\"\n"
      "targetBinary = \"build/app\"\n"
      "programArgs = \"--legacy\"\n"
      "workingDirectory = \"\"\n"
      "mpiRanks = 2\n"
      "buildProfile = \"Debug\"\n"
      "[launch_config.env]\n"
      "FOO = \"bar\"\n");
  f.close();

  const QList<LaunchConfiguration> loaded = LaunchConfigManager::instance().loadForWorkspace(wsTmp.path());
  QCOMPARE(loaded.size(), 1);
  QCOMPARE(loaded.first().id, QStringLiteral("default"));
  QCOMPARE(loaded.first().name, QStringLiteral("Default Target"));
  QCOMPARE(loaded.first().providerId, QStringLiteral("native"));
  QCOMPARE(loaded.first().targetBinary, QStringLiteral("build/app"));
  QCOMPARE(loaded.first().programArgs, QStringLiteral("--legacy"));
  QCOMPARE(loaded.first().mpiRanks, 2);
  QCOMPARE(loaded.first().environmentMap.value(QStringLiteral("FOO")), QStringLiteral("bar"));
  QCOMPARE(loaded.first().beforeLaunchSteps.size(), 1);
  QCOMPARE(loaded.first().beforeLaunchSteps.first().kind, QStringLiteral("build"));
  QCOMPARE(loaded.first().beforeLaunchSteps.first().enabled, true);
}

QTEST_MAIN(TestLaunchConfig)
#include "test_launch_config.moc"
