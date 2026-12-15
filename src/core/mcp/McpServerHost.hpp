/// @file McpServerHost.hpp
/// @brief Model Context Protocol (MCP) JSON-RPC 2.0 transport host supporting `stdio`
///        (`gridlock --mcp-stdio`) and localhost-only (`127.0.0.1`) HTTP / SSE endpoints.

#pragma once

#include "McpToolRegistry.hpp"

#include <QByteArray>
#include <QHash>
#include <QHostAddress>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

class QEventLoop;
class QTcpServer;
class QTcpSocket;

namespace gridlock::core::mcp {

/// @brief Hosts GridLock's MCP JSON-RPC 2.0 server over `stdio` or localhost (`127.0.0.1`) HTTP/SSE.
class McpServerHost : public QObject {
  Q_OBJECT

 public:
  /// @brief Callback invoked with each serialized JSON-RPC response frame produced in stdio mode.
  using StdioWriteCallback = std::function<void(const QByteArray& frame)>;

  /// @brief Default localhost TCP port for the opt-in SSE MCP server.
  static constexpr quint16 kDefaultSsePort = 7331;
  /// @brief Hard ceiling on HTTP request body size (1 MiB) to prevent memory exhaustion.
  static constexpr int kMaxHttpBodyBytes = 1024 * 1024;
  /// @brief Hard ceiling on HTTP header block size (16 KiB) before `\r\n\r\n`.
  static constexpr int kMaxHttpHeaderBytes = 16 * 1024;
  /// @brief Hard ceiling on buffered stdio framing bytes (4 MiB).
  static constexpr int kMaxStdioBufferBytes = 4 * 1024 * 1024;

  explicit McpServerHost(QObject* parent = nullptr);
  ~McpServerHost() override;

  /// @brief Returns the underlying MCP tool & resource registry.
  [[nodiscard]] McpToolRegistry& registry() noexcept { return m_registry; }
  [[nodiscard]] const McpToolRegistry& registry() const noexcept { return m_registry; }

  /// @brief Convenience passthrough binding the live debugger coordinator.
  void setCoordinator(::IBackendCoordinator* coordinator);
  /// @brief Convenience passthrough binding MPI diagnostic analyzers.
  void setAnalyzers(DeadlockAnalyzer* deadlockAnalyzer,
                    MpiCollectiveAnalyzer* collectiveAnalyzer,
                    MpiQueueAnalyzer* queueAnalyzer);
  /// @brief Convenience passthrough binding the active `PluginManager` and `McpPluginBridge`.
  void setPluginManager(plugins::PluginManager* pluginManager);
  /// @brief Convenience passthrough directly binding a `McpPluginBridge`.
  void setPluginBridge(McpPluginBridge* pluginBridge);

  /// @brief Configures read-only (default) vs. explicit opt-in read-write tool access.
  void setAccessMode(McpAccessMode mode) noexcept;
  [[nodiscard]] McpAccessMode accessMode() const noexcept { return m_registry.accessMode(); }

  /// @brief Starts the localhost-only (`127.0.0.1`) HTTP / SSE server on `port` (`0` = ephemeral).
  [[nodiscard]] bool startSseServer(quint16 port = kDefaultSsePort, QString* outError = nullptr);
  /// @brief Stops the localhost SSE server and closes active SSE streams.
  void stopSseServer();

  /// @brief Returns true when the localhost HTTP / SSE server is actively listening.
  [[nodiscard]] bool isSseRunning() const;
  /// @brief Returns the bound TCP port (`0` when stopped).
  [[nodiscard]] quint16 ssePort() const;
  /// @brief Returns the bound listening address (always `QHostAddress::LocalHost` when running).
  [[nodiscard]] QHostAddress serverAddress() const;
  /// @brief Returns `http://127.0.0.1:<port>/sse` when running, or empty when stopped.
  [[nodiscard]] QString sseEndpointUrl() const;
  /// @brief Returns the count of currently connected localhost SSE clients.
  [[nodiscard]] int activeSseClientCount() const noexcept { return m_sseClients.size(); }

  /// @brief Overrides the stdio output writer (defaults to writing NDJSON to `stdout` + `fflush`).
  void setStdioWriteCallback(StdioWriteCallback cb);

  /// @brief Feeds raw bytes into the stdio JSON-RPC parser (supports NDJSON and `Content-Length`).
  void feedStdioBytes(const QByteArray& bytes);

  /// @brief Runs the blocking `stdio` JSON-RPC server loop on the Qt event loop until stdin EOF or stop request.
  /// @returns `0` on clean EOF or signal-driven shutdown.
  int runStdioLoop();

  /// @brief Requests clean termination of an active `runStdioLoop()` (e.g. on SIGTERM/SIGINT).
  void requestStdioStop();

 signals:
  /// @brief Emitted whenever the localhost SSE server starts or stops.
  void sseStateChanged(bool running, quint16 port);
  /// @brief Emitted when a stdio JSON-RPC loop finishes cleanly at EOF.
  void stdioClosed();

 private:
  void dispatchJsonPayload(const QByteArray& payload,
                           const std::function<void(const QByteArray&)>& sendCompactJson);
  void emitStdioFrame(const QByteArray& compactJson);
  void processStdioBuffer();
  void finishStdioLoopIfIdle();

  void handleNewTcpConnection();
  void handleSocketReadyRead(QTcpSocket* socket);
  void processHttpRequest(QTcpSocket* socket,
                          const QByteArray& method,
                          const QByteArray& rawTarget,
                          const QByteArray& contentType,
                          const QByteArray& body);
  void sendHttpResponse(QTcpSocket* socket,
                        int statusCode,
                        const QByteArray& statusText,
                        const QByteArray& contentType,
                        const QByteArray& body,
                        bool closeAfter = true);
  void pushSseMessage(const QString& sessionId, const QByteArray& compactJson);

  McpToolRegistry m_registry;
  QTcpServer* m_tcpServer = nullptr;
  QHash<QTcpSocket*, QByteArray> m_httpBuffers;
  QHash<QString, QPointer<QTcpSocket>> m_sseClients;
  QByteArray m_stdioBuffer;
  QByteArray m_pendingStdioBytes;
  StdioWriteCallback m_stdioWriter;
  QPointer<QEventLoop> m_activeStdioLoop;
  quint64 m_nextSessionSeq = 1;
  int m_stdioWakeupWriteFd = -1;
  bool m_useContentLengthReply = false;
  bool m_dispatchingStdio = false;
  bool m_pendingStdioEof = false;
};

}  // namespace gridlock::core::mcp
