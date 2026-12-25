/**
 * @file test_plugin_settings_page.cpp
 * @brief Focused Qt Widgets tests for PluginSettingsPage install/update button state guards.
 */

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/plugins/PluginInstaller.hpp"
#include "../../src/core/plugins/loader/PluginManager.hpp"
#include "../../src/core/plugins/loader/PluginManifestParser.hpp"
#include "../../src/ui/dialogs/preferences/PluginSettingsPage.hpp"

namespace {

bool writeFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(content) == content.size();
}

bool runGit(const QString& workDir, const QStringList& args) {
  QProcess p;
  p.setWorkingDirectory(workDir);
  p.start(QStringLiteral("git"), args);
  return p.waitForFinished(15000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

}  // namespace

class TestPluginSettingsPage : public QObject {
  Q_OBJECT

 private slots:
  void testSyncFileLuaInstallDoesNotLeaveCancelLabel() {
    using namespace gridlock::core::plugins;
    QTemporaryDir cfgDir;
    QTemporaryDir srcDir;
    QVERIFY(cfgDir.isValid() && srcDir.isValid());

    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().loadConfig();
    gridlock::core::ConfigManager::instance().setWorkspace(QString());

    auto restore = qScopeGuard([&]() {
      if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::instance().loadConfig();
      gridlock::core::ConfigManager::instance().setWorkspace(prevWs);
    });

    const QString luaFile = srcDir.filePath(QStringLiteral("sync_probe.lua"));
    QVERIFY(writeFile(luaFile, QByteArrayLiteral("gl.api.log('info', 'sync_probe_ok')\n")));

    PluginManager mgr;
    gridlock::ui::PluginSettingsPage page(&mgr);
    QVERIFY(page.cloneAndBuildButton() != nullptr);
    QVERIFY(page.syncManifestButton() != nullptr);
    QVERIFY(page.pluginInstaller() != nullptr);
    QCOMPARE(page.cloneAndBuildButton()->text(), page.tr("Install"));

    const int customIdx = page.gitHostCombo()->findData(static_cast<int>(GitForgeHost::CustomUrl));
    QVERIFY(customIdx >= 0);
    page.gitHostCombo()->setCurrentIndex(customIdx);
    page.gitRepoEdit()->setText(QStringLiteral("file://") + luaFile);
    const int globalIdx = page.installScopeCombo()->findData(static_cast<int>(PluginScope::UserGlobal));
    QVERIFY(globalIdx >= 0);
    page.installScopeCombo()->setCurrentIndex(globalIdx);

    QSignalSpy finSpy(page.pluginInstaller(), &PluginInstaller::installFinished);
    page.cloneAndBuildButton()->click();
    QApplication::processEvents();

    QCOMPARE(finSpy.count(), 1);
    QVERIFY(!page.pluginInstaller()->isRunning());
    QVERIFY2(page.cloneAndBuildButton()->text() != page.tr("Cancel"),
             qPrintable(QStringLiteral("Synchronous file://*.lua install left button text as: ") +
                        page.cloneAndBuildButton()->text()));
    QCOMPARE(page.cloneAndBuildButton()->text(), page.tr("Install"));
    QVERIFY2(page.syncManifestButton()->isEnabled(),
             "Sync plugins.toml button must remain enabled after synchronous install completion");
    QVERIFY(QFileInfo::exists(cfgDir.filePath(QStringLiteral("plugins/sync_probe/init.lua"))));
  }

  void testAsyncGitInstallShowsCancelAndRestoresOnCancel() {
    using namespace gridlock::core::plugins;
    QTemporaryDir cfgDir;
    QTemporaryDir repoRoot;
    QVERIFY(cfgDir.isValid() && repoRoot.isValid());

    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().loadConfig();
    gridlock::core::ConfigManager::instance().setWorkspace(QString());

    auto restore = qScopeGuard([&]() {
      if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::instance().loadConfig();
      gridlock::core::ConfigManager::instance().setWorkspace(prevWs);
    });

    const QString repoDir = repoRoot.filePath(QStringLiteral("async_lua_repo"));
    QVERIFY(writeFile(QDir(repoDir).filePath(QStringLiteral("init.lua")),
                      QByteArrayLiteral("gl.api.log('info', 'async_ok')\n")));
    QVERIFY(runGit(repoDir, {QStringLiteral("init")}));
    QVERIFY(runGit(repoDir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@test.local")}));
    QVERIFY(runGit(repoDir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")}));
    QVERIFY(runGit(repoDir, {QStringLiteral("add"), QStringLiteral(".")}));
    QVERIFY(runGit(repoDir, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));

    PluginManager mgr;
    gridlock::ui::PluginSettingsPage page(&mgr);
    const int customIdx = page.gitHostCombo()->findData(static_cast<int>(GitForgeHost::CustomUrl));
    QVERIFY(customIdx >= 0);
    page.gitHostCombo()->setCurrentIndex(customIdx);
    page.gitRepoEdit()->setText(QStringLiteral("file://") + repoDir);

    QSignalSpy finSpy(page.pluginInstaller(), &PluginInstaller::installFinished);
    page.cloneAndBuildButton()->click();

    // Immediately after starting async git clone, installer must be running and button must show Cancel.
    QVERIFY2(page.pluginInstaller()->isRunning(),
             "Async git clone install must leave installer running until QProcess finishes");
    QCOMPARE(page.cloneAndBuildButton()->text(), page.tr("Cancel"));
    QVERIFY(!page.syncManifestButton()->isEnabled());

    // Clicking Cancel while running cancels cleanly and restores Install label.
    page.cloneAndBuildButton()->click();
    if (finSpy.isEmpty()) QVERIFY(finSpy.wait(10000));
    QApplication::processEvents();
    QVERIFY(!page.pluginInstaller()->isRunning());
    QCOMPARE(page.cloneAndBuildButton()->text(), page.tr("Install"));
    QVERIFY(page.syncManifestButton()->isEnabled());
  }

  void testSyncFailureAndEarlyReturnKeepIdleInstallLabel() {
    using namespace gridlock::core::plugins;
    QTemporaryDir cfgDir;
    QTemporaryDir srcDir;
    QVERIFY(cfgDir.isValid() && srcDir.isValid());

    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().loadConfig();
    gridlock::core::ConfigManager::instance().setWorkspace(QString());

    auto restore = qScopeGuard([&]() {
      if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::instance().loadConfig();
      gridlock::core::ConfigManager::instance().setWorkspace(prevWs);
    });

    PluginManager mgr;
    gridlock::ui::PluginSettingsPage page(&mgr);
    const int customIdx = page.gitHostCombo()->findData(static_cast<int>(GitForgeHost::CustomUrl));
    QVERIFY(customIdx >= 0);
    page.gitHostCombo()->setCurrentIndex(customIdx);

    // 1. Invalid URL early-return failure.
    page.gitRepoEdit()->setText(QStringLiteral("--upload-pack=sh"));
    page.cloneAndBuildButton()->click();
    QApplication::processEvents();
    QVERIFY(!page.pluginInstaller()->isRunning());
    QCOMPARE(page.cloneAndBuildButton()->text(), page.tr("Install"));
    QVERIFY(page.syncManifestButton()->isEnabled());

    // 2. Missing local file://*.lua synchronous failure.
    page.gitRepoEdit()->setText(QStringLiteral("file://") + srcDir.filePath(QStringLiteral("missing_plugin.lua")));
    page.cloneAndBuildButton()->click();
    QApplication::processEvents();
    QVERIFY(!page.pluginInstaller()->isRunning());
    QCOMPARE(page.cloneAndBuildButton()->text(), page.tr("Install"));
    QVERIFY(page.syncManifestButton()->isEnabled());

    // 3. Workspace scope with no active workspace early-return failure.
    const int wsIdx = page.installScopeCombo()->findData(static_cast<int>(PluginScope::Workspace));
    QVERIFY(wsIdx >= 0);
    page.installScopeCombo()->setCurrentIndex(wsIdx);
    const QString luaFile = srcDir.filePath(QStringLiteral("ws_missing_test.lua"));
    QVERIFY(writeFile(luaFile, QByteArrayLiteral("return true\n")));
    page.gitRepoEdit()->setText(QStringLiteral("file://") + luaFile);
    page.cloneAndBuildButton()->click();
    QApplication::processEvents();
    QVERIFY(!page.pluginInstaller()->isRunning());
    QCOMPARE(page.cloneAndBuildButton()->text(), page.tr("Install"));
    QVERIFY(page.syncManifestButton()->isEnabled());
  }

  void testSyncUpdateAllDoesNotLeaveCancelOrDisabledButtons() {
    using namespace gridlock::core::plugins;
    QTemporaryDir cfgDir;
    QTemporaryDir srcDir;
    QVERIFY(cfgDir.isValid() && srcDir.isValid());

    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().loadConfig();
    gridlock::core::ConfigManager::instance().setWorkspace(QString());

    auto restore = qScopeGuard([&]() {
      if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::instance().loadConfig();
      gridlock::core::ConfigManager::instance().setWorkspace(prevWs);
    });

    const QString luaFile = srcDir.filePath(QStringLiteral("sync_update_target.lua"));
    QVERIFY(writeFile(luaFile, QByteArrayLiteral("gl.api.log('info', 'updated')\n")));

    // Stage two UserGlobal binary entries:
    //  1. libsync_update_stub.so locked to file:///.../sync_update_target.lua so clicking its row Update button
    //     triggers startPluginUpdates() with a synchronous file://*.lua completion path.
    //  2. libother_keep.so locked to a separate Git repo so Update All and its row Update button stay eligible
    //     after the first row's lock entry switches to sync_update_target/init.lua.
    const QString stubSo = cfgDir.filePath(QStringLiteral("plugins/libsync_update_stub.so"));
    const QString keepSo = cfgDir.filePath(QStringLiteral("plugins/libother_keep.so"));
    QVERIFY(writeFile(stubSo, QByteArrayLiteral("not-an-elf-stub-for-provenance-row")));
    QVERIFY(writeFile(keepSo, QByteArrayLiteral("second-stub-for-keep-git-source")));
    const QString stubSha = PluginManifest::computeFileSha256Hex(stubSo);
    const QString keepSha = PluginManifest::computeFileSha256Hex(keepSo);
    QCOMPARE(stubSha.size(), 64);
    QCOMPARE(keepSha.size(), 64);

    QString lockErr;
    QVERIFY(PluginManifest::upsertLockEntry(
        PluginManifest::userLockFilePath(),
        PluginLockEntry{QStringLiteral("file://") + luaFile, QStringLiteral("global"), QString(),
                        QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                        QStringLiteral("libsync_update_stub.so"), stubSha},
        &lockErr));
    QVERIFY(PluginManifest::upsertLockEntry(
        PluginManifest::userLockFilePath(),
        PluginLockEntry{QStringLiteral("https://github.com/example/other_keep.git"), QStringLiteral("global"),
                        QStringLiteral("main"), QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"),
                        QStringLiteral("libother_keep.so"), keepSha},
        &lockErr));

    PluginManager mgr;
    (void)mgr.discoverAndLoad();
    QCOMPARE(mgr.plugins().size(), 2);

    gridlock::ui::PluginSettingsPage page(&mgr);
    QVERIFY(page.updateAllButton() != nullptr);
    QVERIFY2(page.updateAllButton()->isEnabled(), "Update All button must be enabled for Git-sourced plugin rows");
    auto* stubUpdateBtn = page.findChild<QPushButton*>(QStringLiteral("pluginUpdateBtn_libsync_update_stub"));
    QVERIFY2(stubUpdateBtn != nullptr && stubUpdateBtn->isEnabled(),
             "Row Update button for libsync_update_stub must exist and be enabled");

    QSignalSpy finSpy(page.pluginInstaller(), &PluginInstaller::installFinished);
    stubUpdateBtn->click();
    QApplication::processEvents();

    QCOMPARE(finSpy.count(), 1);
    QVERIFY(!page.pluginInstaller()->isRunning());
    QVERIFY2(page.cloneAndBuildButton()->text() != page.tr("Cancel"),
             qPrintable(QStringLiteral("Synchronous row Update left button text as: ") +
                        page.cloneAndBuildButton()->text()));
    QCOMPARE(page.cloneAndBuildButton()->text(), page.tr("Install"));
    QVERIFY(page.syncManifestButton()->isEnabled());
    QVERIFY(page.reloadPluginsButton()->isEnabled());
    QVERIFY(page.updateAllButton()->isEnabled());
    auto* keepUpdateBtn = page.findChild<QPushButton*>(QStringLiteral("pluginUpdateBtn_libother_keep"));
    QVERIFY2(keepUpdateBtn != nullptr && keepUpdateBtn->isEnabled(),
             "Sibling row Update button must remain enabled after synchronous update completion");
  }

  void testBlockedUserGlobalPluginDisplaysRejectionNotAbiInvalid() {
    using namespace gridlock::core::plugins;
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());

    const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().loadConfig();
    gridlock::core::ConfigManager::instance().setWorkspace(QString());

    auto restore = qScopeGuard([&]() {
      if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::instance().loadConfig();
      gridlock::core::ConfigManager::instance().setWorkspace(prevWs);
    });

    const QString tamperedSo = cfgDir.filePath(QStringLiteral("plugins/libtampered_ui.so"));
    QVERIFY(writeFile(tamperedSo, QByteArrayLiteral("tampered-binary-bytes")));
    QString lockErr;
    QVERIFY(PluginManifest::upsertLockEntry(
        PluginManifest::userLockFilePath(),
        PluginLockEntry{QStringLiteral("https://github.com/example/tampered_ui.git"), QStringLiteral("global"),
                        QStringLiteral("v1.0.0"), QStringLiteral("cccccccccccccccccccccccccccccccccccccccc"),
                        QStringLiteral("libtampered_ui.so"),
                        QStringLiteral("0000000000000000000000000000000000000000000000000000000000000000")},
        &lockErr));

    PluginManager mgr;
    QCOMPARE(mgr.discoverAndLoad(), 0);
    QCOMPARE(mgr.plugins().size(), 1);
    QVERIFY(!mgr.plugins().first().trusted);

    gridlock::ui::PluginSettingsPage page(&mgr);
    QCOMPARE(page.pluginTable()->rowCount(), 1);
    QVERIFY(page.pluginTable()->item(0, 5) != nullptr);
    QVERIFY2(page.pluginTable()->item(0, 5)->text().contains(QStringLiteral("SHA-256 mismatch")),
             qPrintable(QStringLiteral("Expected SHA-256 mismatch status; got: ") +
                        page.pluginTable()->item(0, 5)->text()));
    QVERIFY(page.pluginTable()->item(0, 6) != nullptr);
    QCOMPARE(page.pluginTable()->item(0, 6)->text(), page.tr("Rejected"));
  }
};

QTEST_MAIN(TestPluginSettingsPage)
#include "test_plugin_settings_page.moc"
