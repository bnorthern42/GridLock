/**
 * @file test_launch_config.cpp
 * @brief Headless core unit tests for LaunchConfigManager TOML persistence, env var parsing, and legacy migration.
 */

#include <QDir>
#include <QFile>
#include <QObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"

using gridlock::core::ConfigManager;
using gridlock::core::LaunchConfigManager;
using gridlock::core::LaunchConfiguration;

class TestLaunchConfig : public QObject {
  Q_OBJECT

 private slots:
  void testLaunchConfigPersistenceAndEnvParsing();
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

QTEST_MAIN(TestLaunchConfig)
#include "test_launch_config.moc"
