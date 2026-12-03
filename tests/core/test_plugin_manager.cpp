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
};

QTEST_MAIN(TestPluginManager)
#include "test_plugin_manager.moc"
