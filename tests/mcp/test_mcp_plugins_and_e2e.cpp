/**
 * @file test_mcp_plugins_and_e2e.cpp
 * @brief End-to-end live tutorial `--mcp-stdio` self-audit and C99/Lua plugin MCP bridge tests
 *        for GridLock's Model Context Protocol (MCP) JSON-RPC 2.0 server.
 */

#include <QtTest>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "McpTestHelpers.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/mcp/McpPluginBridge.hpp"
#include "core/mcp/McpServerHost.hpp"
#include "core/mcp/McpToolRegistry.hpp"
#include "core/plugins/loader/PluginManager.hpp"

using namespace gridlock::core::mcp;
using gridlock::mcp_test::makeReq;

class TestMcpPluginsAndE2e : public QObject {
  Q_OBJECT

 private slots:
  void testC99PluginMcpBridgeRecompileAndListLoadedPlugins();
  void testLuaPluginMcpBindingsAndWatchdog();
  void testLiveTutorialStdioSelfAudit();
};

void TestMcpPluginsAndE2e::testLiveTutorialStdioSelfAudit() {
  const QString gridlockBin = QStringLiteral(GRIDLOCK_BIN_PATH);
  const QString sourceDir = QStringLiteral(GRIDLOCK_SOURCE_DIR);
  QVERIFY2(QFileInfo::exists(gridlockBin), qPrintable(QStringLiteral("Missing gridlock binary: %1").arg(gridlockBin)));

  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());

  const QString mpicxx = QStandardPaths::findExecutable(QStringLiteral("mpicxx"));
  const QString gxx = QStandardPaths::findExecutable(QStringLiteral("g++"));
  const QString gdb = QStandardPaths::findExecutable(QStringLiteral("gdb"));
  if (gdb.isEmpty() || (mpicxx.isEmpty() && gxx.isEmpty())) {
    QSKIP("Skipping live tutorial MCP self-audit: gdb or compiler unavailable in environment.");
  }

  const bool useMpi = !mpicxx.isEmpty();
  const QString srcFile = useMpi ? QDir(sourceDir).filePath(QStringLiteral("tutorial/collective_mismatch.cpp"))
                                 : QDir(sourceDir).filePath(QStringLiteral("tutorial/register_demo.cpp"));
  QVERIFY2(QFileInfo::exists(srcFile), qPrintable(srcFile));
  const QString binPath = tmpDir.filePath(useMpi ? QStringLiteral("collective_mismatch_audit")
                                                 : QStringLiteral("register_demo_audit"));
  {
    QProcess comp;
    comp.start(useMpi ? mpicxx : gxx, {QStringLiteral("-g"), QStringLiteral("-O0"), srcFile,
                                       QStringLiteral("-o"), binPath});
    QVERIFY2(comp.waitForFinished(30000), "Failed to compile tutorial target");
    QCOMPARE(comp.exitCode(), 0);
  }

  QProcess mcpProc;
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
  env.insert(QStringLiteral("GRIDLOCK_TEST_CONFIG_DIR"), tmpDir.filePath(QStringLiteral("cfg")));
  env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT"), QStringLiteral("1"));
  env.insert(QStringLiteral("OMPI_ALLOW_RUN_AS_ROOT_CONFIRM"), QStringLiteral("1"));
  mcpProc.setProcessEnvironment(env);

  QStringList args = {QStringLiteral("--mcp-stdio"),
                      QStringLiteral("--target"), binPath,
                      QStringLiteral("--ranks"), useMpi ? QStringLiteral("2") : QStringLiteral("1")};
  mcpProc.start(gridlockBin, args);
  QVERIFY2(mcpProc.waitForStarted(5000), qPrintable(mcpProc.errorString()));

  QByteArray stdoutBuf;
  auto sendAndRecv = [&](const QJsonObject& req, int timeoutMs = 6000) -> QJsonObject {
    const QByteArray line = QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n';
    mcpProc.write(line);
    mcpProc.waitForBytesWritten(2000);
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
      if (const int nl = stdoutBuf.indexOf('\n'); nl >= 0) {
        const QByteArray raw = stdoutBuf.left(nl).trimmed();
        stdoutBuf.remove(0, nl + 1);
        if (!raw.isEmpty()) {
          return QJsonDocument::fromJson(raw).object();
        }
      }
      if (mcpProc.waitForReadyRead(100)) {
        stdoutBuf.append(mcpProc.readAllStandardOutput());
      }
    }
    return {};
  };

  // 1. Handshake + stateless discovery.
  const QJsonObject initResp = sendAndRecv(makeReq(1, QStringLiteral("initialize")));
  QCOMPARE(initResp.value(QStringLiteral("id")).toInt(), 1);
  QVERIFY(initResp.contains(QStringLiteral("result")));

  mcpProc.write(QJsonDocument(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("method"), QStringLiteral("notifications/initialized")},
  }).toJson(QJsonDocument::Compact) + '\n');

  const QJsonObject discResp = sendAndRecv(makeReq(2, QStringLiteral("server/discover")));
  QCOMPARE(discResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("accessMode")).toString(),
           QStringLiteral("read_only"));

  // 2. Verify read-only mode blocks step_execution on the live server.
  const QJsonObject stepDenied = sendAndRecv(makeReq(
      3, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("step_execution")},
                  {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("action"), QStringLiteral("pause")}}}}));
  QCOMPARE(stepDenied.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
           ErrorCode::kPermissionDenied);

  // 3. Query live session status, MPI diagnostics, OpenMP state, and gridlock://diagnostics/report.
  QJsonObject statusData;
  QJsonObject mpiData;
  QJsonObject reportData;
  QElapsedTimer pollTimer;
  pollTimer.start();
  int reqId = 10;
  while (pollTimer.elapsed() < 5000) {
    const QJsonObject stResp = sendAndRecv(makeReq(
        reqId++, QStringLiteral("tools/call"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("get_session_status")}}));
    statusData = stResp.value(QStringLiteral("result")).toObject()
                     .value(QStringLiteral("structuredContent")).toObject();

    const QJsonObject mpiResp = sendAndRecv(makeReq(
        reqId++, QStringLiteral("tools/call"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("get_mpi_diagnostics")}}));
    mpiData = mpiResp.value(QStringLiteral("result")).toObject()
                  .value(QStringLiteral("structuredContent")).toObject();

    const QJsonObject repResp = sendAndRecv(makeReq(
        reqId++, QStringLiteral("resources/read"),
        QJsonObject{{QStringLiteral("uri"), QStringLiteral("gridlock://diagnostics/report")}}));
    const QJsonArray contents = repResp.value(QStringLiteral("result")).toObject()
                                    .value(QStringLiteral("contents")).toArray();
    if (!contents.isEmpty()) {
      reportData = QJsonDocument::fromJson(
                       contents.first().toObject().value(QStringLiteral("text")).toString().toUtf8())
                       .object();
    }
    if (statusData.value(QStringLiteral("connected")).toBool() &&
        statusData.value(QStringLiteral("rank_count")).toInt() >= (useMpi ? 2 : 1)) {
      if (!useMpi ||
          mpiData.value(QStringLiteral("collective_mismatch")).toBool() ||
          !mpiData.value(QStringLiteral("queues_and_rma")).toObject()
               .value(QStringLiteral("collective_validation")).toArray().isEmpty() ||
          pollTimer.elapsed() > 2500) {
        break;
      }
    }
    QTest::qWait(150);
  }

  QCOMPARE(statusData.value(QStringLiteral("connected")).toBool(), true);
  QCOMPARE(statusData.value(QStringLiteral("binary")).toString(), binPath);
  QVERIFY(statusData.value(QStringLiteral("rank_count")).toInt() >= (useMpi ? 2 : 1));
  QVERIFY(mpiData.contains(QStringLiteral("queues_and_rma")));
  QVERIFY(reportData.value(QStringLiteral("tool")).toString() == QStringLiteral("GridLock"));
  QVERIFY(reportData.contains(QStringLiteral("mpi")));
  QVERIFY(reportData.contains(QStringLiteral("openmp")));

  const QJsonObject ompResp = sendAndRecv(makeReq(
      reqId++, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("get_openmp_state")}}));
  QVERIFY(!ompResp.contains(QStringLiteral("error")));
  QVERIFY(ompResp.value(QStringLiteral("result")).toObject()
              .value(QStringLiteral("structuredContent")).toObject()
              .contains(QStringLiteral("teams")));

  // Close stdin and assert clean EOF exit.
  mcpProc.closeWriteChannel();
  QVERIFY2(mcpProc.waitForFinished(10000), "MCP stdio process did not exit cleanly on EOF");
  QCOMPARE(mcpProc.exitCode(), 0);
}

void TestMcpPluginsAndE2e::testC99PluginMcpBridgeRecompileAndListLoadedPlugins() {
  QTemporaryDir isoCfgDir;
  QVERIFY(isoCfgDir.isValid());
  const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
  const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
  auto restoreCfg = qScopeGuard([hadPrevCfg, prevCfg]() {
    if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    gridlock::core::ConfigManager::instance().loadConfig();
  });
  gridlock::core::ConfigManager::instance().loadConfig();

  const QString pluginsDir = isoCfgDir.filePath(QStringLiteral("plugins"));
  QVERIFY(QDir().mkpath(pluginsDir));
  const QString cSrcPath = QDir(pluginsDir).filePath(QStringLiteral("mcp_c99_demo.c"));
  auto writePluginSrc = [&](int rev) {
    QFile f(cSrcPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
    const QString code = QStringLiteral(
        "#include <stdio.h>\n"
        "#include <string.h>\n"
        "#include \"gridlock/plugin_api.h\"\n"
        "static int cb_echo(const char* args, char* out, size_t cap, size_t* written, void* ud) {\n"
        "  (void)ud;\n"
        "  int n = snprintf(out, cap + 1u, \"{\\\"rev\\\":%d,\\\"args\\\":%s}\", %1, args ? args : \"{}\");\n"
        "  if (n < 0 || (size_t)n > cap) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;\n"
        "  if (written) *written = (size_t)n;\n"
        "  return GRIDLOCK_OK;\n"
        "}\n"
        "static int cb_mutate(const char* args, char* out, size_t cap, size_t* written, void* ud) {\n"
        "  (void)args; (void)ud;\n"
        "  const char* msg = \"{\\\"mutated\\\":true}\";\n"
        "  size_t n = strlen(msg);\n"
        "  if (n > cap) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;\n"
        "  memcpy(out, msg, n + 1u); if (written) *written = n; return GRIDLOCK_OK;\n"
        "}\n"
        "static int cb_oversized(const char* args, char* out, size_t cap, size_t* written, void* ud) {\n"
        "  (void)args; (void)out; (void)ud;\n"
        "  if (written) *written = cap + 128u;\n"
        "  return GRIDLOCK_ERR_BUFFER_TOO_SMALL;\n"
        "}\n"
        "static int cb_res(char* out, size_t cap, size_t* written, void* ud) {\n"
        "  (void)ud;\n"
        "  int n = snprintf(out, cap + 1u, \"{\\\"plugin_rev\\\":%d}\", %1);\n"
        "  if (n < 0 || (size_t)n > cap) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;\n"
        "  if (written) *written = (size_t)n; return GRIDLOCK_OK;\n"
        "}\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
        "    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {\n"
        "  if (!host || !out_desc || !host->mcp) return GRIDLOCK_ERR_ABI_MISMATCH;\n"
        "  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
        "  out_desc->struct_size = sizeof(*out_desc);\n"
        "  out_desc->plugin_id_utf8 = \"org.gridlock.test.mcp_c99\";\n"
        "  out_desc->plugin_name_utf8 = \"MCP C99 Demo\";\n"
        "  out_desc->plugin_version_utf8 = \"1.0.%1\";\n"
        "  gridlock_mcp_tool_spec_t t1 = { .struct_size = sizeof(t1), .read_only = 1, .name = \"echo\", .description = \"Echo args\", .input_schema_json = NULL, ._reserved = {0} };\n"
        "  gridlock_mcp_tool_spec_t t2 = { .struct_size = sizeof(t2), .read_only = 0, .name = \"mutate\", .description = \"Mutate state\", .input_schema_json = NULL, ._reserved = {0} };\n"
        "  gridlock_mcp_tool_spec_t t3 = { .struct_size = sizeof(t3), .read_only = 1, .name = \"huge\", .description = \"Oversized output\", .input_schema_json = NULL, ._reserved = {0} };\n"
        "  gridlock_mcp_resource_spec_t r1 = { .struct_size = sizeof(r1), ._pad0 = 0, .uri_suffix = \"info\", .name = \"Plugin Info\", .description = \"Revision JSON\", .mime_type = NULL, ._reserved = {0} };\n"
        "  if (host->mcp->register_tool(&t1, cb_echo, NULL) != 0) return GRIDLOCK_ERR_EVAL_FAILED;\n"
        "  if (host->mcp->register_tool(&t2, cb_mutate, NULL) != 0) return GRIDLOCK_ERR_EVAL_FAILED;\n"
        "  if (host->mcp->register_tool(&t3, cb_oversized, NULL) != 0) return GRIDLOCK_ERR_EVAL_FAILED;\n"
        "  if (host->mcp->register_resource(&r1, cb_res, NULL) != 0) return GRIDLOCK_ERR_EVAL_FAILED;\n"
        "  return GRIDLOCK_OK;\n"
        "}\n").arg(rev);
    QCOMPARE(f.write(code.toUtf8()), code.toUtf8().size());
  };

  writePluginSrc(1);

  gridlock::core::plugins::PluginManager mgr(nullptr);
  McpServerHost host;
  host.setPluginManager(&mgr);

  const auto firstBuild = mgr.recompileAndReloadLocalPlugins();
  QCOMPARE(firstBuild.failedCount, 0);
  QCOMPARE(firstBuild.recompiledCount, 1);
  QCOMPARE(firstBuild.loadedCount, 1);

  // 1. list_loaded_plugins reports the C99 plugin at ABI 2.0 with its MCP tools/resources.
  const QJsonObject lpResp = host.registry().handleRequest(
      makeReq(1, QStringLiteral("tools/call"),
              QJsonObject{{QStringLiteral("name"), QStringLiteral("list_loaded_plugins")}}));
  const QJsonObject lpData = lpResp.value(QStringLiteral("result")).toObject()
                                 .value(QStringLiteral("structuredContent")).toObject();
  QCOMPARE(lpData.value(QStringLiteral("plugin_count")).toInt(), 1);
  const QJsonObject p0 = lpData.value(QStringLiteral("plugins")).toArray().first().toObject();
  QCOMPARE(p0.value(QStringLiteral("id")).toString(), QStringLiteral("org.gridlock.test.mcp_c99"));
  QCOMPARE(p0.value(QStringLiteral("kind")).toString(), QStringLiteral("c99"));
  QCOMPARE(p0.value(QStringLiteral("abi_version")).toString(), QStringLiteral("2.2"));
  QVERIFY(p0.value(QStringLiteral("mcp_tools")).toArray().contains(QStringLiteral("plugin.org.gridlock.test.mcp_c99.echo")));
  QVERIFY(p0.value(QStringLiteral("mcp_resources")).toArray().contains(QStringLiteral("gridlock://plugin/org.gridlock.test.mcp_c99/info")));

  // 2. Read-only tool succeeds, mutating tool is blocked in ReadOnly, and 256 KiB cap rejects oversized output.
  const QJsonObject echoResp = host.registry().handleRequest(makeReq(
      2, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("plugin.org.gridlock.test.mcp_c99.echo")},
                  {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("rank"), 3}}}}));
  QCOMPARE(echoResp.value(QStringLiteral("result")).toObject()
               .value(QStringLiteral("structuredContent")).toObject().value(QStringLiteral("rev")).toInt(), 1);

  const QJsonObject deniedResp = host.registry().handleRequest(makeReq(
      3, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("plugin.org.gridlock.test.mcp_c99.mutate")}}));
  QCOMPARE(deniedResp.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
           ErrorCode::kPermissionDenied);

  host.setAccessMode(McpAccessMode::ReadWrite);
  const QJsonObject allowedResp = host.registry().handleRequest(makeReq(
      4, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("plugin.org.gridlock.test.mcp_c99.mutate")}}));
  QCOMPARE(allowedResp.value(QStringLiteral("result")).toObject()
               .value(QStringLiteral("structuredContent")).toObject().value(QStringLiteral("mutated")).toBool(), true);

  const QJsonObject hugeResp = host.registry().handleRequest(makeReq(
      5, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("plugin.org.gridlock.test.mcp_c99.huge")}}));
  QVERIFY(hugeResp.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString()
              .contains(QStringLiteral("256 KiB")));

  // 3. Resource read returns plugin JSON payload.
  const QJsonObject resResp = host.registry().handleRequest(makeReq(
      6, QStringLiteral("resources/read"),
      QJsonObject{{QStringLiteral("uri"), QStringLiteral("gridlock://plugin/org.gridlock.test.mcp_c99/info")}}));
  const QString resText = resResp.value(QStringLiteral("result")).toObject()
                              .value(QStringLiteral("contents")).toArray().first().toObject()
                              .value(QStringLiteral("text")).toString();
  QVERIFY(resText.contains(QStringLiteral("\"plugin_rev\":1")));

  // 4. Local .c edit + recompileAndReloadLocalPlugins() swaps in rev 2 cleanly.
  writePluginSrc(2);
  const auto secondBuild = mgr.recompileAndReloadLocalPlugins();
  QCOMPARE(secondBuild.failedCount, 0);
  QCOMPARE(secondBuild.recompiledCount, 1);
  const QJsonObject echoRev2 = host.registry().handleRequest(makeReq(
      7, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("plugin.org.gridlock.test.mcp_c99.echo")}}));
  QCOMPARE(echoRev2.value(QStringLiteral("result")).toObject()
               .value(QStringLiteral("structuredContent")).toObject().value(QStringLiteral("rev")).toInt(), 2);

  // 5. Unload automatically unregisters all plugin MCP tools & resources.
  mgr.unloadAll();
  QVERIFY(!mgr.hostBridge()->mcpBridge()->hasPluginTool(QStringLiteral("plugin.org.gridlock.test.mcp_c99.echo")));
  QVERIFY(!mgr.hostBridge()->mcpBridge()->hasPluginResource(QStringLiteral("gridlock://plugin/org.gridlock.test.mcp_c99/info")));
}

void TestMcpPluginsAndE2e::testLuaPluginMcpBindingsAndWatchdog() {
#ifndef GRIDLOCK_LUA_PLUGIN_SO
  QSKIP("Lua plugin host not built in this configuration.");
#else
  const QString luaSo = QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO);
  if (!QFileInfo::exists(luaSo)) QSKIP("libgridlock_lua.so not present.");

  QTemporaryDir isoCfgDir;
  QVERIFY(isoCfgDir.isValid());
  const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
  const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
  auto restoreCfg = qScopeGuard([hadPrevCfg, prevCfg]() {
    if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
    else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    gridlock::core::ConfigManager::instance().loadConfig();
  });
  gridlock::core::ConfigManager::instance().loadConfig();

  {
    QFile f(isoCfgDir.filePath(QStringLiteral("init.lua")));
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
    f.write(
        "local st = gl.mcp.status()\n"
        "assert(st.available == true, 'gl.mcp must be available')\n"
        "assert(gl.mcp.register_tool({\n"
        "  name = 'lua_sum',\n"
        "  description = 'Add a + b in Lua',\n"
        "  input_schema = { type = 'object', properties = { a = { type = 'number' }, b = { type = 'number' } } },\n"
        "  read_only = true,\n"
        "}, function(args)\n"
        "  return { sum = (args.a or 0) + (args.b or 0), source = 'lua' }\n"
        "end))\n"
        "assert(gl.mcp.register_tool({\n"
        "  name = 'lua_mut',\n"
        "  description = 'Mutating Lua tool',\n"
        "  read_only = false,\n"
        "}, function(args)\n"
        "  return { wrote = true }\n"
        "end))\n"
        "assert(gl.mcp.register_tool({\n"
        "  name = 'lua_spin',\n"
        "  description = 'Runaway loop for watchdog check',\n"
        "  read_only = true,\n"
        "}, function()\n"
        "  while true do end\n"
        "end))\n"
        "assert(gl.mcp.register_resource({\n"
        "  uri_suffix = 'lua_state',\n"
        "  name = 'Lua State',\n"
        "  description = 'Live Lua MCP resource',\n"
        "}, function()\n"
        "  return { ok = true, runtime = 'lua' }\n"
        "end))\n");
  }

  gridlock::core::plugins::PluginManager mgr(nullptr);
  McpServerHost host;
  host.setPluginManager(&mgr);
  QVERIFY(mgr.loadPluginFromPath(luaSo));

  // Verify Lua tool call, resource read, read-only gating, watchdog abort, and list_loaded_plugins.
  const QJsonObject sumResp = host.registry().handleRequest(makeReq(
      1, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("plugin.org.gridlock.lua.lua_sum")},
                  {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("a"), 19}, {QStringLiteral("b"), 23}}}}));
  const QJsonObject sumData = sumResp.value(QStringLiteral("result")).toObject()
                                  .value(QStringLiteral("structuredContent")).toObject();
  QCOMPARE(sumData.value(QStringLiteral("sum")).toInt(), 42);
  QCOMPARE(sumData.value(QStringLiteral("source")).toString(), QStringLiteral("lua"));

  const QJsonObject mutDenied = host.registry().handleRequest(makeReq(
      2, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("plugin.org.gridlock.lua.lua_mut")}}));
  QCOMPARE(mutDenied.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
           ErrorCode::kPermissionDenied);

  const QJsonObject spinResp = host.registry().handleRequest(makeReq(
      3, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("plugin.org.gridlock.lua.lua_spin")}}));
  QVERIFY2(spinResp.contains(QStringLiteral("error")), "Runaway Lua MCP tool must be aborted by watchdog");

  const QJsonObject resResp = host.registry().handleRequest(makeReq(
      4, QStringLiteral("resources/read"),
      QJsonObject{{QStringLiteral("uri"), QStringLiteral("gridlock://plugin/org.gridlock.lua/lua_state")}}));
  const QString resText = resResp.value(QStringLiteral("result")).toObject()
                              .value(QStringLiteral("contents")).toArray().first().toObject()
                              .value(QStringLiteral("text")).toString();
  QVERIFY(resText.contains(QStringLiteral("\"runtime\":\"lua\"")));

  const QJsonObject lpResp = host.registry().handleRequest(makeReq(
      5, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("list_loaded_plugins")}}));
  const QJsonArray pArr = lpResp.value(QStringLiteral("result")).toObject()
                              .value(QStringLiteral("structuredContent")).toObject()
                              .value(QStringLiteral("plugins")).toArray();
  bool sawLua = false;
  for (const auto& pv : pArr) {
    const QJsonObject po = pv.toObject();
    if (po.value(QStringLiteral("id")).toString() == QStringLiteral("org.gridlock.lua")) {
      QCOMPARE(po.value(QStringLiteral("kind")).toString(), QStringLiteral("lua"));
      QVERIFY(po.value(QStringLiteral("mcp_tools")).toArray().contains(QStringLiteral("plugin.org.gridlock.lua.lua_sum")));
      sawLua = true;
    }
  }
  QVERIFY(sawLua);

  mgr.unloadAll();
  QVERIFY(!mgr.hostBridge()->mcpBridge()->hasPluginTool(QStringLiteral("plugin.org.gridlock.lua.lua_sum")));
#endif
}

QTEST_MAIN(TestMcpPluginsAndE2e)
#include "test_mcp_plugins_and_e2e.moc"
