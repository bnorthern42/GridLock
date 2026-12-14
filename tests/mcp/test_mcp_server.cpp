/**
 * @file test_mcp_server.cpp
 * @brief Unit, localhost SSE transport, permission-gating, and live tutorial self-audit tests
 *        for GridLock's Model Context Protocol (MCP) JSON-RPC 2.0 server.
 */

#include <QtTest>

#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTemporaryDir>

#include "core/hpc/IBackendCoordinator.hpp"
#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/mcp/McpServerHost.hpp"
#include "core/mcp/McpToolRegistry.hpp"
#include "core/utils/CliParser.hpp"

using namespace gridlock::core::mcp;

namespace {

class MockMcpCoordinator : public ::IBackendCoordinator {
  Q_OBJECT
 public:
  explicit MockMcpCoordinator(QObject* parent = nullptr) : ::IBackendCoordinator(parent) {}

  void stepOver(int threadId) override { lastAction = QStringLiteral("step_over:%1").arg(threadId); }
  void stepInto(int threadId) override { lastAction = QStringLiteral("step_into:%1").arg(threadId); }
  void stepInstruction(int threadId) override { lastAction = QStringLiteral("step_inst:%1").arg(threadId); }
  void continueExecution(int threadId) override { lastAction = QStringLiteral("continue:%1").arg(threadId); }
  void pauseExecution(int threadId) override { lastAction = QStringLiteral("pause:%1").arg(threadId); }
  void pauseRank(int rankId) override { lastAction = QStringLiteral("pause_rank:%1").arg(rankId); }
  void haltAll() override { lastAction = QStringLiteral("halt_all"); }
  void evaluateExpression(int rankId, const QString& expression) override {
    lastEvalExpr = expression;
    emit expressionEvaluated(rankId, expression, QStringLiteral("42"));
  }
  void terminateSession() override {}
  void readMemory(int, const QString&, int) override {}
  void launchParallelSession(const QString& binaryPath, int ranks) override {
    binary = binaryPath;
    ranksCount = ranks;
  }
  void setBreakpoint(const QString& file, int line, const QString& condition = {}, int rankFilter = -1) override {
    lastBreakpoint = QStringLiteral("%1:%2[%3]@%4").arg(file).arg(line).arg(condition).arg(rankFilter);
  }
  void removeBreakpoint(const QString& file, int line) override {
    lastRemovedBreakpoint = QStringLiteral("%1:%2").arg(file).arg(line);
  }
  void setSymbolicBreakpoint(const QString& symbol, const QString& condition = {},
                             int rankFilter = -1, bool = true) override {
    lastBreakpoint = QStringLiteral("sym:%1[%2]@%3").arg(symbol, condition).arg(rankFilter);
  }
  void removeSymbolicBreakpoint(const QString& symbol) override {
    lastRemovedBreakpoint = QStringLiteral("sym:%1").arg(symbol);
  }
  void clearBreakpoints() override {}
  QString activeEngineName() const override { return QStringLiteral("mock-gdb"); }
  qint64 pidForRank(int rank) const override { return 4000 + rank; }
  bool attachToProcess(qint64) override { return true; }
  QString currentBinaryPath() const override { return binary; }
  int processCount() const override { return ranksCount; }

  QString binary = QStringLiteral("/tmp/mock_sim");
  int ranksCount = 2;
  QString lastAction;
  QString lastEvalExpr;
  QString lastBreakpoint;
  QString lastRemovedBreakpoint;
};

QJsonObject makeReq(int id, const QString& method, const QJsonObject& params = {}) {
  QJsonObject o{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                {QStringLiteral("id"), id},
                {QStringLiteral("method"), method}};
  if (!params.isEmpty()) o[QStringLiteral("params")] = params;
  return o;
}

QByteArray httpRoundTrip(quint16 port, const QByteArray& rawRequest) {
  QTcpSocket sock;
  QByteArray resp;
  QEventLoop loop;
  QObject::connect(&sock, &QTcpSocket::connected, &loop, [&]() {
    sock.write(rawRequest);
    sock.flush();
  });
  QObject::connect(&sock, &QTcpSocket::readyRead, &loop, [&]() { resp.append(sock.readAll()); });
  QObject::connect(&sock, &QTcpSocket::disconnected, &loop, &QEventLoop::quit);
  QObject::connect(&sock, &QTcpSocket::errorOccurred, &loop, &QEventLoop::quit);
  QTimer::singleShot(2500, &loop, &QEventLoop::quit);
  sock.connectToHost(QHostAddress::LocalHost, port);
  loop.exec();
  resp.append(sock.readAll());
  return resp;
}

QByteArray httpBodyOf(const QByteArray& rawHttp) {
  const int sep = rawHttp.indexOf("\r\n\r\n");
  return (sep >= 0) ? rawHttp.mid(sep + 4) : QByteArray();
}

}  // namespace

class TestMcpServer : public QObject {
  Q_OBJECT

 private slots:
  void testDiscoveryInitializeAndMetadata();
  void testReadOnlyPermissionGatingAndReadWriteOptIn();
  void testMergedCallStackAndOpenMpDiagnostics();
  void testStdioFramingNdjsonAndContentLength();
  void testLocalhostSseHttpTransport();
  void testCliParserAndConfigPersistence();
  void testLiveTutorialStdioSelfAudit();
};

void TestMcpServer::testDiscoveryInitializeAndMetadata() {
  McpToolRegistry reg;

  // Classic MCP initialize + notifications/initialized handshake.
  const QJsonObject initResp = reg.handleRequest(
      makeReq(1, QStringLiteral("initialize"),
              QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("2025-03-26")}}));
  QCOMPARE(initResp.value(QStringLiteral("jsonrpc")).toString(), QStringLiteral("2.0"));
  QCOMPARE(initResp.value(QStringLiteral("id")).toInt(), 1);
  const QJsonObject initResult = initResp.value(QStringLiteral("result")).toObject();
  QCOMPARE(initResult.value(QStringLiteral("protocolVersion")).toString(), QStringLiteral("2025-03-26"));
  QCOMPARE(initResult.value(QStringLiteral("serverInfo")).toObject().value(QStringLiteral("name")).toString(),
           QStringLiteral("gridlock-mcp"));

  // Notification without id produces empty response (no reply frame).
  const QJsonObject notifResp = reg.handleRequest(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("method"), QStringLiteral("notifications/initialized")},
  });
  QVERIFY(notifResp.isEmpty());

  // Stateless server/discover returns capabilities, tools, resources, and accessMode.
  const QJsonObject discResp = reg.handleRequest(makeReq(2, QStringLiteral("server/discover")));
  const QJsonObject disc = discResp.value(QStringLiteral("result")).toObject();
  QCOMPARE(disc.value(QStringLiteral("accessMode")).toString(), QStringLiteral("read_only"));
  QCOMPARE(disc.value(QStringLiteral("maxRanks")).toInt(), 256);

  const QJsonArray tools = disc.value(QStringLiteral("tools")).toArray();
  QCOMPARE(tools.size(), 10);
  QSet<QString> toolNames;
  for (const auto& t : tools) toolNames.insert(t.toObject().value(QStringLiteral("name")).toString());
  for (const QString& expected : {QStringLiteral("get_session_status"),
                                  QStringLiteral("list_ranks"),
                                  QStringLiteral("get_call_stack"),
                                  QStringLiteral("evaluate_expression"),
                                  QStringLiteral("list_variables"),
                                  QStringLiteral("set_breakpoint"),
                                  QStringLiteral("remove_breakpoint"),
                                  QStringLiteral("step_execution"),
                                  QStringLiteral("get_mpi_diagnostics"),
                                  QStringLiteral("get_openmp_state")}) {
    QVERIFY2(toolNames.contains(expected), qPrintable(QStringLiteral("Missing MCP tool: %1").arg(expected)));
  }

  const QJsonArray resources = disc.value(QStringLiteral("resources")).toArray();
  QCOMPARE(resources.size(), 4);
  QSet<QString> resUris;
  for (const auto& r : resources) resUris.insert(r.toObject().value(QStringLiteral("uri")).toString());
  QVERIFY(resUris.contains(QStringLiteral("gridlock://session/summary")));
  QVERIFY(resUris.contains(QStringLiteral("gridlock://mpi/queues")));
  QVERIFY(resUris.contains(QStringLiteral("gridlock://openmp/teams")));
  QVERIFY(resUris.contains(QStringLiteral("gridlock://diagnostics/report")));

  // Error handling for unknown method and unknown resource URI.
  const QJsonObject badMethod = reg.handleRequest(makeReq(3, QStringLiteral("does/not_exist")));
  QCOMPARE(badMethod.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
           ErrorCode::kMethodNotFound);

  const QJsonObject badRes = reg.handleRequest(
      makeReq(4, QStringLiteral("resources/read"),
              QJsonObject{{QStringLiteral("uri"), QStringLiteral("gridlock://unknown/item")}}));
  QCOMPARE(badRes.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
           ErrorCode::kResourceNotFound);
}

void TestMcpServer::testReadOnlyPermissionGatingAndReadWriteOptIn() {
  MockMcpCoordinator coord;
  McpToolRegistry reg;
  reg.setCoordinator(&coord);
  QCOMPARE(reg.accessMode(), McpAccessMode::ReadOnly);

  // Mutating tools MUST be blocked in default ReadOnly mode with kPermissionDenied (-32003).
  const QJsonObject bpDenied = reg.handleRequest(makeReq(
      10, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("set_breakpoint")},
                  {QStringLiteral("arguments"),
                   QJsonObject{{QStringLiteral("file"), QStringLiteral("main.cpp")},
                               {QStringLiteral("line"), 42}}}}));
  QCOMPARE(bpDenied.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
           ErrorCode::kPermissionDenied);
  QVERIFY(coord.lastBreakpoint.isEmpty());

  const QJsonObject rmDenied = reg.handleRequest(makeReq(
      11, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("remove_breakpoint")},
                  {QStringLiteral("arguments"),
                   QJsonObject{{QStringLiteral("file"), QStringLiteral("main.cpp")},
                               {QStringLiteral("line"), 42}}}}));
  QCOMPARE(rmDenied.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
           ErrorCode::kPermissionDenied);

  const QJsonObject stepDenied = reg.handleRequest(makeReq(
      12, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("step_execution")},
                  {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("action"), QStringLiteral("continue")}}}}));
  QCOMPARE(stepDenied.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
           ErrorCode::kPermissionDenied);
  QVERIFY(coord.lastAction.isEmpty());

  // Side-effecting evaluate_expression (including shift assignments and indirect/template calls)
  // must be rejected in ReadOnly mode.
  for (const QString& mutExpr : {QStringLiteral("x = 99"), QStringLiteral("++counter"),
                                 QStringLiteral("x <<= 1"), QStringLiteral("x >>= 2"),
                                 QStringLiteral("reset_state()"), QStringLiteral("(abort)()"),
                                 QStringLiteral("(*fp)()"), QStringLiteral("vtable[0]()"),
                                 QStringLiteral("fn<int>(1)")}) {
    QVERIFY2(McpToolRegistry::isPotentiallyMutatingExpression(mutExpr), qPrintable(mutExpr));
    const QJsonObject evalDenied = reg.handleRequest(makeReq(
        13, QStringLiteral("tools/call"),
        QJsonObject{{QStringLiteral("name"), QStringLiteral("evaluate_expression")},
                    {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("expression"), mutExpr}}}}));
    QCOMPARE(evalDenied.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             ErrorCode::kPermissionDenied);
  }

  // Standard JSON-RPC 2.0 notifications without "id" must produce an empty response (never MethodNotFound).
  const QJsonObject cancelNotif = reg.handleRequest(QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("method"), QStringLiteral("notifications/cancelled")},
  });
  QVERIFY(cancelNotif.isEmpty());

  // Pure read-only comparisons (==, !=, <=, >=) succeed in ReadOnly mode.
  QVERIFY(!McpToolRegistry::isPotentiallyMutatingExpression(
      QStringLiteral("rank == 0 && cfg.seed != 1 && i <= 10 && j >= 0")));
  const QJsonObject evalOk = reg.handleRequest(makeReq(
      14, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("evaluate_expression")},
                  {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("expression"), QStringLiteral("cfg.seed")},
                                                            {QStringLiteral("rank"), 0}}}}));
  QVERIFY(!evalOk.contains(QStringLiteral("error")));
  QCOMPARE(evalOk.value(QStringLiteral("result")).toObject()
               .value(QStringLiteral("structuredContent")).toObject()
               .value(QStringLiteral("value")).toString(),
           QStringLiteral("42"));

  // Explicit opt-in to ReadWrite permits set_breakpoint, remove_breakpoint, and step_execution.
  reg.setAccessMode(McpAccessMode::ReadWrite);
  const QJsonObject bpOk = reg.handleRequest(makeReq(
      15, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("set_breakpoint")},
                  {QStringLiteral("arguments"),
                   QJsonObject{{QStringLiteral("file"), QStringLiteral("sim.cpp")},
                               {QStringLiteral("line"), 77},
                               {QStringLiteral("rank"), 1}}}}));
  QVERIFY(!bpOk.contains(QStringLiteral("error")));
  QCOMPARE(coord.lastBreakpoint, QStringLiteral("sim.cpp:77[]@1"));

  const QJsonObject rmOk = reg.handleRequest(makeReq(
      16, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("remove_breakpoint")},
                  {QStringLiteral("arguments"),
                   QJsonObject{{QStringLiteral("file"), QStringLiteral("sim.cpp")},
                               {QStringLiteral("line"), 77}}}}));
  QVERIFY(!rmOk.contains(QStringLiteral("error")));
  QCOMPARE(coord.lastRemovedBreakpoint, QStringLiteral("sim.cpp:77"));

  const QJsonObject stepOk = reg.handleRequest(makeReq(
      17, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("step_execution")},
                  {QStringLiteral("arguments"),
                   QJsonObject{{QStringLiteral("action"), QStringLiteral("step_over")},
                               {QStringLiteral("rank"), 1}}}}));
  QVERIFY(!stepOk.contains(QStringLiteral("error")));
  QCOMPARE(coord.lastAction, QStringLiteral("step_over:2"));
}

void TestMcpServer::testMergedCallStackAndOpenMpDiagnostics() {
  MockMcpCoordinator coord;
  McpToolRegistry reg;
  reg.setCoordinator(&coord);

  // Feed two diverging rank call stacks and verify merged STAT-style call stack output.
  QVector<StackFrameEntry> s0 = {
      StackFrameEntry{0, 0, 0x401200, QStringLiteral("MPI_Bcast"), QStringLiteral("demo.cpp"), 50},
      StackFrameEntry{1, 1, 0x401000, QStringLiteral("main"), QStringLiteral("demo.cpp"), 29},
  };
  QVector<StackFrameEntry> s1 = {
      StackFrameEntry{0, 0, 0x401300, QStringLiteral("MPI_Barrier"), QStringLiteral("demo.cpp"), 60},
      StackFrameEntry{1, 1, 0x401000, QStringLiteral("main"), QStringLiteral("demo.cpp"), 29},
  };
  emit coord.stackTraceUpdated(0, s0);
  emit coord.stackTraceUpdated(1, s1);

  const QJsonObject mergedResp = reg.handleRequest(makeReq(
      20, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("get_call_stack")},
                  {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("merged"), true}}}}));
  const QJsonObject mergedData = mergedResp.value(QStringLiteral("result")).toObject()
                                     .value(QStringLiteral("structuredContent")).toObject();
  QCOMPARE(mergedData.value(QStringLiteral("merged")).toBool(), true);
  QCOMPARE(mergedData.value(QStringLiteral("total_ranks")).toInt(), 2);
  QVERIFY(!mergedData.value(QStringLiteral("tree")).toArray().isEmpty());

  // Feed OpenMP snapshot with 3 threads waiting at barrier and 1 straggler.
  gridlock::core::hpc::OmpdSnapshot snap;
  snap.hasOpenmpRuntime = true;
  snap.backendMode = QStringLiteral("libompd");
  gridlock::core::hpc::OmpTeamInfo team;
  team.teamId = 101;
  team.parallelLevel = 1;
  team.regionName = QStringLiteral("stencil_sweep._omp_fn.0");
  team.sourceLocation = QStringLiteral("stencil.cpp:88");
  for (int i = 0; i < 4; ++i) {
    gridlock::core::hpc::OmpThreadInfo th;
    th.debuggerThreadId = i + 1;
    th.ompThreadNum = i;
    th.teamId = 101;
    th.parallelLevel = 1;
    th.isMaster = (i == 0);
    if (i < 3) {
      th.barrierState = gridlock::core::hpc::OmpBarrierState::ImplicitBarrier;
      th.barrierLabel = QStringLiteral("Implicit Barrier");
    } else {
      th.barrierState = gridlock::core::hpc::OmpBarrierState::None;
      th.activeFunction = QStringLiteral("heavy_cell_update");
      th.sourceFile = QStringLiteral("stencil.cpp");
      th.sourceLine = 94;
    }
    team.threads.append(th);
  }
  gridlock::core::hpc::OmpParallelRegion region;
  region.regionId = 1;
  region.name = team.regionName;
  region.location = team.sourceLocation;
  region.teams.append(team);
  snap.regions.append(region);
  reg.setOpenMpSnapshot(snap);

  const QJsonObject ompResp = reg.handleRequest(makeReq(
      21, QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), QStringLiteral("get_openmp_state")}}));
  const QJsonObject ompData = ompResp.value(QStringLiteral("result")).toObject()
                                  .value(QStringLiteral("structuredContent")).toObject();
  QCOMPARE(ompData.value(QStringLiteral("thread_count")).toInt(), 4);
  QCOMPARE(ompData.value(QStringLiteral("has_stragglers")).toBool(), true);
  QCOMPARE(ompData.value(QStringLiteral("stragglers")).toArray().size(), 1);
}

void TestMcpServer::testStdioFramingNdjsonAndContentLength() {
  McpServerHost host;
  QList<QByteArray> replies;
  host.setStdioWriteCallback([&](const QByteArray& frame) { replies.append(frame); });

  // 1. NDJSON request.
  const QByteArray req1 = QJsonDocument(makeReq(1, QStringLiteral("ping"))).toJson(QJsonDocument::Compact);
  host.feedStdioBytes(req1 + "\n");
  QCOMPARE(replies.size(), 1);
  QVERIFY(replies.last().endsWith('\n'));
  QCOMPARE(QJsonDocument::fromJson(replies.last()).object().value(QStringLiteral("id")).toInt(), 1);

  // 2. Content-Length framed request delivered across two chunks.
  const QByteArray req2 = QJsonDocument(makeReq(2, QStringLiteral("server/discover"))).toJson(QJsonDocument::Compact);
  const QByteArray framed = "Content-Length: " + QByteArray::number(req2.size()) + "\r\n\r\n" + req2;
  host.feedStdioBytes(framed.left(20));
  QCOMPARE(replies.size(), 1);  // Not yet complete.
  host.feedStdioBytes(framed.mid(20));
  QCOMPARE(replies.size(), 2);
  QVERIFY(replies.last().startsWith("Content-Length: "));
  const QByteArray body2 = httpBodyOf(replies.last());
  QCOMPARE(QJsonDocument::fromJson(body2).object().value(QStringLiteral("id")).toInt(), 2);

  // 3. Invalid JSON yields -32700 parse error.
  host.feedStdioBytes("{bad json\n");
  QCOMPARE(replies.size(), 3);
  QCOMPARE(QJsonDocument::fromJson(replies.last()).object()
               .value(QStringLiteral("error")).toObject()
               .value(QStringLiteral("code")).toInt(),
           ErrorCode::kParseError);
}

void TestMcpServer::testLocalhostSseHttpTransport() {
  McpServerHost host;
  QString err;
  QVERIFY2(host.startSseServer(0, &err), qPrintable(err));
  QVERIFY(host.isSseRunning());
  QCOMPARE(host.serverAddress(), QHostAddress(QHostAddress::LocalHost));
  const quint16 port = host.ssePort();
  QVERIFY(port > 0);
  QCOMPARE(host.sseEndpointUrl(), QStringLiteral("http://127.0.0.1:%1/sse").arg(port));

  // GET /health
  const QByteArray healthRaw = httpRoundTrip(port, "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  QVERIFY(healthRaw.startsWith("HTTP/1.1 200 OK"));
  const QJsonObject healthObj = QJsonDocument::fromJson(httpBodyOf(healthRaw)).object();
  QCOMPARE(healthObj.value(QStringLiteral("bind")).toString(), QStringLiteral("127.0.0.1"));
  QCOMPARE(healthObj.value(QStringLiteral("accessMode")).toString(), QStringLiteral("read_only"));

  // GET /discover
  const QByteArray discRaw = httpRoundTrip(port, "GET /discover HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  QVERIFY(discRaw.startsWith("HTTP/1.1 200 OK"));
  const QJsonObject discObj = QJsonDocument::fromJson(httpBodyOf(discRaw)).object();
  QCOMPARE(discObj.value(QStringLiteral("tools")).toArray().size(), 10);

  // Open persistent GET /sse stream and extract sessionId endpoint.
  QTcpSocket sseSock;
  QByteArray sseInit;
  QObject::connect(&sseSock, &QTcpSocket::readyRead, &sseSock, [&]() { sseInit.append(sseSock.readAll()); });
  sseSock.connectToHost(QHostAddress::LocalHost, port);
  QTRY_COMPARE_WITH_TIMEOUT(sseSock.state(), QAbstractSocket::ConnectedState, 2000);
  sseSock.write("GET /sse HTTP/1.1\r\nHost: 127.0.0.1\r\nAccept: text/event-stream\r\n\r\n");
  sseSock.flush();
  QTRY_VERIFY_WITH_TIMEOUT(sseInit.contains("data: /message?sessionId="), 2000);
  const int pos = sseInit.indexOf("data: ");
  const int eol = sseInit.indexOf('\n', pos);
  const QByteArray messageEndpoint = sseInit.mid(pos + 6, eol - (pos + 6)).trimmed();
  QVERIFY(messageEndpoint.startsWith("/message?sessionId=mcp-"));

  // POST JSON-RPC to the SSE session endpoint -> verify HTTP 200 response AND SSE event push.
  const QByteArray rpcBody =
      QJsonDocument(makeReq(42, QStringLiteral("tools/list"))).toJson(QJsonDocument::Compact);
  QByteArray postReq;
  postReq.append("POST " + messageEndpoint + " HTTP/1.1\r\n");
  postReq.append("Host: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: ");
  postReq.append(QByteArray::number(rpcBody.size()));
  postReq.append("\r\n\r\n");
  postReq.append(rpcBody);

  const QByteArray postResp = httpRoundTrip(port, postReq);
  QVERIFY(postResp.startsWith("HTTP/1.1 200 OK"));
  const QJsonObject postJson = QJsonDocument::fromJson(httpBodyOf(postResp)).object();
  QCOMPARE(postJson.value(QStringLiteral("id")).toInt(), 42);
  QCOMPARE(postJson.value(QStringLiteral("result")).toObject().value(QStringLiteral("tools")).toArray().size(), 10);

  QTRY_VERIFY_WITH_TIMEOUT(sseInit.contains("event: message"), 2000);
  QVERIFY(sseInit.contains("\"id\":42"));

  // Security checks: non-loopback Origin/Host -> 403, non-JSON POST -> 415.
  const QByteArray badOrigin = httpRoundTrip(
      port, "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nOrigin: https://evil.example\r\n\r\n");
  QVERIFY(badOrigin.startsWith("HTTP/1.1 403 Forbidden"));
  const QByteArray badHost = httpRoundTrip(
      port, "GET /health HTTP/1.1\r\nHost: evil.example:7331\r\n\r\n");
  QVERIFY(badHost.startsWith("HTTP/1.1 403 Forbidden"));
  const QByteArray badCt = httpRoundTrip(
      port, "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: text/plain\r\nContent-Length: 2\r\n\r\n{}");
  QVERIFY(badCt.startsWith("HTTP/1.1 415 Unsupported Media Type"));

  sseSock.disconnectFromHost();
  host.stopSseServer();
  QVERIFY(!host.isSseRunning());
}

void TestMcpServer::testCliParserAndConfigPersistence() {
  gridlock::core::utils::CliParser parser;
  QVERIFY(parser.parse({QStringLiteral("gridlock"), QStringLiteral("--mcp-stdio"),
                        QStringLiteral("--ranks"), QStringLiteral("4")}));
  QVERIFY(parser.isMcpStdio());
  QVERIFY(!parser.isMcpAllowWrite());
  QVERIFY(parser.isHeadless());
  QCOMPARE(parser.ranks(), 4);

  // Ranks > 256 must fail single-host validation in --mcp-stdio mode.
  QVERIFY(!parser.parse({QStringLiteral("gridlock"), QStringLiteral("--mcp-stdio"),
                         QStringLiteral("--ranks"), QStringLiteral("512")}));

  char arg0[] = "gridlock";
  char arg1[] = "--mcp-stdio";
  char* argv[] = {arg0, arg1};
  QVERIFY(gridlock::core::utils::CliParser::shouldUseOffscreenPlatform(2, argv));

  // Verify ConfigManager persistence for MCP SSE opt-in settings.
  QTemporaryDir cfgDir;
  QVERIFY(cfgDir.isValid());
  gridlock::core::ConfigManager::setConfigDirectoryOverride(cfgDir.path());
  auto& cfg = gridlock::core::ConfigManager::instance();
  auto ds = cfg.debuggerSettings();
  QCOMPARE(ds.mcpSseEnabled, false);
  QCOMPARE(ds.mcpAllowWriteTools, false);
  ds.mcpSseEnabled = true;
  ds.mcpSsePort = 7444;
  ds.mcpAllowWriteTools = true;
  cfg.saveDebuggerSettings(ds);

  const auto loaded = cfg.debuggerSettings();
  QCOMPARE(loaded.mcpSseEnabled, true);
  QCOMPARE(loaded.mcpSsePort, 7444);
  QCOMPARE(loaded.mcpAllowWriteTools, true);
}

void TestMcpServer::testLiveTutorialStdioSelfAudit() {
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

QTEST_MAIN(TestMcpServer)
#include "test_mcp_server.moc"
