/**
 * @file test_plugin_manager.cpp
 * @brief Substantive headless tests for GridLock v2.0 PluginManager, SHA-256 trust gates,
 *        PluginInstaller, PluginVerifier, and full IPluginSubsystem unload cleanup.
 */

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/plugins/PluginHostBridge.hpp"
#include "../../src/core/plugins/PluginInstaller.hpp"
#include "../../src/core/plugins/PluginVerifier.hpp"
#include "../../src/core/plugins/autocmds/AutocmdDispatcher.hpp"
#include "../../src/core/plugins/buffers/BufferExtensionStore.hpp"
#include "../../src/core/plugins/core_api/CoreApiSubSystem.hpp"
#include "../../src/core/plugins/keymaps/CommandRegistry.hpp"
#include "../../src/core/plugins/keymaps/KeymapTrieEngine.hpp"
#include "../../src/core/plugins/loader/PluginManager.hpp"
#include "../../src/core/plugins/loader/PluginManifestParser.hpp"
#include "gridlock/plugin_api.h"

namespace {

bool compileInlineC99Plugin(const QString& outSoPath, const QByteArray& cSource) {
  const QString cPath = outSoPath + QStringLiteral(".c");
  QFile cf(cPath);
  if (!cf.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  cf.write(cSource);
  cf.close();

  QProcess cc;
  cc.start(QStringLiteral("gcc"),
           {QStringLiteral("-std=c99"), QStringLiteral("-shared"), QStringLiteral("-fPIC"),
            QStringLiteral("-fvisibility=hidden"),
            QStringLiteral("-I") + QStringLiteral(GRIDLOCK_TEST_INCLUDE_DIR),
            cPath, QStringLiteral("-o"), outSoPath});
  return cc.waitForFinished(15000) && cc.exitCode() == 0 && QFileInfo::exists(outSoPath);
}

}  // namespace

class TestPluginManager : public QObject {
  Q_OBJECT

 private slots:
  void testV2LoadAbiRejectionAndSubsystemUnloadPurge() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());

    const QString userPlugins = cfgDir.filePath(QStringLiteral("plugins"));
    QVERIFY(QDir().mkpath(userPlugins));

    // 1. Copy legacy v1.0 (0x00010000u) bad-ABI .so and undersized-descriptor .so -> both MUST be rejected cleanly.
    const QString badV1Dst = QDir(userPlugins).filePath(QStringLiteral("libbad_v1.so"));
    QVERIFY(QFile::copy(QStringLiteral(GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO), badV1Dst));

    const QString undersizedSo = QDir(userPlugins).filePath(QStringLiteral("libundersized.so"));
    QVERIFY(compileInlineC99Plugin(undersizedSo, QByteArrayLiteral(
        "#include \"gridlock/plugin_api.h\"\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
        "    const gridlock_host_api_t* h, gridlock_plugin_descriptor_t* d) {\n"
        "  (void)h;\n"
        "  d->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
        "  d->struct_size = 8u;\n"
        "  d->plugin_id_utf8 = \"org.gridlock.test.undersized\";\n"
        "  return GRIDLOCK_OK;\n"
        "}\n")));

    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QCOMPARE(mgr.discoverAndLoad(), 0);
    QCOMPARE(mgr.plugins().size(), 2);
    for (const auto& info : mgr.plugins()) {
      QVERIFY(!info.enabled);
      QVERIFY2(!info.errorMessage.isEmpty(), "Rejected v1.0 / undersized plugin must record diagnostic");
    }

    // 2. Copy valid v2.0 C99 test plugin -> loads, populates virtual buffer + extmarks + commands + keymaps + autocmds.
    QFile::remove(badV1Dst);
    QFile::remove(undersizedSo);
    const QString validDst = QDir(userPlugins).filePath(QStringLiteral("libdummy_v2.so"));
    QVERIFY(QFile::copy(QStringLiteral(GRIDLOCK_TEST_DUMMY_PLUGIN_SO), validDst));

    QStringList logs;
    QObject::connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
                     &coord, [&](const QString&, int, const QString& msg) { logs.append(msg); });

    QCOMPARE(mgr.discoverAndLoad(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(logs.contains(QStringLiteral("dummy_v2:deferred_tick")), 1000);

    auto* bridge = mgr.hostBridge();
    const uint64_t statusBuf = bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://mpi-status"));
    QVERIFY(statusBuf != GRIDLOCK_INVALID_BUF_ID);
    QCOMPARE(bridge->bufferStore()->lineCount(statusBuf), 3u);
    QCOMPARE(bridge->bufferStore()->extmarksInRange(statusBuf, 1u, 3u).size(), 1);
    QCOMPARE(bridge->commandRegistry()->commands().size(), 1);
    QCOMPARE(bridge->commandRegistry()->commands().first().commandId, QStringLiteral("mpi.inspect_ring"));

    // Emacs C-c m r and Vim <leader>mr dispatch through KeymapTrieEngine.
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("C-c")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("m")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::PendingPrefix);
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("r")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::Matched);
    QVERIFY(logs.contains(QStringLiteral("cmd:mpi.inspect_ring:calls=1:args=emacs")));

    // Ordered & vetoable BufWritePre from compiled C99 .so plugin: prio 10 vetoes "*veto_me*", prio 50 observes veto=1.
    QVERIFY(bridge->autocmdDispatcher()->dispatchBufferEvent(
        GRIDLOCK_AUTOCMD_BUF_WRITE_PRE, 1u, QStringLiteral("/tmp/veto_me.cpp"), 1u, 0u, true));
    QVERIFY(logs.contains(QStringLiteral("autocmd:prio50:veto=1")));

    // 3. Disabling/unloading plugin triggers IPluginSubsystem::onPluginUnloading across all subsystems & reclaims zero leaks.
    QVERIFY(mgr.setPluginEnabled(QStringLiteral("org.gridlock.test.dummy_v2"), false));
    QCOMPARE(bridge->liveAllocationCount(), 0);
    QCOMPARE(bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://mpi-status")), GRIDLOCK_INVALID_BUF_ID);
    QVERIFY(bridge->commandRegistry()->commands().isEmpty());
    QCOMPARE(bridge->keymapEngine()->feedKeyNotation(GRIDLOCK_KEYMAP_MODE_INSERT, 0u, QStringLiteral("C-c")).disposition,
             gridlock::core::plugins::KeyMatchDisposition::NoMatch);
    QVERIFY(!bridge->autocmdDispatcher()->dispatchBufferEvent(
        GRIDLOCK_AUTOCMD_BUF_WRITE_PRE, 1u, QStringLiteral("/tmp/veto_me.cpp"), 1u, 0u, true));
  }

  void testWorkspaceTrustGateTamperAndVerifierConformance() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());

    const QString wsPlugins = wsDir.filePath(QStringLiteral(".gridlock/plugins"));
    QVERIFY(QDir().mkpath(wsPlugins));
    const QString wsSo = QDir(wsPlugins).filePath(QStringLiteral("libws_dummy.so"));
    QVERIFY(QFile::copy(QStringLiteral(GRIDLOCK_TEST_DUMMY_PLUGIN_SO), wsSo));

    // Untrusted workspace binary MUST NOT execute ELF .init_array constructors before SHA-256 approval.
    const QString canaryPath = wsDir.filePath(QStringLiteral("ctor_canary.txt"));
    qputenv("GRIDLOCK_TEST_CTOR_MARKER_FILE", canaryPath.toUtf8());
    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QCOMPARE(mgr.discoverAndLoad(), 0);
    QVERIFY2(!QFileInfo::exists(canaryPath), "Untrusted workspace .so must never be dlopen'd prior to trust approval");

    // Approving trust loads the v2.0 plugin cleanly.
    QVERIFY(mgr.trustWorkspacePlugin(mgr.plugins().first().id));
    QVERIFY(QFileInfo::exists(canaryPath));
    qunsetenv("GRIDLOCK_TEST_CTOR_MARKER_FILE");

    // Sandboxed PluginVerifier passes valid v2.0 plugin, rejects v1.0 plugin, and catches unfreed alloc_bytes leaks.
    gridlock::core::plugins::PluginVerifyReport passRep;
    QVERIFY2(gridlock::core::plugins::PluginVerifier::verifyBinary(
                 QStringLiteral(GRIDLOCK_TEST_DUMMY_PLUGIN_SO), &passRep),
             qPrintable(passRep.formatSummary()));
    QCOMPARE(passRep.abiMajor, 2u);
    QCOMPARE(passRep.outstandingAllocCount, 0);

    gridlock::core::plugins::PluginVerifyReport badRep;
    QVERIFY(!gridlock::core::plugins::PluginVerifier::verifyBinary(
        QStringLiteral(GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO), &badRep));

    const QString leakSo = wsDir.filePath(QStringLiteral("libleak.so"));
    QVERIFY(compileInlineC99Plugin(leakSo, QByteArrayLiteral(
        "#include \"gridlock/plugin_api.h\"\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
        "    const gridlock_host_api_t* h, gridlock_plugin_descriptor_t* d) {\n"
        "  (void)h->core->alloc_bytes(h->host_ctx, 64u);\n"
        "  d->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
        "  d->struct_size = sizeof(gridlock_plugin_descriptor_t);\n"
        "  d->plugin_id_utf8 = \"org.gridlock.test.leak\";\n"
        "  d->plugin_name_utf8 = \"Leak Probe\";\n"
        "  d->plugin_version_utf8 = \"2.0.0\";\n"
        "  d->description_utf8 = \"Intentionally leaks 64 bytes\";\n"
        "  return GRIDLOCK_OK;\n"
        "}\n")));
    gridlock::core::plugins::PluginVerifyReport leakRep;
    QVERIFY(!gridlock::core::plugins::PluginVerifier::verifyBinary(leakSo, &leakRep));
    QCOMPARE(leakRep.outstandingBytes, size_t{64u});
  }

  void testInstallAndLoadLuaOnlyRemotePlugins() {
    auto runGit = [](const QString& workDir, const QStringList& args) -> bool {
      QProcess p;
      p.setWorkingDirectory(workDir);
      p.start(QStringLiteral("git"), args);
      return p.waitForFinished(15000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    };
    auto writeFile = [](const QString& path, const QByteArray& data) -> bool {
      QDir().mkpath(QFileInfo(path).absolutePath());
      QFile f(path);
      return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(data) == data.size();
    };
    auto runInstaller = [](gridlock::core::plugins::PluginInstaller& inst,
                           const QString& url,
                           const QString& targetDir) -> gridlock::core::plugins::PluginBuildResult {
      QSignalSpy spy(&inst, &gridlock::core::plugins::PluginInstaller::installFinished);
      const bool started = inst.startInstallFromGit(
          url, QString(), gridlock::core::plugins::PluginScope::UserGlobal,
          gridlock::core::plugins::GitForgeHost::CustomUrl, targetDir, false);
      if (started && spy.isEmpty()) (void)spy.wait(20000);
      if (spy.isEmpty()) return {};
      return spy.takeFirst().at(0).value<gridlock::core::plugins::PluginBuildResult>();
    };

    QTemporaryDir cfgDir;
    QTemporaryDir repoRoot;
    QVERIFY(cfgDir.isValid() && repoRoot.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    const QString pluginsDir = QDir(cfgDir.path()).filePath(QStringLiteral("plugins"));
    QVERIFY(QDir().mkpath(pluginsDir));

    // 1. Mock local Git repo containing ONLY init.lua + lua/helper.lua (zero C/C++ sources).
    const QString luaRepoDir = QDir(repoRoot.path()).filePath(QStringLiteral("lua_remote_demo"));
    QVERIFY(QDir().mkpath(luaRepoDir));
    QVERIFY(writeFile(QDir(luaRepoDir).filePath(QStringLiteral("lua/demo_helper.lua")),
                      QByteArrayLiteral("return { greeting = 'hello-from-remote-lua' }\n")));
    QVERIFY(writeFile(QDir(luaRepoDir).filePath(QStringLiteral("init.lua")),
                      QByteArrayLiteral(
                          "local helper = require('demo_helper')\n"
                          "gl.keymap.register_command('lua.remote.ping', 'Remote Ping', function()\n"
                          "  gl.api.log('info', helper.greeting)\n"
                          "end)\n")));
    QVERIFY(runGit(luaRepoDir, {QStringLiteral("init")}));
    QVERIFY(runGit(luaRepoDir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@test.local")}));
    QVERIFY(runGit(luaRepoDir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")}));
    QVERIFY(runGit(luaRepoDir, {QStringLiteral("add"), QStringLiteral(".")}));
    QVERIFY(runGit(luaRepoDir, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init lua plugin")}));

    // 1a. Install Lua-only Git repo while gridlock_lua is ABSENT: must succeed without invoking any C/C++ compiler
    //     and emit an actionable warning mentioning gridlock_lua.
    gridlock::core::plugins::PluginInstaller installer;
    const auto luaRes = runInstaller(installer, QStringLiteral("file://") + luaRepoDir, pluginsDir);
    QVERIFY2(luaRes.success, qPrintable(luaRes.fullCompilerLog));
    QVERIFY(!luaRes.fullCompilerLog.contains(QStringLiteral("gcc"), Qt::CaseInsensitive));
    QVERIFY(!luaRes.fullCompilerLog.contains(QStringLiteral("g++"), Qt::CaseInsensitive));
    QVERIFY(!luaRes.fullCompilerLog.contains(QStringLiteral("Compiling C"), Qt::CaseInsensitive));
    QVERIFY(QFileInfo::exists(QDir(pluginsDir).filePath(QStringLiteral("lua_remote_demo/init.lua"))));
    QVERIFY(QFileInfo::exists(QDir(pluginsDir).filePath(QStringLiteral("lua_remote_demo/lua/demo_helper.lua"))));
    const QString joinedWarn = luaRes.warnings.join(QLatin1Char('\n'));
    QVERIFY2(joinedWarn.contains(QStringLiteral("gridlock_lua"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("Expected actionable warning about missing gridlock_lua; got: ") + joinedWarn));

    // 2. Standalone raw .lua file URL (file:///.../raw_probe.lua) installs cleanly without git or C compiler.
    const QString rawLuaSrc = QDir(repoRoot.path()).filePath(QStringLiteral("raw_probe.lua"));
    QVERIFY(writeFile(rawLuaSrc, QByteArrayLiteral(
        "gl.keymap.register_command('lua.raw.ping', 'Raw Ping', function()\n"
        "  gl.api.log('info', 'hello-from-raw-lua')\n"
        "end)\n")));
    const auto rawRes = runInstaller(installer, QStringLiteral("file://") + rawLuaSrc, pluginsDir);
    QVERIFY2(rawRes.success, qPrintable(rawRes.fullCompilerLog));
    QVERIFY(!rawRes.fullCompilerLog.contains(QStringLiteral("gcc"), Qt::CaseInsensitive));
    QVERIFY(QFileInfo::exists(QDir(pluginsDir).filePath(QStringLiteral("raw_probe/init.lua"))));

    // 3. Hybrid repo (C99 source + Lua helper) still compiles its native .so normally.
    const QString hybridRepoDir = QDir(repoRoot.path()).filePath(QStringLiteral("hybrid_demo"));
    QVERIFY(QDir().mkpath(hybridRepoDir));
    QVERIFY(writeFile(QDir(hybridRepoDir).filePath(QStringLiteral("lua/extra.lua")),
                      QByteArrayLiteral("return { ok = true }\n")));
    QVERIFY(writeFile(QDir(hybridRepoDir).filePath(QStringLiteral("hybrid_plugin.c")),
                      QByteArrayLiteral(
                          "#include \"gridlock/plugin_api.h\"\n"
                          "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
                          "    const gridlock_host_api_t* h, gridlock_plugin_descriptor_t* d) {\n"
                          "  (void)h;\n"
                          "  d->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
                          "  d->struct_size = sizeof(gridlock_plugin_descriptor_t);\n"
                          "  d->plugin_id_utf8 = \"org.gridlock.test.hybrid_demo\";\n"
                          "  d->plugin_name_utf8 = \"Hybrid Demo\";\n"
                          "  d->plugin_version_utf8 = \"2.0.0\";\n"
                          "  d->description_utf8 = \"Hybrid C99 + Lua test plugin\";\n"
                          "  return GRIDLOCK_OK;\n"
                          "}\n")));
    QVERIFY(runGit(hybridRepoDir, {QStringLiteral("init")}));
    QVERIFY(runGit(hybridRepoDir, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@test.local")}));
    QVERIFY(runGit(hybridRepoDir, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")}));
    QVERIFY(runGit(hybridRepoDir, {QStringLiteral("add"), QStringLiteral(".")}));
    QVERIFY(runGit(hybridRepoDir, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init hybrid plugin")}));
    qputenv("GRIDLOCK_INCLUDE_DIR", QByteArrayLiteral(GRIDLOCK_TEST_INCLUDE_DIR));
    const auto hybridRes = runInstaller(installer, QStringLiteral("file://") + hybridRepoDir, pluginsDir);
    QVERIFY2(hybridRes.success, qPrintable(hybridRes.fullCompilerLog));
    QVERIFY(hybridRes.installedPath.endsWith(QStringLiteral(".so")));

#ifdef GRIDLOCK_LUA_PLUGIN_SO
    // 4. With libgridlock_lua.so present, PluginManager discovers and executes both installed Lua plugins!
    QVERIFY(QFile::copy(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO),
                        QDir(pluginsDir).filePath(QStringLiteral("libgridlock_lua.so"))));
    gridlock::GdbRankCoordinator coord;
    gridlock::core::plugins::PluginManager mgr(&coord);
    QStringList logs;
    connect(mgr.hostBridge(), &gridlock::core::plugins::PluginHostBridge::pluginLogReceived,
            this, [&](const QString&, int, const QString& msg) { logs.append(msg); });
    QVERIFY(mgr.discoverAndLoad() >= 1);
    QCOMPARE(mgr.hostBridge()->commandRegistry()->invokeCommand(QStringLiteral("lua.remote.ping"), QString()),
             GRIDLOCK_OK);
    QCOMPARE(mgr.hostBridge()->commandRegistry()->invokeCommand(QStringLiteral("lua.raw.ping"), QString()),
             GRIDLOCK_OK);
    QVERIFY(logs.contains(QStringLiteral("hello-from-remote-lua")));
    QVERIFY(logs.contains(QStringLiteral("hello-from-raw-lua")));
#endif
  }
};

QTEST_MAIN(TestPluginManager)
#include "test_plugin_manager.moc"
