/**
 * @file McpToolRegistry.cpp
 * @brief JSON-RPC 2.0 MCP tool & resource dispatcher bridged to GridLock's debugger & analyzers.
 */

#include "McpToolRegistry.hpp"
#include "McpPluginBridge.hpp"

#include "core/Version.hpp"
#include "core/analyzers/FloatingPointDiagnostics.hpp"
#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/analysis/MpiCollectiveAnalyzer.hpp"
#include "core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/hpc/gdb/MiSanitizer.hpp"
#include "core/mpi/MpiLimits.hpp"
#include "core/plugins/loader/PluginManager.hpp"

#include <QEventLoop>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>

namespace gridlock::core::mcp {

namespace {

constexpr const char* kMcpProtocolVersion = "2025-03-26";

QJsonObject makeSchemaProperty(const QString& type, const QString& desc) {
  return QJsonObject{{QStringLiteral("type"), type}, {QStringLiteral("description"), desc}};
}

QJsonObject makeToolDescriptor(const QString& name, const QString& description,
                               const QJsonObject& properties, const QStringList& required, bool mutating) {
  QJsonObject schema{{QStringLiteral("type"), QStringLiteral("object")},
                     {QStringLiteral("properties"), properties}};
  if (!required.isEmpty()) {
    QJsonArray reqArr;
    for (const QString& r : required) reqArr.append(r);
    schema[QStringLiteral("required")] = reqArr;
  }
  return QJsonObject{
      {QStringLiteral("name"), name}, {QStringLiteral("description"), description},
      {QStringLiteral("inputSchema"), schema},
      {QStringLiteral("annotations"), QJsonObject{{QStringLiteral("readOnlyHint"), !mutating},
                                                  {QStringLiteral("destructiveHint"), mutating}}},
  };
}

QJsonObject wrapToolResult(const QJsonObject& structured, bool isError = false) {
  const QString text = QString::fromUtf8(QJsonDocument(structured).toJson(QJsonDocument::Indented));
  return QJsonObject{
      {QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                         {QStringLiteral("text"), text}}}},
      {QStringLiteral("structuredContent"), structured}, {QStringLiteral("isError"), isError},
  };
}

QJsonObject serializeStackNode(const std::shared_ptr<hpc::ParallelStackNode>& node, int totalRanks) {
  QJsonObject o;
  if (!node) return o;
  o[QStringLiteral("function")] = node->function;
  if (!node->file.isEmpty()) o[QStringLiteral("file")] = node->file;
  if (node->line > 0) o[QStringLiteral("line")] = node->line;
  if (node->address != 0) o[QStringLiteral("address")] = QStringLiteral("0x%1").arg(node->address, 0, 16);
  o[QStringLiteral("rank_ranges")] = node->formattedRankRanges();
  o[QStringLiteral("rank_count")] = static_cast<int>(node->ranks.size());
  o[QStringLiteral("diverged")] = node->isDiverged(totalRanks);
  QJsonArray children;
  for (const auto& ch : node->children) {
    children.append(serializeStackNode(ch, totalRanks));
  }
  o[QStringLiteral("children")] = children;
  return o;
}

}  // namespace

McpToolRegistry::McpToolRegistry(QObject* parent) : QObject(parent) {}

QString McpToolRegistry::accessModeString() const {
  return m_accessMode == McpAccessMode::ReadWrite ? QStringLiteral("read_write")
                                                  : QStringLiteral("read_only");
}

void McpToolRegistry::setCoordinator(::IBackendCoordinator* coordinator) {
  if (m_coordinator.data() == coordinator && (coordinator == nullptr || !m_coordConns.isEmpty())) {
    return;
  }
  for (const auto& c : std::as_const(m_coordConns)) QObject::disconnect(c);
  m_coordConns.clear();
  m_coordinator = coordinator;
  m_rankStates.clear();
  m_cachedStacks.clear();
  m_cachedLocals.clear();
  if (!m_coordinator) return;

  m_coordConns.append(connect(m_coordinator.data(), &::IBackendCoordinator::stackTraceUpdated, this,
                              [this](int rank, const QVector<StackFrameEntry>& frames) {
                                if (rank >= 0 && rank < mpi::kMaxMpiRanks) {
                                  m_cachedStacks[rank] = frames;
                                }
                              }));
  if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator.data())) {
    m_coordConns.append(connect(gdb, &gridlock::GdbRankCoordinator::rankStateChanged, this,
                                [this](int rankId, const gridlock::RankState& st) {
                                  if (rankId >= 0 && rankId < mpi::kMaxMpiRanks) {
                                    m_rankStates[rankId] = st;
                                    if (st.isRunning() || st.isExited()) {
                                      m_cachedLocals.remove(rankId);
                                      m_cachedStacks.remove(rankId);
                                    }
                                  }
                                }));
    m_coordConns.append(connect(gdb, &gridlock::GdbRankCoordinator::localsUpdated, this,
                                [this](int rankId, const QJsonArray& locals) {
                                  if (rankId >= 0 && rankId < mpi::kMaxMpiRanks) {
                                    m_cachedLocals[rankId] = locals;
                                  }
                                }));
  }
}

void McpToolRegistry::setAnalyzers(DeadlockAnalyzer* deadlockAnalyzer,
                                   MpiCollectiveAnalyzer* collectiveAnalyzer,
                                   MpiQueueAnalyzer* queueAnalyzer) {
  if (m_deadlockAnalyzer.data() == deadlockAnalyzer &&
      m_collectiveAnalyzer.data() == collectiveAnalyzer &&
      m_queueAnalyzer.data() == queueAnalyzer &&
      (deadlockAnalyzer == nullptr || !m_analyzerConns.isEmpty())) {
    return;
  }
  for (const auto& c : std::as_const(m_analyzerConns)) QObject::disconnect(c);
  m_analyzerConns.clear();
  m_deadlockAnalyzer = deadlockAnalyzer;
  m_collectiveAnalyzer = collectiveAnalyzer;
  m_queueAnalyzer = queueAnalyzer;
  m_deadlockEvents.clear();
  m_waitCycles.clear();
  m_collectiveDivergences.clear();

  if (m_deadlockAnalyzer) {
    m_analyzerConns.append(connect(m_deadlockAnalyzer.data(), &DeadlockAnalyzer::deadlockDetected, this,
                                   [this](const DeadlockInfo& info) {
                                     QJsonObject o;
                                     o[QStringLiteral("rank")] = info.rankId;
                                     o[QStringLiteral("blocked_function")] = info.blockedFunction;
                                     o[QStringLiteral("file")] = info.file;
                                     o[QStringLiteral("line")] = info.line;
                                     o[QStringLiteral("reason")] = info.reason;
                                     o[QStringLiteral("is_collective_mismatch")] = info.isCollectiveMismatch;
                                     if (m_deadlockEvents.size() >= 256) m_deadlockEvents.removeFirst();
                                     m_deadlockEvents.append(o);
                                   }));
    m_analyzerConns.append(connect(m_deadlockAnalyzer.data(), &DeadlockAnalyzer::waitCycleDetected, this,
                                   [this](const QVector<int>& ranks, const QString& summary) {
                                     QJsonArray rArr;
                                     for (int r : ranks) rArr.append(r);
                                     if (m_waitCycles.size() >= 256) m_waitCycles.removeFirst();
                                     m_waitCycles.append(QJsonObject{{QStringLiteral("ranks"), rArr},
                                                                     {QStringLiteral("summary"), summary}});
                                   }));
    m_analyzerConns.append(connect(m_deadlockAnalyzer.data(), &DeadlockAnalyzer::collectiveDivergenceDetected, this,
                                   [this](const QString& summary) {
                                     if (!m_collectiveDivergences.contains(summary)) {
                                       if (m_collectiveDivergences.size() >= 256) m_collectiveDivergences.removeFirst();
                                       m_collectiveDivergences.append(summary);
                                     }
                                   }));
  }
}

void McpToolRegistry::setPluginManager(plugins::PluginManager* pluginManager) {
  m_pluginManager = pluginManager;
  setPluginBridge(pluginManager && pluginManager->hostBridge() ? pluginManager->hostBridge()->mcpBridge() : nullptr);
}
void McpToolRegistry::setPluginBridge(McpPluginBridge* pluginBridge) { m_pluginBridge = pluginBridge; }
void McpToolRegistry::setAccessMode(McpAccessMode mode) noexcept {
  m_accessMode = mode;
  if (m_pluginBridge) m_pluginBridge->setMcpServerState(m_pluginBridge->isMcpEnabled(), mode == McpAccessMode::ReadWrite);
}
void McpToolRegistry::setOpenMpSnapshot(const hpc::OmpdSnapshot& snapshot) {
  m_openMpSnapshot = snapshot;
}

bool McpToolRegistry::isPotentiallyMutatingExpression(const QString& expr) {
  const QString s = expr.trimmed();
  if (s.isEmpty()) return false;
  // Detect ++, --, shift/compound assignments (<<=, >>=), or bare '=' (allowing only ==, !=, <=, >=).
  if (s.contains(QLatin1String("++")) || s.contains(QLatin1String("--"))) return true;
  for (int i = 0; i < s.size(); ++i) {
    if (s.at(i).unicode() == u'=') {
      const char16_t prev = (i > 0) ? s.at(i - 1).unicode() : char16_t{0};
      const char16_t prev2 = (i > 1) ? s.at(i - 2).unicode() : char16_t{0};
      const char16_t next = (i + 1 < s.size()) ? s.at(i + 1).unicode() : char16_t{0};
      if (next == u'=') {
        ++i;
        continue;
      }
      if (prev == u'!') continue;
      if ((prev == u'<' && prev2 != u'<') || (prev == u'>' && prev2 != u'>')) {
        continue;
      }
      return true;
    }
  }
  // Detect direct function calls (`ident(`) other than pure `sizeof(...)` / `alignof(...)`.
  static const QRegularExpression kCallRe(QStringLiteral(R"(\b([A-Za-z_][A-Za-z0-9_]*)\s*\()"));
  auto it = kCallRe.globalMatch(s);
  while (it.hasNext()) {
    const QString fn = it.next().captured(1);
    if (fn != QLatin1String("sizeof") && fn != QLatin1String("alignof")) {
      return true;
    }
  }
  // Detect indirect/parenthesized/subscripted/template calls: `(abort)()`, `(*fp)()`, `v[0]()`, `fn<int>(1)`.
  static const QRegularExpression kIndirectCallRe(QStringLiteral(R"([\)\]>]\s*\()"));
  if (kIndirectCallRe.match(s).hasMatch()) return true;
  static const QRegularExpression kAllocRe(QStringLiteral(R"(\b(?:new|delete)\b)"));
  return kAllocRe.match(s).hasMatch();
}

QJsonArray McpToolRegistry::listTools() const {
  auto prop = [](const char* t, const char* d) { return makeSchemaProperty(QString::fromLatin1(t), QString::fromLatin1(d)); };
  auto tool = [](const char* n, const char* d, QJsonObject p, QStringList r, bool mut) {
    return makeToolDescriptor(QString::fromLatin1(n), QString::fromLatin1(d), p, r, mut);
  };
  QJsonArray tools{
      tool("get_session_status", "Return active debugger engine, target binary, rank counts, access mode, and health flags.", {}, {}, false),
      tool("list_ranks", "List active MPI ranks (single-host <= 256) with PID, execution state, source location, and collective wait status.", {}, {}, false),
      tool("get_call_stack", "Inspect call stack frames for a single rank or a STAT-style merged parallel call stack tree across ranks.",
           {{QStringLiteral("rank"), prop("integer", "Zero-based MPI rank (default 0)")},
            {QStringLiteral("merged"), prop("boolean", "Merge all rank stacks into a prefix trie")},
            {QStringLiteral("grouping"), prop("string", "Merged grouping: 'location' or 'function'")}},
           {}, false),
      tool("evaluate_expression", "Evaluate a debugger expression on a target rank (side-effecting expressions require read-write opt-in).",
           {{QStringLiteral("expression"), prop("string", "C/C++/Fortran expression to evaluate")},
            {QStringLiteral("rank"), prop("integer", "Zero-based MPI rank (default 0)")},
            {QStringLiteral("allow_side_effects"), prop("boolean", "Permit mutating evaluation (requires read-write mode)")}},
           {QStringLiteral("expression")}, false),
      tool("list_variables", "List cached local variables for a rank with floating-point NaN/Inf/subnormal diagnostic annotations.",
           {{QStringLiteral("rank"), prop("integer", "Zero-based MPI rank (default 0)")}}, {}, false),
      tool("set_breakpoint", "Install a source file:line or symbolic breakpoint (mutating; requires read-write opt-in).",
           {{QStringLiteral("file"), prop("string", "Source file path")},
            {QStringLiteral("line"), prop("integer", "1-based source line")},
            {QStringLiteral("symbol"), prop("string", "Function symbol name")},
            {QStringLiteral("condition"), prop("string", "Optional boolean condition")},
            {QStringLiteral("rank"), prop("integer", "Target rank filter (-1 for all ranks)")}},
           {}, true),
      tool("remove_breakpoint", "Remove a source file:line or symbolic breakpoint (mutating; requires read-write opt-in).",
           {{QStringLiteral("file"), prop("string", "Source file path")},
            {QStringLiteral("line"), prop("integer", "1-based source line")},
            {QStringLiteral("symbol"), prop("string", "Function symbol name")}},
           {}, true),
      tool("step_execution", "Control inferior execution: continue, step_over, step_into, or pause (mutating; requires read-write opt-in).",
           {{QStringLiteral("action"), prop("string", "One of: continue, step_over, step_into, pause")},
            {QStringLiteral("rank"), prop("integer", "Zero-based rank (-1 for all ranks)")}},
           {QStringLiteral("action")}, true),
      tool("get_mpi_diagnostics", "Return MPI deadlocks, wait cycles, collective alignment groups, queue mismatches, semantic validation, and RMA audits.", {}, {}, false),
      tool("get_openmp_state", "Return OpenMP teams, threads, tasks, ICVs, barrier stragglers, and lock/critical deadlock findings.", {}, {}, false),
      tool("list_loaded_plugins", "List loaded C99 and Lua plugins with ABI version, enablement, and registered MCP tools/resources.", {}, {}, false),
  };
  if (m_pluginBridge) {
    for (const QJsonValue& v : m_pluginBridge->listPluginTools()) tools.append(v);
  }
  return tools;
}

QJsonArray McpToolRegistry::listResources() const {
  auto res = [](const char* uri, const char* name, const char* desc) {
    return QJsonObject{{QStringLiteral("uri"), QString::fromLatin1(uri)},
                       {QStringLiteral("name"), QString::fromLatin1(name)},
                       {QStringLiteral("description"), QString::fromLatin1(desc)},
                       {QStringLiteral("mimeType"), QStringLiteral("application/json")}};
  };
  QJsonArray resources{
      res("gridlock://session/summary", "Session Summary", "Active debugger session status, target binary, access mode, and rank states."),
      res("gridlock://mpi/queues", "MPI Message Queues & RMA", "Posted receives, unexpected messages, open MPI_Requests, collective validation, and RMA epochs."),
      res("gridlock://openmp/teams", "OpenMP Teams & Concurrency", "OpenMP teams, threads, tasks, barrier stragglers, and lock deadlock report."),
      res("gridlock://diagnostics/report", "Consolidated Diagnostics Report", "Unified JSON report combining session summary, MPI diagnostics, OpenMP concurrency, and FP checks."),
  };
  if (m_pluginBridge) {
    for (const QJsonValue& v : m_pluginBridge->listPluginResources()) resources.append(v);
  }
  return resources;
}

QJsonObject McpToolRegistry::makeErrorResponse(const QJsonValue& id, int code,
                                               const QString& message, const QJsonValue& data) {
  QJsonObject errObj = {{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
  if (!data.isUndefined() && !data.isNull()) errObj[QStringLiteral("data")] = data;
  return QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), id.isUndefined() ? QJsonValue(QJsonValue::Null) : id},
                     {QStringLiteral("error"), errObj}};
}

QJsonObject McpToolRegistry::makeResultResponse(const QJsonValue& id, const QJsonValue& result) {
  return QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), id.isUndefined() ? QJsonValue(QJsonValue::Null) : id},
                     {QStringLiteral("result"), result}};
}

QJsonObject McpToolRegistry::buildDiscoveryPayload() const {
  QJsonObject capabilities;
  capabilities[QStringLiteral("tools")] = QJsonObject{{QStringLiteral("listChanged"), false}};
  capabilities[QStringLiteral("resources")] = QJsonObject{{QStringLiteral("subscribe"), false},
                                                          {QStringLiteral("listChanged"), false}};
  return QJsonObject{
      {QStringLiteral("protocolVersion"), QString::fromLatin1(kMcpProtocolVersion)},
      {QStringLiteral("serverInfo"), QJsonObject{
                                         {QStringLiteral("name"), QStringLiteral("gridlock-mcp")},
                                         {QStringLiteral("version"), Version::string()},
                                     }},
      {QStringLiteral("capabilities"), capabilities},
      {QStringLiteral("accessMode"), accessModeString()},
      {QStringLiteral("maxRanks"), mpi::kMaxMpiRanks},
      {QStringLiteral("tools"), listTools()},
      {QStringLiteral("resources"), listResources()},
  };
}

QJsonObject McpToolRegistry::handleRequest(const QJsonObject& request) {
  const bool hasId = request.contains(QStringLiteral("id"));
  const QJsonValue id = request.value(QStringLiteral("id"));
  if (request.value(QStringLiteral("jsonrpc")).toString() != QLatin1String("2.0")) {
    emit requestHandled(QStringLiteral("<invalid>"), false);
    return makeErrorResponse(id, ErrorCode::kInvalidRequest, QStringLiteral("Invalid JSON-RPC version (expected '2.0')."));
  }
  const QString method = request.value(QStringLiteral("method")).toString().trimmed();
  if (method.isEmpty()) {
    emit requestHandled(QStringLiteral("<empty>"), false);
    return makeErrorResponse(id, ErrorCode::kInvalidRequest, QStringLiteral("Missing JSON-RPC 'method'."));
  }
  const QJsonObject params = request.value(QStringLiteral("params")).toObject();
  const QPointer<McpToolRegistry> selfGuard(this);

  if (method == QLatin1String("notifications/initialized")) {
    emit requestHandled(method, true);
    return hasId ? makeResultResponse(id, QJsonObject{}) : QJsonObject{};
  }
  if (!hasId) {
    // Per JSON-RPC 2.0 section 4.1, notifications without an "id" MUST NOT receive a response.
    emit requestHandled(method, true);
    return QJsonObject{};
  }
  if (method == QLatin1String("initialize")) {
    emit requestHandled(method, true);
    return handleInitialize(id, params);
  }
  if (method == QLatin1String("server/discover")) {
    emit requestHandled(method, true);
    return makeResultResponse(id, buildDiscoveryPayload());
  }
  if (method == QLatin1String("ping")) {
    emit requestHandled(method, true);
    return makeResultResponse(id, QJsonObject{});
  }
  if (method == QLatin1String("tools/list")) {
    emit requestHandled(method, true);
    return makeResultResponse(id, QJsonObject{{QStringLiteral("tools"), listTools()}});
  }
  if (method == QLatin1String("tools/call")) {
    const QJsonObject resp = handleToolCall(id, params);
    if (selfGuard) emit requestHandled(method, !resp.contains(QStringLiteral("error")));
    return resp;
  }
  if (method == QLatin1String("resources/list")) {
    emit requestHandled(method, true);
    return makeResultResponse(id, QJsonObject{{QStringLiteral("resources"), listResources()}});
  }
  if (method == QLatin1String("resources/read")) {
    const QJsonObject resp = handleResourceRead(id, params);
    emit requestHandled(method, !resp.contains(QStringLiteral("error")));
    return resp;
  }

  emit requestHandled(method, false);
  return makeErrorResponse(id, ErrorCode::kMethodNotFound, QStringLiteral("Unknown MCP method '%1'.").arg(method));
}

QJsonObject McpToolRegistry::handleInitialize(const QJsonValue& id, const QJsonObject& params) {
  const QString clientProto = params.value(QStringLiteral("protocolVersion")).toString().trimmed();
  const QString negotiated = clientProto.isEmpty() ? QString::fromLatin1(kMcpProtocolVersion) : clientProto;
  QJsonObject capabilities;
  capabilities[QStringLiteral("tools")] = QJsonObject{{QStringLiteral("listChanged"), false}};
  capabilities[QStringLiteral("resources")] = QJsonObject{{QStringLiteral("subscribe"), false},
                                                          {QStringLiteral("listChanged"), false}};
  QJsonObject result = {
      {QStringLiteral("protocolVersion"), negotiated},
      {QStringLiteral("capabilities"), capabilities},
      {QStringLiteral("serverInfo"), QJsonObject{
                                         {QStringLiteral("name"), QStringLiteral("gridlock-mcp")},
                                         {QStringLiteral("version"), Version::string()},
                                     }},
      {QStringLiteral("instructions"),
       QStringLiteral("GridLock MCP server (%1 mode, single-host <= %2 ranks).")
           .arg(accessModeString()).arg(mpi::kMaxMpiRanks)},
  };
  return makeResultResponse(id, result);
}

QJsonObject McpToolRegistry::handleToolCall(const QJsonValue& id, const QJsonObject& params) {
  const QString name = params.value(QStringLiteral("name")).toString().trimmed();
  const QJsonObject args = params.value(QStringLiteral("arguments")).toObject();
  if (name.isEmpty()) {
    return makeErrorResponse(id, ErrorCode::kInvalidParams, QStringLiteral("Missing 'name' in tools/call params."));
  }
  if (name == QLatin1String("get_session_status")) return makeResultResponse(id, wrapToolResult(buildSessionStatusPayload()));
  if (name == QLatin1String("list_ranks")) return makeResultResponse(id, wrapToolResult(buildListRanksPayload()));
  if (name == QLatin1String("get_call_stack")) {
    return makeResultResponse(id, wrapToolResult(buildCallStackPayload(
        args.value(QStringLiteral("rank")).toInt(0),
        args.value(QStringLiteral("merged")).toBool(false),
        args.value(QStringLiteral("grouping")).toString(QStringLiteral("location")))));
  }
  if (name == QLatin1String("evaluate_expression")) return executeEvaluateExpression(id, args);
  if (name == QLatin1String("list_variables")) return makeResultResponse(id, wrapToolResult(buildListVariablesPayload(args.value(QStringLiteral("rank")).toInt(0))));
  if (name == QLatin1String("set_breakpoint")) return executeSetBreakpoint(id, args);
  if (name == QLatin1String("remove_breakpoint")) return executeRemoveBreakpoint(id, args);
  if (name == QLatin1String("step_execution")) return executeStepExecution(id, args);
  if (name == QLatin1String("get_mpi_diagnostics")) return makeResultResponse(id, wrapToolResult(buildMpiDiagnosticsPayload()));
  if (name == QLatin1String("get_openmp_state")) return makeResultResponse(id, wrapToolResult(buildOpenMpStatePayload()));
  if (name == QLatin1String("list_loaded_plugins")) {
    const QJsonObject p = m_pluginBridge ? m_pluginBridge->buildLoadedPluginsPayload(m_pluginManager.data())
                                         : QJsonObject{{QStringLiteral("plugins"), QJsonArray{}}, {QStringLiteral("plugin_count"), 0}};
    return makeResultResponse(id, wrapToolResult(p));
  }
  if (m_pluginBridge && m_pluginBridge->hasPluginTool(name)) {
    QJsonObject out; int ec = ErrorCode::kInternalError; QString em;
    if (!m_pluginBridge->invokePluginTool(name, args, m_accessMode == McpAccessMode::ReadWrite, &out, &ec, &em))
      return makeErrorResponse(id, ec, em);
    return makeResultResponse(id, wrapToolResult(out));
  }
  return makeErrorResponse(id, ErrorCode::kInvalidParams, QStringLiteral("Unknown MCP tool '%1'.").arg(name));
}

QJsonObject McpToolRegistry::handleResourceRead(const QJsonValue& id, const QJsonObject& params) {
  const QString uri = params.value(QStringLiteral("uri")).toString().trimmed();
  QJsonObject payload;
  if (uri == QLatin1String("gridlock://session/summary")) {
    payload = buildSessionStatusPayload();
    payload[QStringLiteral("ranks")] = buildListRanksPayload().value(QStringLiteral("ranks"));
  } else if (uri == QLatin1String("gridlock://mpi/queues")) {
    payload = buildMpiQueuesResourcePayload();
  } else if (uri == QLatin1String("gridlock://openmp/teams")) {
    payload = buildOpenMpStatePayload();
  } else if (uri == QLatin1String("gridlock://diagnostics/report")) {
    payload = buildDiagnosticsReportPayload();
  } else if (m_pluginBridge && m_pluginBridge->hasPluginResource(uri)) {
    QString mime, text, em; int ec = ErrorCode::kInternalError;
    if (!m_pluginBridge->readPluginResource(uri, &mime, &text, &ec, &em)) return makeErrorResponse(id, ec, em);
    return makeResultResponse(id, QJsonObject{{QStringLiteral("contents"), QJsonArray{QJsonObject{
        {QStringLiteral("uri"), uri}, {QStringLiteral("mimeType"), mime}, {QStringLiteral("text"), text}}}}});
  } else {
    return makeErrorResponse(id, ErrorCode::kResourceNotFound,
                             QStringLiteral("Unknown MCP resource URI '%1'.").arg(uri));
  }

  QJsonArray contents;
  contents.append(QJsonObject{
      {QStringLiteral("uri"), uri},
      {QStringLiteral("mimeType"), QStringLiteral("application/json")},
      {QStringLiteral("text"), QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented))},
  });
  return makeResultResponse(id, QJsonObject{{QStringLiteral("contents"), contents}});
}

QJsonObject McpToolRegistry::buildSessionStatusPayload() const {
  const int procCount = m_coordinator ? (std::min)(m_coordinator->processCount(), mpi::kMaxMpiRanks) : 0;
  int running = 0, stopped = 0, finalizing = 0, exited = 0;
  for (const auto& [r, st] : m_rankStates) {
    Q_UNUSED(r);
    if (st.isRunning()) ++running;
    else if (st.isFinalizing()) ++finalizing;
    else if (st.isStopped()) ++stopped;
    else if (st.isExited()) ++exited;
  }
  return QJsonObject{
      {QStringLiteral("connected"), m_coordinator != nullptr},
      {QStringLiteral("engine"), m_coordinator ? m_coordinator->activeEngineName() : QStringLiteral("none")},
      {QStringLiteral("binary"), m_coordinator ? m_coordinator->currentBinaryPath() : QString()},
      {QStringLiteral("rank_count"), procCount},
      {QStringLiteral("max_ranks"), mpi::kMaxMpiRanks},
      {QStringLiteral("access_mode"), accessModeString()},
      {QStringLiteral("running_ranks"), running},
      {QStringLiteral("stopped_ranks"), stopped},
      {QStringLiteral("finalizing_ranks"), finalizing},
      {QStringLiteral("exited_ranks"), exited},
      {QStringLiteral("collective_mismatch"), m_collectiveAnalyzer ? m_collectiveAnalyzer->hasCollectiveMismatch() : false},
      {QStringLiteral("last_deadlock_alert"), m_deadlockAnalyzer ? m_deadlockAnalyzer->lastDiagnosticAlert() : QString()},
  };
}

QJsonObject McpToolRegistry::buildListRanksPayload() const {
  const int procCount = m_coordinator ? (std::min)(m_coordinator->processCount(), mpi::kMaxMpiRanks) : 0;
  const int maxRank = (std::max)(procCount, static_cast<int>(m_rankStates.size()));
  QJsonArray ranksArr;
  for (int r = 0; r < maxRank && r < mpi::kMaxMpiRanks; ++r) {
    QJsonObject entry;
    entry[QStringLiteral("rank")] = r;
    entry[QStringLiteral("pid")] = m_coordinator ? static_cast<qint64>(m_coordinator->pidForRank(r)) : 0;
    if (auto it = m_rankStates.find(r); it != m_rankStates.end()) {
      const auto& st = it->second;
      entry[QStringLiteral("state")] = st.stateString();
      entry[QStringLiteral("file")] = st.currentFile;
      entry[QStringLiteral("line")] = st.currentLine;
      entry[QStringLiteral("function")] = st.currentFunction;
      entry[QStringLiteral("finalizing")] = st.isFinalizing();
    } else {
      entry[QStringLiteral("state")] = QStringLiteral("idle");
    }
    if (m_collectiveAnalyzer) {
      if (const auto cs = m_collectiveAnalyzer->rankState(r); cs.has_value()) {
        entry[QStringLiteral("in_mpi_wait")] = cs->inMpiWait;
        entry[QStringLiteral("collective")] = cs->collective;
      }
    }
    ranksArr.append(entry);
  }
  return QJsonObject{{QStringLiteral("ranks"), ranksArr}, {QStringLiteral("count"), ranksArr.size()}};
}

QJsonObject McpToolRegistry::buildCallStackPayload(int rank, bool merged, const QString& grouping) const {
  if (merged) {
    hpc::ParallelStackTrie trie;
    trie.setGroupingMode(grouping.trimmed().toLower() == QLatin1String("function")
                             ? hpc::StackGroupingMode::FunctionOnly
                             : hpc::StackGroupingMode::FunctionAndLocation);
    for (auto it = m_cachedStacks.constBegin(); it != m_cachedStacks.constEnd(); ++it) {
      trie.updateRankStack(it.key(), it.value());
    }
    int totalRanks = 0;
    const auto root = trie.buildMergedTree(&totalRanks);
    QJsonArray roots;
    if (root) {
      for (const auto& ch : root->children) roots.append(serializeStackNode(ch, totalRanks));
    }
    return QJsonObject{
        {QStringLiteral("merged"), true},
        {QStringLiteral("total_ranks"), totalRanks},
        {QStringLiteral("grouping"), grouping},
        {QStringLiteral("tree"), roots},
    };
  }

  QJsonArray framesArr;
  const auto cachedFrames = m_cachedStacks.value(rank);
  for (const auto& fr : cachedFrames) {
    framesArr.append(QJsonObject{{QStringLiteral("level"), fr.level}, {QStringLiteral("function"), fr.function},
                                 {QStringLiteral("file"), fr.file}, {QStringLiteral("line"), fr.line},
                                 {QStringLiteral("address"), QStringLiteral("0x%1").arg(fr.address, 0, 16)}});
  }
  return QJsonObject{{QStringLiteral("merged"), false}, {QStringLiteral("rank"), rank}, {QStringLiteral("frames"), framesArr}};
}

QJsonObject McpToolRegistry::buildListVariablesPayload(int rank) const {
  const QJsonArray locals = m_cachedLocals.value(rank);
  QJsonArray annotated;
  for (const auto& v : locals) {
    QJsonObject obj = v.toObject();
    if (const auto fp = analyzers::FloatingPointDiagnostics::analyzeVariableFpDiagnostic(
            obj.value(QStringLiteral("name")).toString(), obj.value(QStringLiteral("type")).toString(),
            obj.value(QStringLiteral("value")).toString());
        fp.has_value()) {
      obj[QStringLiteral("fp_diagnostic")] = QJsonObject{{QStringLiteral("badge"), fp->badge}, {QStringLiteral("message"), fp->message}};
    }
    annotated.append(obj);
  }
  return QJsonObject{{QStringLiteral("rank"), rank}, {QStringLiteral("variables"), annotated}};
}

QJsonObject McpToolRegistry::buildMpiQueuesResourcePayload() const {
  if (!m_queueAnalyzer) {
    return QJsonObject{{QStringLiteral("available"), false}};
  }
  if (auto* gdb = dynamic_cast<gridlock::GdbRankCoordinator*>(m_coordinator.data())) {
    const QString prefix = gdb->activePmpiShmPrefix();
    if (!prefix.isEmpty()) {
      (void)m_queueAnalyzer->ingestSharedMemorySession(prefix, (std::max)(1, gdb->processCount()));
    }
  }
  const auto snap = m_queueAnalyzer->snapshot();
  auto serializeQueueList = [](const QVector<MpiQueueEntry>& list) {
    QJsonArray arr;
    for (const auto& e : list) {
      arr.append(QJsonObject{{QStringLiteral("rank"), e.rank}, {QStringLiteral("peer"), e.peer},
                             {QStringLiteral("tag"), e.tag}, {QStringLiteral("bytes"), static_cast<qint64>(e.bytes)},
                             {QStringLiteral("communicator"), e.comm}, {QStringLiteral("primitive"), e.primitive},
                             {QStringLiteral("callsite"), e.formattedCallsite()}});
    }
    return arr;
  };
  QJsonArray diagArr, collFindings, rmaFindings;
  for (const auto& d : snap.diagnostics) {
    diagArr.append(QJsonObject{{QStringLiteral("rank"), d.rank}, {QStringLiteral("peer"), d.peer},
                               {QStringLiteral("status"), d.status}, {QStringLiteral("summary"), d.summary},
                               {QStringLiteral("file"), d.callsiteFile}, {QStringLiteral("line"), d.callsiteLine}});
  }
  for (const auto& cf : snap.collectiveFindings) {
    QJsonArray rArr;
    for (int r : cf.involvedRanks) rArr.append(r);
    collFindings.append(QJsonObject{{QStringLiteral("is_error"), cf.isError}, {QStringLiteral("communicator"), cf.communicator},
                                    {QStringLiteral("primitive"), cf.primitive}, {QStringLiteral("involved_ranks"), rArr},
                                    {QStringLiteral("summary"), cf.summary}, {QStringLiteral("detail"), cf.detail}});
  }
  for (const auto& rf : snap.rmaReport.findings) {
    QJsonArray rArr;
    for (int r : rf.involvedRanks) rArr.append(r);
    rmaFindings.append(QJsonObject{{QStringLiteral("is_error"), rf.isError}, {QStringLiteral("primary_rank"), rf.primaryRank},
                                   {QStringLiteral("involved_ranks"), rArr}, {QStringLiteral("target"), rf.targetLabel},
                                   {QStringLiteral("summary"), rf.summary}});
  }
  return QJsonObject{
      {QStringLiteral("available"), true},
      {QStringLiteral("posted_receives"), serializeQueueList(snap.postedReceives)},
      {QStringLiteral("unexpected_messages"), serializeQueueList(snap.unexpectedMessages)},
      {QStringLiteral("active_sends"), serializeQueueList(snap.activeSends)},
      {QStringLiteral("open_requests_count"), snap.openRequests.size()},
      {QStringLiteral("diagnostics"), diagArr},
      {QStringLiteral("collective_validation"), collFindings},
      {QStringLiteral("rma_windows_count"), snap.rmaReport.windows.size()},
      {QStringLiteral("rma_active_epochs"), snap.rmaReport.activeEpochCount()},
      {QStringLiteral("rma_findings"), rmaFindings},
  };
}

QJsonObject McpToolRegistry::buildMpiDiagnosticsPayload() const {
  QJsonArray dlArr;
  for (const auto& e : m_deadlockEvents) dlArr.append(e);
  QJsonArray cycArr;
  for (const auto& c : m_waitCycles) cycArr.append(c);
  QJsonArray divArr;
  for (const auto& d : m_collectiveDivergences) divArr.append(d);

  QJsonArray alignGroups;
  bool hasMismatch = false;
  if (m_collectiveAnalyzer) {
    hasMismatch = m_collectiveAnalyzer->hasCollectiveMismatch();
    for (const auto& g : m_collectiveAnalyzer->alignmentGroups()) {
      QJsonArray rArr;
      for (int r : g.ranks) rArr.append(r);
      alignGroups.append(QJsonObject{
          {QStringLiteral("caller_location"), g.callerLocation},
          {QStringLiteral("collective"), g.collective},
          {QStringLiteral("ranks"), rArr},
          {QStringLiteral("rank_set_label"), g.rankSetLabel},
          {QStringLiteral("status"), g.status},
          {QStringLiteral("is_mismatch"), g.isMismatch},
      });
    }
  }
  return QJsonObject{
      {QStringLiteral("last_alert"), m_deadlockAnalyzer ? m_deadlockAnalyzer->lastDiagnosticAlert() : QString()},
      {QStringLiteral("deadlocks"), dlArr},
      {QStringLiteral("wait_cycles"), cycArr},
      {QStringLiteral("collective_divergences"), divArr},
      {QStringLiteral("collective_mismatch"), hasMismatch},
      {QStringLiteral("collective_alignment"), alignGroups},
      {QStringLiteral("queues_and_rma"), buildMpiQueuesResourcePayload()},
  };
}

QJsonObject McpToolRegistry::buildOpenMpStatePayload() const {
  const auto rep = hpc::OmpConcurrencyAnalyzer::analyze(m_openMpSnapshot, {}, m_cachedStacks);
  QJsonArray teamsArr;
  auto appendTeam = [&](const auto& self, const hpc::OmpTeamInfo& t) -> void {
    teamsArr.append(QJsonObject{
        {QStringLiteral("team_id"), static_cast<qint64>(t.teamId)},
        {QStringLiteral("parallel_level"), t.parallelLevel},
        {QStringLiteral("thread_count"), t.totalThreadCount()},
        {QStringLiteral("barrier_waiters"), t.barrierWaitingCount()},
        {QStringLiteral("region_name"), t.regionName},
        {QStringLiteral("source_location"), t.sourceLocation},
    });
    for (const auto& nested : t.nestedTeams) self(self, nested);
  };
  for (const auto& reg : m_openMpSnapshot.regions) {
    for (const auto& t : reg.teams) appendTeam(appendTeam, t);
  }
  QJsonArray stragglerArr;
  for (const auto& s : rep.stragglers) {
    stragglerArr.append(QJsonObject{
        {QStringLiteral("team_id"), static_cast<qint64>(s.teamId)},
        {QStringLiteral("debugger_thread_id"), s.debuggerThreadId},
        {QStringLiteral("omp_thread_num"), s.ompThreadNum},
        {QStringLiteral("active_function"), s.activeFunction},
        {QStringLiteral("file"), s.sourceFile},
        {QStringLiteral("line"), s.sourceLine},
        {QStringLiteral("waiting_peers"), s.waitingPeerCount},
        {QStringLiteral("team_size"), s.teamSize},
    });
  }
  QJsonArray dlArr;
  for (const auto& d : rep.deadlocks) {
    QJsonArray tids;
    for (int tid : d.involvedThreadIds) tids.append(tid);
    dlArr.append(QJsonObject{
        {QStringLiteral("title"), d.title},
        {QStringLiteral("summary"), d.summary},
        {QStringLiteral("involved_threads"), tids},
        {QStringLiteral("file"), d.sourceFile},
        {QStringLiteral("line"), d.sourceLine},
    });
  }
  return QJsonObject{
      {QStringLiteral("has_openmp_runtime"), m_openMpSnapshot.hasOpenmpRuntime},
      {QStringLiteral("backend_mode"), m_openMpSnapshot.backendMode},
      {QStringLiteral("teams"), teamsArr},
      {QStringLiteral("thread_count"), m_openMpSnapshot.totalOmpThreads()},
      {QStringLiteral("barrier_waiters"), m_openMpSnapshot.totalBarrierWaiters()},
      {QStringLiteral("task_count"), m_openMpSnapshot.tasks.size()},
      {QStringLiteral("icv_count"), m_openMpSnapshot.icvs.size()},
      {QStringLiteral("lock_count"), m_openMpSnapshot.locks.size()},
      {QStringLiteral("has_stragglers"), rep.hasStragglers()},
      {QStringLiteral("stragglers"), stragglerArr},
      {QStringLiteral("has_deadlocks"), rep.hasDeadlocks()},
      {QStringLiteral("deadlocks"), dlArr},
  };
}

QJsonObject McpToolRegistry::buildDiagnosticsReportPayload() const {
  return QJsonObject{
      {QStringLiteral("tool"), QStringLiteral("GridLock")},
      {QStringLiteral("version"), Version::string()},
      {QStringLiteral("session"), buildSessionStatusPayload()},
      {QStringLiteral("ranks"), buildListRanksPayload().value(QStringLiteral("ranks"))},
      {QStringLiteral("mpi"), buildMpiDiagnosticsPayload()},
      {QStringLiteral("openmp"), buildOpenMpStatePayload()},
  };
}

QJsonObject McpToolRegistry::executeEvaluateExpression(const QJsonValue& id, const QJsonObject& args) {
  const QString expr = args.value(QStringLiteral("expression")).toString().trimmed();
  const int rank = args.value(QStringLiteral("rank")).toInt(0);
  const bool allowSideEffects = args.value(QStringLiteral("allow_side_effects")).toBool(false);
  if (expr.isEmpty()) {
    return makeErrorResponse(id, ErrorCode::kInvalidParams, QStringLiteral("Missing non-empty 'expression'."));
  }
  if (rank < 0 || rank >= mpi::kMaxMpiRanks) {
    return makeErrorResponse(id, ErrorCode::kInvalidParams,
                             QStringLiteral("Rank %1 out of single-host bounds (0..%2).")
                                 .arg(rank).arg(mpi::kMaxMpiRanks - 1));
  }
  if (m_accessMode == McpAccessMode::ReadOnly &&
      (allowSideEffects || isPotentiallyMutatingExpression(expr))) {
    return makeErrorResponse(
        id, ErrorCode::kPermissionDenied,
        QStringLiteral("Read-only MCP mode blocks expressions with potential side effects ('%1'). "
                       "Enable explicit read-write opt-in to execute mutating evaluations.")
            .arg(expr));
  }
  const std::string exprUtf8 = expr.toStdString();
  const auto san = MiSanitizer::sanitize(exprUtf8);
  if (!MiSanitizer::isSafeUserInput(exprUtf8) || san.dropped) {
    return makeErrorResponse(id, ErrorCode::kPermissionDenied,
                             QStringLiteral("Expression rejected by MiSanitizer security policy."));
  }
  if (!m_coordinator) {
    return makeResultResponse(id, wrapToolResult(QJsonObject{
        {QStringLiteral("rank"), rank},
        {QStringLiteral("expression"), expr},
        {QStringLiteral("error"), QStringLiteral("No active debugger coordinator connected.")},
    }, true));
  }

  // Fast path: match cached local variable if exact identifier name (read-only expressions only).
  const bool mutating = allowSideEffects || isPotentiallyMutatingExpression(expr);
  if (!mutating) {
    const QJsonArray cachedLocals = m_cachedLocals.value(rank);
    for (const auto& v : cachedLocals) {
      const QJsonObject obj = v.toObject();
      if (obj.value(QStringLiteral("name")).toString() == expr) {
        return makeResultResponse(id, wrapToolResult(QJsonObject{
            {QStringLiteral("rank"), rank},
            {QStringLiteral("expression"), expr},
            {QStringLiteral("value"), obj.value(QStringLiteral("value")).toString()},
            {QStringLiteral("type"), obj.value(QStringLiteral("type")).toString()},
            {QStringLiteral("source"), QStringLiteral("cached_local")},
        }));
      }
    }
  } else {
    m_cachedLocals.remove(rank);
  }

  QString evalResult;
  bool gotResult = false;
  QEventLoop waitLoop;
  const QPointer<McpToolRegistry> selfGuard(this);
  const QPointer<::IBackendCoordinator> coordGuard(m_coordinator);
  QMetaObject::Connection conn = connect(
      m_coordinator.data(), &::IBackendCoordinator::expressionEvaluated, &waitLoop,
      [&](int r, const QString& e, const QString& res) {
        if (r == rank && e == expr) {
          evalResult = res;
          gotResult = true;
          waitLoop.quit();
        }
      });
  QMetaObject::Connection selfDestroyedConn = connect(this, &QObject::destroyed, &waitLoop, &QEventLoop::quit);
  QMetaObject::Connection coordDestroyedConn =
      connect(m_coordinator.data(), &QObject::destroyed, &waitLoop, &QEventLoop::quit);
  QTimer::singleShot(1200, &waitLoop, &QEventLoop::quit);
  m_coordinator->evaluateExpression(rank, expr);
  if (!gotResult && selfGuard && coordGuard) waitLoop.exec();
  QObject::disconnect(conn);
  QObject::disconnect(selfDestroyedConn);
  QObject::disconnect(coordDestroyedConn);

  return makeResultResponse(id, wrapToolResult(QJsonObject{
      {QStringLiteral("rank"), rank},
      {QStringLiteral("expression"), expr},
      {QStringLiteral("evaluated"), gotResult},
      {QStringLiteral("value"), gotResult ? evalResult : QStringLiteral("<pending or timed out>")},
  }, !gotResult));
}

QJsonObject McpToolRegistry::executeSetBreakpoint(const QJsonValue& id, const QJsonObject& args) {
  if (m_accessMode != McpAccessMode::ReadWrite) {
    return makeErrorResponse(
        id, ErrorCode::kPermissionDenied,
        QStringLiteral("Tool 'set_breakpoint' requires explicit read-write opt-in (server is in read-only mode)."));
  }
  const QString file = args.value(QStringLiteral("file")).toString().trimmed();
  const int line = args.value(QStringLiteral("line")).toInt(0);
  const QString symbol = args.value(QStringLiteral("symbol")).toString().trimmed();
  const QString cond = args.value(QStringLiteral("condition")).toString().trimmed();
  const int rank = args.value(QStringLiteral("rank")).toInt(-1);
  if (rank < -1 || rank >= mpi::kMaxMpiRanks) {
    return makeErrorResponse(id, ErrorCode::kInvalidParams,
                             QStringLiteral("Rank %1 out of single-host bounds (-1 or 0..%2).")
                                 .arg(rank).arg(mpi::kMaxMpiRanks - 1));
  }
  if (!m_coordinator) {
    return makeErrorResponse(id, ErrorCode::kInternalError, QStringLiteral("No active debugger coordinator connected."));
  }
  if (!file.isEmpty() && line > 0) {
    m_coordinator->setBreakpoint(file, line, cond, rank);
    return makeResultResponse(id, wrapToolResult(QJsonObject{
        {QStringLiteral("status"), QStringLiteral("installed")},
        {QStringLiteral("file"), file},
        {QStringLiteral("line"), line},
        {QStringLiteral("rank"), rank},
    }));
  }
  if (!symbol.isEmpty()) {
    m_coordinator->setSymbolicBreakpoint(symbol, cond, rank, true);
    return makeResultResponse(id, wrapToolResult(QJsonObject{
        {QStringLiteral("status"), QStringLiteral("installed")},
        {QStringLiteral("symbol"), symbol},
        {QStringLiteral("rank"), rank},
    }));
  }
  return makeErrorResponse(id, ErrorCode::kInvalidParams,
                           QStringLiteral("Specify either ('file' and positive 'line') or 'symbol'."));
}

QJsonObject McpToolRegistry::executeRemoveBreakpoint(const QJsonValue& id, const QJsonObject& args) {
  if (m_accessMode != McpAccessMode::ReadWrite) {
    return makeErrorResponse(
        id, ErrorCode::kPermissionDenied,
        QStringLiteral("Tool 'remove_breakpoint' requires explicit read-write opt-in (server is in read-only mode)."));
  }
  const QString file = args.value(QStringLiteral("file")).toString().trimmed();
  const int line = args.value(QStringLiteral("line")).toInt(0);
  const QString symbol = args.value(QStringLiteral("symbol")).toString().trimmed();
  if (!m_coordinator) {
    return makeErrorResponse(id, ErrorCode::kInternalError, QStringLiteral("No active debugger coordinator connected."));
  }
  if (!file.isEmpty() && line > 0) {
    m_coordinator->removeBreakpoint(file, line);
    return makeResultResponse(id, wrapToolResult(QJsonObject{
        {QStringLiteral("status"), QStringLiteral("removed")},
        {QStringLiteral("file"), file},
        {QStringLiteral("line"), line},
    }));
  }
  if (!symbol.isEmpty()) {
    m_coordinator->removeSymbolicBreakpoint(symbol);
    return makeResultResponse(id, wrapToolResult(QJsonObject{
        {QStringLiteral("status"), QStringLiteral("removed")},
        {QStringLiteral("symbol"), symbol},
    }));
  }
  return makeErrorResponse(id, ErrorCode::kInvalidParams,
                           QStringLiteral("Specify either ('file' and positive 'line') or 'symbol'."));
}

QJsonObject McpToolRegistry::executeStepExecution(const QJsonValue& id, const QJsonObject& args) {
  if (m_accessMode != McpAccessMode::ReadWrite) {
    return makeErrorResponse(
        id, ErrorCode::kPermissionDenied,
        QStringLiteral("Tool 'step_execution' requires explicit read-write opt-in (server is in read-only mode)."));
  }
  const QString action = args.value(QStringLiteral("action")).toString().trimmed().toLower();
  const int rank = args.value(QStringLiteral("rank")).toInt(-1);
  if (rank < -1 || rank >= mpi::kMaxMpiRanks) {
    return makeErrorResponse(id, ErrorCode::kInvalidParams,
                             QStringLiteral("Rank %1 out of single-host bounds (-1 or 0..%2).")
                                 .arg(rank).arg(mpi::kMaxMpiRanks - 1));
  }
  if (!m_coordinator) {
    return makeErrorResponse(id, ErrorCode::kInternalError, QStringLiteral("No active debugger coordinator connected."));
  }
  if (rank >= 0) {
    m_cachedLocals.remove(rank);
    m_cachedStacks.remove(rank);
  } else {
    m_cachedLocals.clear();
    m_cachedStacks.clear();
  }
  const int threadIdArg = (rank >= 0) ? (rank + 1) : 0;
  QString warning;
  if (action == QLatin1String("continue")) {
    if (rank >= 0 && m_collectiveAnalyzer) {
      (void)m_collectiveAnalyzer->shouldGuardSingleRankContinue(rank, false, &warning);
    }
    m_coordinator->continueExecution(threadIdArg);
  } else if (action == QLatin1String("step_over")) {
    m_coordinator->stepOver(threadIdArg);
  } else if (action == QLatin1String("step_into")) {
    m_coordinator->stepInto(threadIdArg);
  } else if (action == QLatin1String("pause")) {
    if (rank >= 0) m_coordinator->pauseRank(rank);
    else m_coordinator->haltAll();
  } else {
    return makeErrorResponse(id, ErrorCode::kInvalidParams,
                             QStringLiteral("Invalid 'action' '%1' (expected continue, step_over, step_into, pause).").arg(action));
  }
  QJsonObject res = {{QStringLiteral("status"), QStringLiteral("dispatched")},
                     {QStringLiteral("action"), action},
                     {QStringLiteral("rank"), rank}};
  if (!warning.isEmpty()) res[QStringLiteral("warning")] = warning;
  return makeResultResponse(id, wrapToolResult(res));
}

}  // namespace gridlock::core::mcp
