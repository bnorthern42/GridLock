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

QJsonObject wrapToolResult(const QJsonObject& structured, bool isError = false) {
  const QString text = QString::fromUtf8(QJsonDocument(structured).toJson(QJsonDocument::Indented));
  return QJsonObject{
      {QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                         {QStringLiteral("text"), text}}}},
      {QStringLiteral("structuredContent"), structured}, {QStringLiteral("isError"), isError},
  };
}


}  // namespace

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
