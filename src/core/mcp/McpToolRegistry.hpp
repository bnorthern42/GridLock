/// @file McpToolRegistry.hpp
/// @brief Model Context Protocol (MCP) JSON-RPC 2.0 tool & resource registry bridged to
///        `IBackendCoordinator`, MPI/OpenMP analyzers, and read-only/read-write permission guards.

#pragma once

#include "McpPluginBridge.hpp"
#include "core/hpc/IBackendCoordinator.hpp"
#include "core/hpc/analysis/ParallelStackTrie.hpp"
#include "core/hpc/openmp/OmpConcurrencyAnalyzer.hpp"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include <unordered_map>

namespace gridlock {
struct RankState;
}  // namespace gridlock

namespace gridlock::core {
class DeadlockAnalyzer;
class MpiCollectiveAnalyzer;
class MpiQueueAnalyzer;
namespace plugins {
class PluginManager;
}  // namespace plugins
}  // namespace gridlock::core

namespace gridlock::core::mcp {

/// @brief Access policy gating execution-mutating MCP tools.
enum class McpAccessMode {
  /// @brief Default safe inspection mode; rejects breakpoints, stepping, and side-effecting evals.
  ReadOnly = 0,
  /// @brief Explicit opt-in mode permitting breakpoints, stepping, and arbitrary GDB/DAP evals.
  ReadWrite = 1,
};

/// @brief JSON-RPC 2.0 standard and MCP-specific error codes.
namespace ErrorCode {
inline constexpr int kParseError = -32700;
inline constexpr int kInvalidRequest = -32600;
inline constexpr int kMethodNotFound = -32601;
inline constexpr int kInvalidParams = -32602;
inline constexpr int kInternalError = -32603;
inline constexpr int kResourceNotFound = -32002;
inline constexpr int kPermissionDenied = -32003;
}  // namespace ErrorCode

/// @brief Stateful MCP tool/resource dispatcher observing live debugger and analyzer signals.
class McpToolRegistry : public QObject {
  Q_OBJECT

 public:
  explicit McpToolRegistry(QObject* parent = nullptr);
  ~McpToolRegistry() override = default;

  /// @brief Binds the live debugger backend coordinator (`GdbRankCoordinator` or `DapCoordinator`).
  void setCoordinator(::IBackendCoordinator* coordinator);
  /// @brief Binds MPI/OpenMP diagnostic analyzers for live inspection queries.
  void setAnalyzers(DeadlockAnalyzer* deadlockAnalyzer,
                    MpiCollectiveAnalyzer* collectiveAnalyzer,
                    MpiQueueAnalyzer* queueAnalyzer);
  /// @brief Binds the active `PluginManager` (and its `McpPluginBridge`) for plugin MCP tools, resources, and `list_loaded_plugins`.
  void setPluginManager(plugins::PluginManager* pluginManager);
  /// @brief Directly binds a `McpPluginBridge` (useful for unit tests without a full `PluginManager`).
  void setPluginBridge(McpPluginBridge* pluginBridge);
  /// @brief Returns the currently bound `McpPluginBridge`, or null if none is bound.
  [[nodiscard]] McpPluginBridge* pluginBridge() const noexcept { return m_pluginBridge.data(); }

  /// @brief Configures read-only (default) vs. explicit opt-in read-write tool access.
  void setAccessMode(McpAccessMode mode) noexcept;
  /// @brief Returns the active MCP access policy.
  [[nodiscard]] McpAccessMode accessMode() const noexcept { return m_accessMode; }
  /// @brief Returns `"read_only"` or `"read_write"`.
  [[nodiscard]] QString accessModeString() const;

  /// @brief Updates cached OpenMP OMPD/libgomp snapshot (used by `get_openmp_state` and resources).
  void setOpenMpSnapshot(const hpc::OmpdSnapshot& snapshot);

  /// @brief Returns true when `expr` contains assignment, increment/decrement, or function-call side effects.
  [[nodiscard]] static bool isPotentiallyMutatingExpression(const QString& expr);

  /// @brief Returns MCP `tools/list` tool descriptors with JSON Schema `inputSchema`.
  [[nodiscard]] QJsonArray listTools() const;

  /// @brief Returns MCP `resources/list` resource descriptors (`gridlock://...`).
  [[nodiscard]] QJsonArray listResources() const;

  /// @brief Dispatches one JSON-RPC 2.0 request object and returns the JSON-RPC response object
  ///        (returns an empty `QJsonObject` for JSON-RPC notifications without an `"id"`).
  [[nodiscard]] QJsonObject handleRequest(const QJsonObject& request);

  /// @brief Builds a JSON-RPC 2.0 error response object.
  [[nodiscard]] static QJsonObject makeErrorResponse(const QJsonValue& id,
                                                     int code,
                                                     const QString& message,
                                                     const QJsonValue& data = QJsonValue());

  /// @brief Builds a JSON-RPC 2.0 success response object.
  [[nodiscard]] static QJsonObject makeResultResponse(const QJsonValue& id,
                                                      const QJsonValue& result);

  /// @brief Builds the `server/discover` payload combining capabilities, tools, and resources.
  [[nodiscard]] QJsonObject buildDiscoveryPayload() const;

 signals:
  /// @brief Emitted when a tool or resource call completes for audit logging.
  void requestHandled(const QString& method, bool ok);

 private:
  [[nodiscard]] QJsonObject handleInitialize(const QJsonValue& id, const QJsonObject& params);
  [[nodiscard]] QJsonObject handleToolCall(const QJsonValue& id, const QJsonObject& params);
  [[nodiscard]] QJsonObject handleResourceRead(const QJsonValue& id, const QJsonObject& params);

  [[nodiscard]] QJsonObject buildSessionStatusPayload() const;
  [[nodiscard]] QJsonObject buildListRanksPayload() const;
  [[nodiscard]] QJsonObject buildCallStackPayload(int rank, bool merged, const QString& grouping) const;
  [[nodiscard]] QJsonObject buildListVariablesPayload(int rank) const;
  [[nodiscard]] QJsonObject buildMpiDiagnosticsPayload() const;
  [[nodiscard]] QJsonObject buildOpenMpStatePayload() const;
  [[nodiscard]] QJsonObject buildMpiQueuesResourcePayload() const;
  [[nodiscard]] QJsonObject buildDiagnosticsReportPayload() const;

  [[nodiscard]] QJsonObject executeEvaluateExpression(const QJsonValue& id, const QJsonObject& args);
  [[nodiscard]] QJsonObject executeSetBreakpoint(const QJsonValue& id, const QJsonObject& args);
  [[nodiscard]] QJsonObject executeRemoveBreakpoint(const QJsonValue& id, const QJsonObject& args);
  [[nodiscard]] QJsonObject executeStepExecution(const QJsonValue& id, const QJsonObject& args);

  QPointer<::IBackendCoordinator> m_coordinator;
  QPointer<DeadlockAnalyzer> m_deadlockAnalyzer;
  QPointer<MpiCollectiveAnalyzer> m_collectiveAnalyzer;
  QPointer<MpiQueueAnalyzer> m_queueAnalyzer;
  QPointer<plugins::PluginManager> m_pluginManager;
  QPointer<McpPluginBridge> m_pluginBridge;
  McpAccessMode m_accessMode = McpAccessMode::ReadOnly;

  std::unordered_map<int, gridlock::RankState> m_rankStates;
  QHash<int, QVector<StackFrameEntry>> m_cachedStacks;
  QHash<int, QJsonArray> m_cachedLocals;
  QVector<QJsonObject> m_deadlockEvents;
  QVector<QJsonObject> m_waitCycles;
  QStringList m_collectiveDivergences;
  hpc::OmpdSnapshot m_openMpSnapshot;
  QList<QMetaObject::Connection> m_coordConns;
  QList<QMetaObject::Connection> m_analyzerConns;
};

}  // namespace gridlock::core::mcp
