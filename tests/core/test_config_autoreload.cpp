/**
 * @file test_config_autoreload.cpp
 * @brief QtTest coverage for config template creation, debounced QFileSystemWatcher autoreload,
 *        precedence preservation, invalid TOML resilience, restart-required detection, and internal-write suppression.
 */

#include "test_config.hpp"

#include "../../src/core/managers/ConfigAutoReloader.hpp"
#include "../../src/core/managers/ConfigManager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>

namespace {

bool atomicWriteFile(const QString& path, const QByteArray& content) {
  QSaveFile sf(path);
  return sf.open(QIODevice::WriteOnly | QIODevice::Text) &&
         sf.write(content) == content.size() &&
         sf.commit();
}

}  // namespace

void TestConfig::testConfigTemplateCreationAutoreloadPrecedenceAndLoopSuppression() {
  using gridlock::core::ConfigAutoReloader;
  using gridlock::core::ConfigManager;

  QTemporaryDir cliCfgDir;
  QTemporaryDir wsDir;
  QVERIFY(cliCfgDir.isValid() && wsDir.isValid());

  const bool hadPrevTestCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
  const QByteArray prevTestCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();

  auto restore = qScopeGuard([&]() {
    ConfigManager::setConfigDirectoryOverride(QString());
    if (hadPrevTestCfg) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestCfg);
    } else {
      qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    }
    ConfigManager::instance().setWorkspace(prevWs);
    ConfigManager::instance().loadConfig();
  });

  // 1. Respect isolated --config-dir override and create clean commented templates only on demand.
  ConfigManager::setConfigDirectoryOverride(cliCfgDir.path());
  auto& cfg = ConfigManager::instance();
  cfg.setWorkspace(wsDir.path());

  const QString expectedGlobal = QDir(cliCfgDir.path()).filePath(QStringLiteral("config.toml"));
  QVERIFY(!QFileInfo::exists(expectedGlobal));
  const QString createdGlobal = cfg.ensureGlobalConfigFile();
  QCOMPARE(QFileInfo(createdGlobal).absoluteFilePath(), QFileInfo(expectedGlobal).absoluteFilePath());
  QVERIFY(QFileInfo::exists(createdGlobal));
  {
    QFile f(createdGlobal);
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString text = QString::fromUtf8(f.readAll());
    QVERIFY(text.contains(QStringLiteral("schema_version = 1")));
    QVERIFY(text.contains(QLatin1Char('#')));
  }

  // Workspace config template creation defaults to .gridlock/workspace.toml when neither exists.
  const QString expectedWs = QDir(wsDir.path()).filePath(QStringLiteral(".gridlock/workspace.toml"));
  QVERIFY(!QFileInfo::exists(expectedWs));
  const QString createdWs = cfg.ensureWorkspaceConfigFile(wsDir.path());
  QCOMPARE(QFileInfo(createdWs).absoluteFilePath(), QFileInfo(expectedWs).absoluteFilePath());
  QVERIFY(QFileInfo::exists(createdWs));

  // If .gridlock/settings.toml is the active file (and workspace.toml does not exist), target settings.toml.
  QTemporaryDir wsSettingsDir;
  QVERIFY(wsSettingsDir.isValid());
  QVERIFY(QDir(wsSettingsDir.path()).mkpath(QStringLiteral(".gridlock")));
  const QString settingsToml = QDir(wsSettingsDir.path()).filePath(QStringLiteral(".gridlock/settings.toml"));
  QVERIFY(atomicWriteFile(settingsToml, "[appearance]\ntheme = \"dracula\"\n"));
  QCOMPARE(QFileInfo(cfg.activeWorkspaceConfigPath(wsSettingsDir.path())).absoluteFilePath(),
           QFileInfo(settingsToml).absoluteFilePath());

  cfg.loadConfig();

  // 2. Start ConfigAutoReloader with short debounce for deterministic testing.
  ConfigAutoReloader reloader;
  reloader.setDebounceMs(50);
  reloader.setWatchedPaths(createdGlobal, createdWs);

  QSignalSpy reloadedSpy(&reloader, &ConfigAutoReloader::configReloaded);
  QSignalSpy failedSpy(&reloader, &ConfigAutoReloader::configReloadFailed);

  // 3. Internal save via ConfigManager must NOT trigger a redundant autoreload loop.
  cfg.setWhichKeyDelayMs(444);
  QTest::qWait(220);
  QCOMPARE(reloadedSpy.count(), 0);
  QCOMPARE(failedSpy.count(), 0);

  // 4. External atomic save of valid global config.toml triggers debounced reload, updates hot settings,
  //    flags restart-required keys, and preserves global -> workspace -> CLI precedence.
  // First put a workspace-level theme override in workspace.toml.
  QVERIFY(atomicWriteFile(createdWs, "[appearance]\ntheme = \"tokyo_night\"\n"));
  QTRY_VERIFY_WITH_TIMEOUT(reloadedSpy.count() >= 1, 2000);
  const int countAfterWs = reloadedSpy.count();
  QCOMPARE(cfg.themeName(), QStringLiteral("tokyo_night"));

  // Now externally edit global config.toml via atomic write (temp + rename):
  // change hot setting (which_key_delay_ms, treesitter.prefer_lsp_semantic) + theme + restart key (gdb_path).
  const QByteArray validGlobal =
      "schema_version = 1\n"
      "[appearance]\n"
      "theme = \"nord_dark\"\n"
      "[editor]\n"
      "which_key_delay_ms = 610\n"
      "[treesitter]\n"
      "prefer_lsp_semantic = false\n"
      "[debugger]\n"
      "gdb_path = \"/opt/custom/bin/gdb\"\n";
  QVERIFY(atomicWriteFile(createdGlobal, validGlobal));

  QTRY_VERIFY_WITH_TIMEOUT(reloadedSpy.count() > countAfterWs, 2000);
  QCOMPARE(failedSpy.count(), 0);
  const QList<QVariant> lastReload = reloadedSpy.last();
  QCOMPARE(lastReload.at(1).toBool(), false);  // global, not workspace
  QCOMPARE(lastReload.at(2).toBool(), true);   // restartRequired == true (gdb_path changed)
  QVERIFY(lastReload.at(3).toStringList().contains(QStringLiteral("debugger.gdb_path")));

  // Hot-reloadable settings updated immediately:
  QCOMPARE(cfg.treeSitterConfig().preferLspSemantic, false);
  // Precedence preserved: workspace theme ("tokyo_night") still wins over global ("nord_dark"),
  // and CLI --config-dir override remains intact.
  QCOMPARE(cfg.themeName(), QStringLiteral("tokyo_night"));
  QCOMPARE(ConfigManager::configDirectory(), QDir::cleanPath(cliCfgDir.path()));

  // 5. External save of invalid TOML keeps last known-good config active, emits configReloadFailed,
  //    and does NOT overwrite the user's broken file.
  const int countBeforeBad = reloadedSpy.count();
  const QByteArray brokenToml = "schema_version = 1\n[editor\nbroken = [unterminated\n";
  QVERIFY(atomicWriteFile(createdGlobal, brokenToml));

  QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() >= 1, 2000);
  QCOMPARE(reloadedSpy.count(), countBeforeBad);
  // Last known-good config stays active:
  QCOMPARE(cfg.treeSitterConfig().preferLspSemantic, false);
  QCOMPARE(cfg.globalGdbPath(), QStringLiteral("/opt/custom/bin/gdb"));
  // User's file was NOT overwritten:
  {
    QFile f(createdGlobal);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), brokenToml);
  }
}
