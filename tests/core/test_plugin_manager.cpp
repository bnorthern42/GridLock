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
#include "../../src/core/plugins/PluginInstallerLua.hpp"
#include "../../src/core/plugins/PluginVerifier.hpp"
#include "../../src/core/plugins/autocmds/AutocmdDispatcher.hpp"
#include "../../src/core/plugins/buffers/BufferExtensionStore.hpp"
#include "../../src/core/plugins/core_api/CoreApiSubSystem.hpp"
#include "../../src/core/plugins/debugger/TypeVisualizerBridge.hpp"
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

  void testExampleSparseMatrixVizLoadInitRenderUnload() {
#ifndef GRIDLOCK_EXAMPLE_SPARSE_MATRIX_SO
    QSKIP("sparse_matrix_viz example plugin target not configured");
#else
    const QString soPath = QStringLiteral(GRIDLOCK_EXAMPLE_SPARSE_MATRIX_SO);
    if (!QFileInfo::exists(soPath)) {
      QSKIP("sparse_matrix_viz shared library not built");
    }

    // 1. Conformance verifier must pass with zero leaks and clean ABI v2.0 descriptor.
    gridlock::core::plugins::PluginVerifyReport rep;
    QVERIFY2(gridlock::core::plugins::PluginVerifier::verifyBinary(soPath, &rep),
             qPrintable(rep.formatSummary()));
    QCOMPARE(rep.pluginId, QStringLiteral("org.gridlock.examples.sparse_matrix_viz"));
    QCOMPARE(rep.abiMajor, 2u);
    QVERIFY(rep.registeredActionCount >= 1);
    QCOMPARE(rep.outstandingAllocCount, 0);
    QCOMPARE(rep.outstandingBytes, size_t{0u});

    // 2. Load into isolated PluginManager, evaluate type visualizer (normal + edge cases), and render summary buffer.
    gridlock::GdbRankCoordinator coord;
    coord.initializeMockSession(2);
    gridlock::core::plugins::PluginManager mgr(&coord);
    QVERIFY2(mgr.loadPluginFromPath(soPath), "sparse_matrix_viz must load via PluginManager");

    auto* bridge = mgr.hostBridge();
    QVERIFY(bridge != nullptr && bridge->typeVisualizerBridge()->hasVisualizers());

    // 2a. Command before any matrix evaluation renders empty-history guidance cleanly.
    QCOMPARE(bridge->commandRegistry()->invokeCommand(QStringLiteral("viz.matrix_summary")), GRIDLOCK_OK);
    const uint64_t bufId = bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://matrix-summary"));
    QVERIFY(bufId != GRIDLOCK_INVALID_BUF_ID);
    QVERIFY(bridge->bufferStore()->isVirtualBuffer(bufId));
    QVERIFY(bridge->bufferStore()->isReadOnlyBuffer(bufId));
    QVERIFY(bridge->bufferStore()->fullText(bufId).contains(QStringLiteral("No sparse matrices inspected yet")));

    // 2b. Format standard SparseMatrix, square fallback (height/nonzeros), and zero-dimension guard.
    const auto visNormal = bridge->typeVisualizerBridge()->evaluate(
        0, QStringLiteral("A"), QStringLiteral("A"),
        QStringLiteral("mfem::SparseMatrix"), QStringLiteral("{rows = 200, cols = 100, nnz = 500}"));
    QVERIFY(visNormal.matched);
    QCOMPARE(visNormal.summary, QStringLiteral("200 x 100, nnz=500"));
    QCOMPARE(visNormal.children.size(), 4);
    QCOMPARE(visNormal.children.at(3).name, QStringLiteral("density"));
    QCOMPARE(visNormal.children.at(3).value, QStringLiteral("2.50%"));

    const auto visSquare = bridge->typeVisualizerBridge()->evaluate(
        1, QStringLiteral("B"), QStringLiteral("B"),
        QStringLiteral("CSRMatrix"), QStringLiteral("{height: 10, nonzeros: 25}"));
    QVERIFY(visSquare.matched);
    QCOMPARE(visSquare.summary, QStringLiteral("10 x 10, nnz=25"));
    QCOMPARE(visSquare.children.at(3).value, QStringLiteral("25.00%"));

    const auto visZero = bridge->typeVisualizerBridge()->evaluate(
        0, QStringLiteral("Z"), QStringLiteral("Z"),
        QStringLiteral("Eigen::SparseMatrix"), QStringLiteral("{rows = 0, cols = 0, nnz = 0}"));
    QVERIFY(visZero.matched);
    QCOMPARE(visZero.summary, QStringLiteral("0 x 0, nnz=0"));
    QCOMPARE(visZero.children.at(3).value, QStringLiteral("0.00%"));

    // 2c. Re-invoke summary command and confirm rendered virtual buffer + extmark metadata.
    QCOMPARE(bridge->commandRegistry()->invokeCommand(QStringLiteral("viz.matrix_summary")), GRIDLOCK_OK);
    const QString rendered = bridge->bufferStore()->fullText(bufId);
    QVERIFY2(rendered.contains(QStringLiteral("Rank 0 | A (mfem::SparseMatrix): 200 x 100, nnz=500 (density=2.50%)")),
             qPrintable(rendered));
    QVERIFY2(rendered.contains(QStringLiteral("Rank 1 | B (CSRMatrix): 10 x 10, nnz=25 (density=25.00%)")),
             qPrintable(rendered));
    const auto exts = bridge->bufferStore()->extmarksInRange(bufId, 1u, 3u);
    QCOMPARE(exts.size(), 1);
    QCOMPARE(exts.first().signText, QStringLiteral("MX"));
    QCOMPARE(exts.first().virtText, QStringLiteral("[C99 ABI v2.0]"));

    // 3. Unload cleanly: virtual buffer, command, visualizer, and heap allocations must all be reclaimed.
    QVERIFY(mgr.setPluginEnabled(QStringLiteral("org.gridlock.examples.sparse_matrix_viz"), false));
    QCOMPARE(bridge->liveAllocationCount(), 0);
    QCOMPARE(bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://matrix-summary")), GRIDLOCK_INVALID_BUF_ID);
    QVERIFY(bridge->commandRegistry()->commands().isEmpty());
    QVERIFY(!bridge->typeVisualizerBridge()->hasVisualizers());
#endif
  }

  void testPluginVerifierAndInstallerLuaSecurityNegativeCases() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    // 1. PluginVerifier negative security cases: missing file, directory, world-writable .so,
    //    tampered/truncated ELF bytes, missing init symbol, and malformed descriptor fields.
    {
      gridlock::core::plugins::PluginVerifyReport rep;
      QVERIFY(!gridlock::core::plugins::PluginVerifier::verifyBinary(tmp.filePath(QStringLiteral("missing.so")), &rep));
      QVERIFY(!rep.passed && !rep.errors.isEmpty());

      QVERIFY(!gridlock::core::plugins::PluginVerifier::verifyBinary(tmp.path(), &rep));
      QVERIFY(!rep.passed);

      // World-writable shared library must be rejected prior to dlopen.
      const QString wwSo = tmp.filePath(QStringLiteral("libworld_writable.so"));
      QVERIFY(QFile::copy(QStringLiteral(GRIDLOCK_TEST_DUMMY_PLUGIN_SO), wwSo));
      QVERIFY(QFile::setPermissions(
          wwSo, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                    QFileDevice::ReadGroup | QFileDevice::ReadOther | QFileDevice::WriteOther));
      QVERIFY(!gridlock::core::plugins::PluginVerifier::verifyBinary(wwSo, &rep));
      QVERIFY2(rep.errors.join(QLatin1Char('\n')).contains(QStringLiteral("world-writable"), Qt::CaseInsensitive),
               qPrintable(rep.formatSummary()));

      // Tampered ELF header (corrupted magic) and crafted ELF64 with out-of-bounds e_shoff/e_shnum.
      const QString badMagicSo = tmp.filePath(QStringLiteral("libbad_magic.so"));
      {
        QFile f(badMagicSo);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("NOT_AN_ELF_BINARY_PAYLOAD_0123456789");
      }
      QVERIFY(QFile::setPermissions(badMagicSo, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
      QVERIFY(!gridlock::core::plugins::PluginVerifier::verifyBinary(badMagicSo, &rep));
      QVERIFY(!rep.errors.isEmpty());

      const QString tamperedElfSo = tmp.filePath(QStringLiteral("libtampered_elf.so"));
      {
        QByteArray elfBytes(128, '\0');
        elfBytes[0] = 0x7f;
        elfBytes[1] = 'E';
        elfBytes[2] = 'L';
        elfBytes[3] = 'F';
        elfBytes[4] = 2;     // ELFCLASS64
        elfBytes[5] = 1;     // ELFDATA2LSB
        elfBytes[40] = 0x7f; // e_shoff beyond file length
        elfBytes[41] = 0x7f;
        elfBytes[58] = 64;   // e_shentsize
        elfBytes[60] = 0x10; // e_shnum
        QFile f(tamperedElfSo);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(elfBytes);
      }
      QVERIFY(QFile::setPermissions(tamperedElfSo, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
      QVERIFY(!gridlock::core::plugins::PluginVerifier::verifyBinary(tamperedElfSo, &rep));
      QVERIFY(!rep.errors.isEmpty());

      // Valid ELF .so missing gridlock_plugin_init symbol.
      const QString noInitSo = tmp.filePath(QStringLiteral("libno_init.so"));
      QVERIFY(compileInlineC99Plugin(noInitSo, QByteArrayLiteral("int dummy_helper(void) { return 7; }\n")));
      QVERIFY(!gridlock::core::plugins::PluginVerifier::verifyBinary(noInitSo, &rep));
      QVERIFY2(rep.errors.join(QLatin1Char('\n')).contains(QStringLiteral("gridlock_plugin_init")),
               qPrintable(rep.formatSummary()));

      // Malformed descriptor fields: empty plugin_id, whitespace-only name, control char in version, non-zero reserved_flags.
      const QString badDescSo = tmp.filePath(QStringLiteral("libbad_desc.so"));
      QVERIFY(compileInlineC99Plugin(badDescSo, QByteArrayLiteral(
          "#include \"gridlock/plugin_api.h\"\n"
          "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
          "    const gridlock_host_api_t* h, gridlock_plugin_descriptor_t* d) {\n"
          "  (void)h;\n"
          "  d->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
          "  d->struct_size = sizeof(gridlock_plugin_descriptor_t);\n"
          "  d->reserved_flags = 1u;\n"
          "  d->plugin_id_utf8 = \"\";\n"
          "  d->plugin_name_utf8 = \"   \";\n"
          "  d->plugin_version_utf8 = \"1.0\\x07\";\n"
          "  return GRIDLOCK_OK;\n"
          "}\n")));
      QVERIFY(!gridlock::core::plugins::PluginVerifier::verifyBinary(badDescSo, &rep));
      const QString descErrs = rep.errors.join(QLatin1Char('\n'));
      QVERIFY2(descErrs.contains(QStringLiteral("reserved_flags")), qPrintable(descErrs));
      QVERIFY2(descErrs.contains(QStringLiteral("plugin_id_utf8")), qPrintable(descErrs));
      QVERIFY2(descErrs.contains(QStringLiteral("plugin_name_utf8")), qPrintable(descErrs));
      QVERIFY2(descErrs.contains(QStringLiteral("control characters")), qPrintable(descErrs));
    }

    // 2. PluginInstallerLua negative security cases: invalid URLs, missing entrypoints,
    //    path traversal slug sanitization, and symlink escape blocking.
    {
      using namespace gridlock::core::plugins;
      QVERIFY(isRawLuaFileUrl(QStringLiteral("https://example.org/tools/probe.lua")));
      QVERIFY(isRawLuaFileUrl(QStringLiteral("file:///tmp/probe.LUA")));
      QVERIFY(!isRawLuaFileUrl(QStringLiteral("http://example.org/insecure.lua")));
      QVERIFY(!isRawLuaFileUrl(QStringLiteral("https://example.org/not_lua.so")));
      QVERIFY(!isRawLuaFileUrl(QStringLiteral("ftp://example.org/probe.lua")));

      const QString destPlugins = tmp.filePath(QStringLiteral("installed_plugins"));
      QVERIFY(QDir().mkpath(destPlugins));

      // Non-existent source directory and directory with zero Lua files.
      QString initOut, shaOut, errOut;
      QVERIFY(!installLuaPluginDirectory(tmp.filePath(QStringLiteral("no_such_dir")),
                                         destPlugins, QStringLiteral("bad"), &initOut, &shaOut, &errOut));
      QVERIFY(!errOut.isEmpty());

      const QString emptyDir = tmp.filePath(QStringLiteral("no_lua_dir"));
      QVERIFY(QDir().mkpath(emptyDir));
      {
        QFile f(QDir(emptyDir).filePath(QStringLiteral("README.md")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("not a lua plugin\n");
      }
      QVERIFY(!isLuaOnlyPluginDirectory(emptyDir));
      QVERIFY(!installLuaPluginDirectory(emptyDir, destPlugins, QStringLiteral("empty"), &initOut, &shaOut, &errOut));
      QVERIFY(!errOut.isEmpty());

      // Symlink escape + .git skip + path traversal slug sanitization.
      const QString outsideSecret = tmp.filePath(QStringLiteral("outside_secret.txt"));
      {
        QFile sf(outsideSecret);
        QVERIFY(sf.open(QIODevice::WriteOnly));
        sf.write("TOP_SECRET_DO_NOT_COPY\n");
      }
      const QString sneakySrc = tmp.filePath(QStringLiteral("sneaky_lua_src"));
      QVERIFY(QDir().mkpath(QDir(sneakySrc).filePath(QStringLiteral(".git"))));
      {
        QFile initF(QDir(sneakySrc).filePath(QStringLiteral("single_entry.lua")));
        QVERIFY(initF.open(QIODevice::WriteOnly));
        initF.write("return true\n");
        QFile gitF(QDir(sneakySrc).filePath(QStringLiteral(".git/config")));
        QVERIFY(gitF.open(QIODevice::WriteOnly));
        gitF.write("[core]\n");
      }
      QVERIFY(QFile::link(outsideSecret, QDir(sneakySrc).filePath(QStringLiteral("leak_link.lua"))));

      QVERIFY(installLuaPluginDirectory(sneakySrc, destPlugins, QStringLiteral("../../escape_slug"),
                                        &initOut, &shaOut, &errOut));
      const QString canonDest = QFileInfo(destPlugins).canonicalFilePath();
      QVERIFY2(initOut.startsWith(canonDest + QLatin1Char('/')),
               qPrintable(QStringLiteral("Traversal slug escaped dest dir: ") + initOut));
      QVERIFY(!QFileInfo::exists(tmp.filePath(QStringLiteral("escape_slug/init.lua"))));
      QCOMPARE(shaOut.size(), 64);
      const QString installedDir = QFileInfo(initOut).absolutePath();
      QVERIFY2(!QFileInfo::exists(QDir(installedDir).filePath(QStringLiteral("leak_link.lua"))),
               "Symlink pointing outside sourceDir must never be copied");
      QVERIFY2(!QFileInfo::exists(QDir(installedDir).filePath(QStringLiteral(".git/config"))),
               ".git metadata must never be copied");

      // installRawLuaFile must reject missing file, directory, and symlink targets.
      QVERIFY(!installRawLuaFile(tmp.filePath(QStringLiteral("missing.lua")),
                                 destPlugins, QStringLiteral("m"), &initOut, &shaOut, &errOut));
      QVERIFY(!installRawLuaFile(sneakySrc, destPlugins, QStringLiteral("d"), &initOut, &shaOut, &errOut));
      QVERIFY(!installRawLuaFile(QDir(sneakySrc).filePath(QStringLiteral("leak_link.lua")),
                                 destPlugins, QStringLiteral("sym"), &initOut, &shaOut, &errOut));
    }

    // 3. PluginManifest & Git ref negative validation (missing/invalid manifest fields & traversal/injection).
    {
      using namespace gridlock::core::plugins;
      QVector<PluginManifestEntry> entries;
      QString err;
      QVERIFY(!PluginManifest::parseManifestToml(
          QStringLiteral("[[plugins]]\nbuild = \"auto\"\n"), &entries, &err));
      QVERIFY(!err.isEmpty());

      QVERIFY(!PluginManifest::parseManifestToml(
          QStringLiteral("[[plugins]]\nrepo = \"owner/valid\"\nbuild = \"bazel\"\n"), &entries, &err));
      QVERIFY(!err.isEmpty());

      QVERIFY(!PluginManifest::normalizeGitUrl(
          QStringLiteral("--upload-pack=sh"), GitForgeHost::GitHub, nullptr, nullptr, &err));
      QVERIFY(!PluginManifest::normalizeGitUrl(
          QStringLiteral("https://github.com/org/../../etc/passwd"), GitForgeHost::GitHub, nullptr, nullptr, &err));
      QVERIFY(!PluginInstaller::validateGitRef(QStringLiteral("-evil-flag"), &err));
      QVERIFY(!PluginInstaller::validateGitRef(QStringLiteral("main..HEAD"), &err));
      QVERIFY(!PluginInstaller::validateGitRef(QStringLiteral("refs/heads/main.lock"), &err));
      QVERIFY(!PluginInstaller::validateGitRef(QStringLiteral("HEAD@{1}"), &err));
      QVERIFY(!PluginInstaller::validateGitRef(QStringLiteral("bad ref with spaces"), &err));
    }
  }

  void testUserGlobalLockfileSha256EnforcementAndProvenance() {
    using namespace gridlock::core::plugins;

    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QTemporaryDir srcDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid() && srcDir.isValid());

    const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::instance().loadConfig();
    gridlock::core::ConfigManager::instance().setWorkspace(wsDir.path());
    gridlock::core::ConfigManager::instance().setDisabledPluginIds({});
    gridlock::core::ConfigManager::instance().setWorkspaceDisabledPluginIds({});

    auto restoreEnv = qScopeGuard([&]() {
      qunsetenv("GRIDLOCK_TEST_CTOR_MARKER_FILE");
      qunsetenv("GRIDLOCK_TEST_INIT_MARKER_FILE");
      if (hadCfgEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfgEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::instance().loadConfig();
      gridlock::core::ConfigManager::instance().setWorkspace(prevWs);
    });

    const QString userPlugins = cfgDir.filePath(QStringLiteral("plugins"));
    QVERIFY(QDir().mkpath(userPlugins));

    const QString builtCanarySo = srcDir.filePath(QStringLiteral("libuser_locked.so"));
    QVERIFY(compileInlineC99Plugin(builtCanarySo, QByteArrayLiteral(
        "#include <stdio.h>\n"
        "#include <stdlib.h>\n"
        "#include \"gridlock/plugin_api.h\"\n"
        "static void write_marker(const char* env_key) {\n"
        "  const char* p = getenv(env_key);\n"
        "  if (p && p[0]) { FILE* f = fopen(p, \"wb\"); if (f) { fputs(\"ran\", f); fclose(f); } }\n"
        "}\n"
        "__attribute__((constructor)) static void canary_ctor(void) {\n"
        "  write_marker(\"GRIDLOCK_TEST_CTOR_MARKER_FILE\");\n"
        "}\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
        "    const gridlock_host_api_t* h, gridlock_plugin_descriptor_t* d) {\n"
        "  (void)h;\n"
        "  write_marker(\"GRIDLOCK_TEST_INIT_MARKER_FILE\");\n"
        "  d->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
        "  d->struct_size = sizeof(gridlock_plugin_descriptor_t);\n"
        "  d->plugin_id_utf8 = \"org.gridlock.test.user_locked\";\n"
        "  d->plugin_name_utf8 = \"User Locked Canary\";\n"
        "  d->plugin_version_utf8 = \"2.1.0\";\n"
        "  d->description_utf8 = \"Canary plugin for UserGlobal SHA-256 lock enforcement\";\n"
        "  return GRIDLOCK_OK;\n"
        "}\n")));

    const QString installedSo = QDir(userPlugins).filePath(QStringLiteral("libuser_locked.so"));
    QVERIFY(QFile::copy(builtCanarySo, installedSo));
    const QString goodSha = PluginManifest::computeFileSha256Hex(installedSo);
    QCOMPARE(goodSha.size(), 64);

    const QString ctorMarker = wsDir.filePath(QStringLiteral("user_ctor_canary.txt"));
    const QString initMarker = wsDir.filePath(QStringLiteral("user_init_canary.txt"));
    qputenv("GRIDLOCK_TEST_CTOR_MARKER_FILE", ctorMarker.toUtf8());
    qputenv("GRIDLOCK_TEST_INIT_MARKER_FILE", initMarker.toUtf8());
    auto clearMarkers = [&]() {
      QFile::remove(ctorMarker);
      QFile::remove(initMarker);
    };
    auto writeTextFile = [](const QString& path, const QByteArray& content) -> bool {
      QFile f(path);
      return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(content) == content.size();
    };

    const QString lockPath = PluginManifest::userLockFilePath();
    const QString manifestPath = PluginManifest::userManifestPath();
    const QString lockedRepo = QStringLiteral("https://github.com/example/user_locked.git");
    const QString lockedCommit = QStringLiteral("0123456789abcdef0123456789abcdef01234567");
    const QString lockedRef = QStringLiteral("v1.0.0");

    auto writeLockEntry = [&](const QString& shaText) -> bool {
      const QString body = QStringLiteral(
          "[[plugins]]\n"
          "repo = \"%1\"\n"
          "scope = \"global\"\n"
          "ref = \"%2\"\n"
          "commit_sha = \"%3\"\n"
          "binary_name = \"libuser_locked.so\"\n"
          "binary_sha256 = \"%4\"\n")
                               .arg(lockedRepo, lockedRef, lockedCommit, shaText);
      return writeTextFile(lockPath, body.toUtf8());
    };

    gridlock::GdbRankCoordinator coord;
    PluginManager mgr(&coord);

    // 1. Valid UserGlobal binary with matching binary_sha256 (case-insensitive hex) loads and gets verified provenance.
    QVERIFY(writeLockEntry(goodSha.toUpper()));
    clearMarkers();
    QCOMPARE(mgr.discoverAndLoad(), 1);
    QVERIFY(QFileInfo::exists(ctorMarker));
    QVERIFY(QFileInfo::exists(initMarker));
    QCOMPARE(mgr.plugins().size(), 1);
    QVERIFY(mgr.plugins().first().trusted);
    QVERIFY(mgr.plugins().first().enabled);
    QVERIFY(mgr.plugins().first().errorMessage.isEmpty());
    QCOMPARE(mgr.plugins().first().gitCommitSha, lockedCommit);
    QCOMPARE(mgr.plugins().first().gitCommitShort, lockedCommit.left(7));
    QCOMPARE(mgr.plugins().first().gitRepo, lockedRepo);
    QCOMPARE(mgr.plugins().first().gitRef, lockedRef);
    mgr.unloadAll();

    // 2. Tampered UserGlobal binary (same binaryName & path, 1 appended byte -> valid ELF, different SHA-256):
    //    MUST be refused BEFORE dlopen() (neither constructor nor gridlock_plugin_init runs),
    //    and MUST NOT inherit verified provenance from the locked entry.
    {
      QFile tf(installedSo);
      QVERIFY(tf.open(QIODevice::Append));
      QCOMPARE(tf.write("\0", 1), qint64{1});
    }
    const QString tamperedSha = PluginManifest::computeFileSha256Hex(installedSo);
    QVERIFY(!tamperedSha.isEmpty() && tamperedSha != goodSha);

    clearMarkers();
    QCOMPARE(mgr.discoverAndLoad(), 0);
    QVERIFY2(!QFileInfo::exists(ctorMarker),
             "Tampered UserGlobal binary must NEVER run ELF .init_array constructor (dlopen)");
    QVERIFY2(!QFileInfo::exists(initMarker),
             "Tampered UserGlobal binary must NEVER execute gridlock_plugin_init");
    QCOMPARE(mgr.plugins().size(), 1);
    const LoadedPluginInfo tamperedInfo = mgr.plugins().first();
    QVERIFY(!tamperedInfo.enabled);
    QVERIFY(!tamperedInfo.trusted);
    QVERIFY2(tamperedInfo.errorMessage.contains(goodSha.left(12), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("Expected error to include locked SHA prefix; got: ") + tamperedInfo.errorMessage));
    QVERIFY2(tamperedInfo.errorMessage.contains(tamperedSha.left(12), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("Expected error to include actual SHA prefix; got: ") + tamperedInfo.errorMessage));
    QVERIFY2(tamperedInfo.errorMessage.contains(QStringLiteral("plugins-lock.toml")),
             qPrintable(QStringLiteral("Expected error to name lockfile; got: ") + tamperedInfo.errorMessage));
    QVERIFY2(tamperedInfo.gitCommitSha.isEmpty() && tamperedInfo.gitRepo.isEmpty() && tamperedInfo.gitRef.isEmpty(),
             "Tampered binary sharing binaryName must NOT inherit locked provenance");

    // Direct loadPluginFromPath() on the same tampered UserGlobal path must also refuse prior to dlopen().
    clearMarkers();
    QVERIFY(!mgr.loadPluginFromPath(installedSo));
    QVERIFY(!QFileInfo::exists(ctorMarker));
    QVERIFY(!QFileInfo::exists(initMarker));

    // Spoofed external binary sharing the same binaryName ("libuser_locked.so") with different SHA-256:
    // resolveInfoProvenance() must NOT attach locked provenance via binaryName fallback.
    const QString externalSpoofDir = srcDir.filePath(QStringLiteral("spoof_ext"));
    QVERIFY(QDir().mkpath(externalSpoofDir));
    const QString externalSpoofSo = QDir(externalSpoofDir).filePath(QStringLiteral("libuser_locked.so"));
    QVERIFY(QFile::copy(installedSo, externalSpoofSo));
    mgr.unloadAll();
    clearMarkers();
    QVERIFY(mgr.loadPluginFromPath(externalSpoofSo));
    QCOMPARE(mgr.plugins().size(), 1);
    QVERIFY2(mgr.plugins().first().gitCommitSha.isEmpty(),
             "Spoofed binary sharing binaryName must NOT receive locked gitCommitSha");
    QVERIFY2(mgr.plugins().first().gitRepo.isEmpty(),
             "Spoofed binary sharing binaryName must NOT receive locked gitRepo");
    QVERIFY2(mgr.plugins().first().gitRef.isEmpty(),
             "Spoofed binary sharing binaryName must NOT receive locked gitRef");
    mgr.unloadAll();

    // Restore original untampered binary for empty/malformed/absent lockfile cases.
    QFile::remove(installedSo);
    QVERIFY(QFile::copy(builtCanarySo, installedSo));

    // 3a. Empty binary_sha256 in plugins-lock.toml -> fail closed BEFORE dlopen().
    QVERIFY(writeLockEntry(QString()));
    clearMarkers();
    QCOMPARE(mgr.discoverAndLoad(), 0);
    QVERIFY(!QFileInfo::exists(ctorMarker));
    QVERIFY(!QFileInfo::exists(initMarker));
    QCOMPARE(mgr.plugins().size(), 1);
    QVERIFY(!mgr.plugins().first().trusted);
    QVERIFY(!mgr.plugins().first().errorMessage.isEmpty());
    QVERIFY(mgr.plugins().first().gitRepo.isEmpty());
    QVERIFY(mgr.plugins().first().gitCommitSha.isEmpty());

    // 3b. Malformed binary_sha256 (not 64 hex chars) -> fail closed BEFORE dlopen().
    QVERIFY(writeLockEntry(QStringLiteral("deadbeef_not_64_hex")));
    clearMarkers();
    QCOMPARE(mgr.discoverAndLoad(), 0);
    QVERIFY(!QFileInfo::exists(ctorMarker));
    QVERIFY(!QFileInfo::exists(initMarker));
    QCOMPARE(mgr.plugins().size(), 1);
    QVERIFY(!mgr.plugins().first().trusted);
    QVERIFY(!mgr.plugins().first().errorMessage.isEmpty());
    QVERIFY(mgr.plugins().first().gitRepo.isEmpty());

    // 3c. Corrupt/unparseable plugins-lock.toml -> fail closed BEFORE dlopen().
    QVERIFY(writeTextFile(lockPath, QByteArrayLiteral("[[plugins]\nrepo = \"broken\n")));
    clearMarkers();
    QCOMPARE(mgr.discoverAndLoad(), 0);
    QVERIFY(!QFileInfo::exists(ctorMarker));
    QVERIFY(!QFileInfo::exists(initMarker));
    QCOMPARE(mgr.plugins().size(), 1);
    QVERIFY(!mgr.plugins().first().trusted);
    QVERIFY(!mgr.plugins().first().errorMessage.isEmpty());

    // 4a. Absent plugins-lock.toml entry for a manifest-tracked UserGlobal plugin -> fail closed BEFORE dlopen().
    QFile::remove(lockPath);
    QVERIFY(writeTextFile(manifestPath,
                          QStringLiteral("[[plugins]]\nrepo = \"%1\"\nref = \"%2\"\n")
                              .arg(lockedRepo, lockedRef)
                              .toUtf8()));
    clearMarkers();
    QCOMPARE(mgr.discoverAndLoad(), 0);
    QVERIFY2(!QFileInfo::exists(ctorMarker),
             "Manifest-tracked UserGlobal binary missing lockfile entry must NEVER dlopen()");
    QVERIFY2(!QFileInfo::exists(initMarker),
             "Manifest-tracked UserGlobal binary missing lockfile entry must NEVER run gridlock_plugin_init");
    QCOMPARE(mgr.plugins().size(), 1);
    QVERIFY(!mgr.plugins().first().trusted);
    QVERIFY(!mgr.plugins().first().errorMessage.isEmpty());
    QVERIFY(mgr.plugins().first().gitRepo.isEmpty());
    QVERIFY(mgr.plugins().first().gitCommitSha.isEmpty());

    // 4b. Unmanaged local manually-placed binary (absent from both plugins.toml and plugins-lock.toml):
    //     loads cleanly per documented manual-placement contract with empty Git provenance.
    QFile::remove(manifestPath);
    QFile::remove(lockPath);
    clearMarkers();
    QCOMPARE(mgr.discoverAndLoad(), 1);
    QVERIFY(QFileInfo::exists(ctorMarker));
    QVERIFY(QFileInfo::exists(initMarker));
    QCOMPARE(mgr.plugins().size(), 1);
    QVERIFY(mgr.plugins().first().trusted);
    QVERIFY(mgr.plugins().first().gitRepo.isEmpty());
    QVERIFY(mgr.plugins().first().gitCommitSha.isEmpty());
    mgr.unloadAll();
  }
};

QTEST_MAIN(TestPluginManager)
#include "test_plugin_manager.moc"
