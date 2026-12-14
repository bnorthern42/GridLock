/**
 * @file McpServerHost.cpp
 * @brief Model Context Protocol (MCP) JSON-RPC 2.0 host over `stdio` and localhost `127.0.0.1` SSE.
 */

#include "McpServerHost.hpp"
#include "McpPluginBridge.hpp"

#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMetaObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace gridlock::core::mcp {

namespace {

bool isLoopbackPeer(const QTcpSocket* socket) {
  if (!socket) return false;
  const QHostAddress peer = socket->peerAddress();
  return peer.isLoopback() || peer == QHostAddress::LocalHost ||
         peer == QHostAddress::LocalHostIPv6;
}

bool isLoopbackHostHeader(const QByteArray& rawHost) {
  const QString trimmed = QString::fromLatin1(rawHost).trimmed().toLower();
  if (trimmed.isEmpty()) return true;
  QString hostOnly = trimmed;
  if (hostOnly.startsWith(QLatin1Char('['))) {
    const int end = hostOnly.indexOf(QLatin1Char(']'));
    if (end <= 1) return false;
    hostOnly = hostOnly.mid(1, end - 1);
  } else if (const int colon = hostOnly.lastIndexOf(QLatin1Char(':')); colon > 0) {
    hostOnly = hostOnly.left(colon);
  }
  return hostOnly == QLatin1String("127.0.0.1") || hostOnly == QLatin1String("localhost") ||
         hostOnly == QLatin1String("::1");
}

bool isAllowedOriginHeader(const QByteArray& rawOrigin) {
  const QString trimmed = QString::fromLatin1(rawOrigin).trimmed();
  if (trimmed.isEmpty()) return true;
  const QUrl url(trimmed);
  if (!url.isValid()) return false;
  const QString scheme = url.scheme().toLower();
  if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) return false;
  const QString host = url.host().toLower();
  return host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") ||
         host == QLatin1String("::1");
}

struct StdioBridge {
  std::mutex mtx;
  McpServerHost* host = nullptr;
  std::atomic<bool> stopRequested{false};
};

}  // namespace

McpServerHost::McpServerHost(QObject* parent) : QObject(parent) {
  m_stdioWriter = [](const QByteArray& frame) {
    std::fwrite(frame.constData(), 1, static_cast<size_t>(frame.size()), stdout);
    std::fflush(stdout);
  };
}

McpServerHost::~McpServerHost() {
  requestStdioStop();
  stopSseServer();
}

void McpServerHost::setCoordinator(::IBackendCoordinator* coordinator) {
  m_registry.setCoordinator(coordinator);
}

void McpServerHost::setAnalyzers(DeadlockAnalyzer* deadlockAnalyzer,
                                 MpiCollectiveAnalyzer* collectiveAnalyzer,
                                 MpiQueueAnalyzer* queueAnalyzer) {
  m_registry.setAnalyzers(deadlockAnalyzer, collectiveAnalyzer, queueAnalyzer);
}

void McpServerHost::setPluginManager(plugins::PluginManager* pluginManager) {
  m_registry.setPluginManager(pluginManager);
  if (McpPluginBridge* bridge = m_registry.pluginBridge()) {
    const bool active = isSseRunning() || !m_activeStdioLoop.isNull();
    bridge->setMcpServerState(active, m_registry.accessMode() == McpAccessMode::ReadWrite);
  }
}

void McpServerHost::setPluginBridge(McpPluginBridge* pluginBridge) {
  m_registry.setPluginBridge(pluginBridge);
  if (pluginBridge) {
    const bool active = isSseRunning() || !m_activeStdioLoop.isNull();
    pluginBridge->setMcpServerState(active, m_registry.accessMode() == McpAccessMode::ReadWrite);
  }
}

void McpServerHost::setAccessMode(McpAccessMode mode) noexcept {
  m_registry.setAccessMode(mode);
  if (McpPluginBridge* bridge = m_registry.pluginBridge()) {
    const bool active = isSseRunning() || !m_activeStdioLoop.isNull();
    bridge->setMcpServerState(active, mode == McpAccessMode::ReadWrite);
  }
}

bool McpServerHost::startSseServer(quint16 port, QString* outError) {
  if (isSseRunning()) {
    if (port == 0 || m_tcpServer->serverPort() == port) {
      return true;
    }
    stopSseServer();
  }

  if (!m_tcpServer) {
    m_tcpServer = new QTcpServer(this);
    connect(m_tcpServer, &QTcpServer::newConnection, this, &McpServerHost::handleNewTcpConnection);
  }

  // Security guardrail: ALWAYS bind strictly to 127.0.0.1 (never 0.0.0.0 / QHostAddress::Any).
  if (!m_tcpServer->listen(QHostAddress::LocalHost, port)) {
    if (outError) *outError = m_tcpServer->errorString();
    return false;
  }

  if (McpPluginBridge* bridge = m_registry.pluginBridge()) {
    bridge->setMcpServerState(true, m_registry.accessMode() == McpAccessMode::ReadWrite);
  }
  emit sseStateChanged(true, m_tcpServer->serverPort());
  return true;
}

void McpServerHost::stopSseServer() {
  const bool wasRunning = isSseRunning();
  const auto sseClients = std::exchange(m_sseClients, {});
  const auto httpSockets = m_httpBuffers.keys();
  m_httpBuffers.clear();

  for (const auto& sock : sseClients) {
    if (sock) {
      sock->disconnect(this);
      sock->disconnectFromHost();
      sock->deleteLater();
    }
  }
  for (QTcpSocket* sock : httpSockets) {
    if (sock) {
      sock->disconnect(this);
      sock->disconnectFromHost();
      sock->deleteLater();
    }
  }

  if (m_tcpServer && m_tcpServer->isListening()) {
    m_tcpServer->close();
  }
  if (McpPluginBridge* bridge = m_registry.pluginBridge()) {
    const bool stillActive = !m_activeStdioLoop.isNull();
    bridge->setMcpServerState(stillActive, stillActive && m_registry.accessMode() == McpAccessMode::ReadWrite);
  }
  if (wasRunning) {
    emit sseStateChanged(false, 0);
  }
}

bool McpServerHost::isSseRunning() const {
  return m_tcpServer != nullptr && m_tcpServer->isListening();
}

quint16 McpServerHost::ssePort() const {
  return isSseRunning() ? m_tcpServer->serverPort() : 0;
}

QHostAddress McpServerHost::serverAddress() const {
  return isSseRunning() ? m_tcpServer->serverAddress() : QHostAddress();
}

QString McpServerHost::sseEndpointUrl() const {
  if (!isSseRunning()) return {};
  return QStringLiteral("http://127.0.0.1:%1/sse").arg(m_tcpServer->serverPort());
}

void McpServerHost::setStdioWriteCallback(StdioWriteCallback cb) {
  m_stdioWriter = std::move(cb);
}

void McpServerHost::dispatchJsonPayload(const QByteArray& payload,
                                        const std::function<void(const QByteArray&)>& sendCompactJson) {
  QJsonParseError parseErr;
  const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseErr);
  if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
    const QJsonObject err = McpToolRegistry::makeErrorResponse(
        QJsonValue(QJsonValue::Null), ErrorCode::kParseError,
        QStringLiteral("JSON parse error: %1").arg(parseErr.errorString()));
    sendCompactJson(QJsonDocument(err).toJson(QJsonDocument::Compact));
    return;
  }

  const QJsonObject resp = m_registry.handleRequest(doc.object());
  if (!resp.isEmpty()) {
    sendCompactJson(QJsonDocument(resp).toJson(QJsonDocument::Compact));
  }
}

void McpServerHost::emitStdioFrame(const QByteArray& compactJson) {
  if (!m_stdioWriter) return;
  if (m_useContentLengthReply) {
    QByteArray framed;
    framed.append("Content-Length: ");
    framed.append(QByteArray::number(compactJson.size()));
    framed.append("\r\n\r\n");
    framed.append(compactJson);
    m_stdioWriter(framed);
  } else {
    m_stdioWriter(compactJson + '\n');
  }
}

void McpServerHost::feedStdioBytes(const QByteArray& bytes) {
  if (bytes.isEmpty()) return;
  if (m_dispatchingStdio) {
    if (m_pendingStdioBytes.size() + bytes.size() <= kMaxStdioBufferBytes) {
      m_pendingStdioBytes.append(bytes);
    }
    return;
  }
  if (m_stdioBuffer.size() + bytes.size() > kMaxStdioBufferBytes) {
    m_stdioBuffer.clear();
    const QJsonObject err = McpToolRegistry::makeErrorResponse(
        QJsonValue(QJsonValue::Null), ErrorCode::kInvalidRequest,
        QStringLiteral("Stdio frame exceeded maximum buffer size."));
    emitStdioFrame(QJsonDocument(err).toJson(QJsonDocument::Compact));
    return;
  }
  m_stdioBuffer.append(bytes);
  processStdioBuffer();
}

void McpServerHost::processStdioBuffer() {
  if (m_dispatchingStdio) return;
  m_dispatchingStdio = true;
  const QPointer<McpServerHost> selfGuard(this);

  while (selfGuard) {
    if (!m_pendingStdioBytes.isEmpty()) {
      if (m_stdioBuffer.size() + m_pendingStdioBytes.size() <= kMaxStdioBufferBytes) {
        m_stdioBuffer.append(m_pendingStdioBytes);
      } else {
        m_stdioBuffer.clear();
      }
      m_pendingStdioBytes.clear();
    }

    int ws = 0;
    while (ws < m_stdioBuffer.size() &&
           (m_stdioBuffer.at(ws) == '\r' || m_stdioBuffer.at(ws) == '\n' ||
            m_stdioBuffer.at(ws) == ' ' || m_stdioBuffer.at(ws) == '\t')) {
      ++ws;
    }
    if (ws > 0) m_stdioBuffer.remove(0, ws);
    if (m_stdioBuffer.isEmpty()) break;

    // Detect Content-Length header framing (LSP / MCP header framing).
    if (m_stdioBuffer.startsWith("Content-Length:") || m_stdioBuffer.startsWith("content-length:")) {
      const int headerEnd = m_stdioBuffer.indexOf("\r\n\r\n");
      if (headerEnd < 0) break;
      const QByteArray headerBlock = m_stdioBuffer.left(headerEnd);
      int contentLen = -1;
      for (const QByteArray& line : headerBlock.split('\n')) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.toLower().startsWith("content-length:")) {
          bool ok = false;
          contentLen = trimmed.mid(15).trimmed().toInt(&ok);
          if (!ok || contentLen < 0 || contentLen > kMaxHttpBodyBytes) contentLen = -1;
        }
      }
      if (contentLen < 0) {
        m_stdioBuffer.remove(0, headerEnd + 4);
        continue;
      }
      const int totalLen = headerEnd + 4 + contentLen;
      if (m_stdioBuffer.size() < totalLen) break;
      const QByteArray payload = m_stdioBuffer.mid(headerEnd + 4, contentLen);
      m_stdioBuffer.remove(0, totalLen);
      m_useContentLengthReply = true;
      dispatchJsonPayload(payload, [selfGuard](const QByteArray& out) {
        if (selfGuard) selfGuard->emitStdioFrame(out);
      });
      continue;
    }

    // Standard MCP stdio newline-delimited JSON-RPC framing.
    const int nl = m_stdioBuffer.indexOf('\n');
    if (nl < 0) break;
    const QByteArray line = m_stdioBuffer.left(nl).trimmed();
    m_stdioBuffer.remove(0, nl + 1);
    if (line.isEmpty()) continue;
    m_useContentLengthReply = false;
    dispatchJsonPayload(line, [selfGuard](const QByteArray& out) {
      if (selfGuard) selfGuard->emitStdioFrame(out);
    });
  }

  if (!selfGuard) return;
  m_dispatchingStdio = false;
  if (m_pendingStdioEof) {
    finishStdioLoopIfIdle();
  }
}

void McpServerHost::finishStdioLoopIfIdle() {
  if (m_dispatchingStdio) {
    m_pendingStdioEof = true;
    return;
  }
  m_pendingStdioEof = false;
  if (!m_pendingStdioBytes.isEmpty()) {
    const QByteArray tail = std::exchange(m_pendingStdioBytes, {});
    feedStdioBytes(tail);
  }
  if (!m_stdioBuffer.trimmed().isEmpty()) {
    feedStdioBytes("\n");
  }
  emit stdioClosed();
  if (m_activeStdioLoop) {
    m_activeStdioLoop->quit();
  }
}

void McpServerHost::requestStdioStop() {
#ifdef Q_OS_UNIX
  const int wakeFd = m_stdioWakeupWriteFd;
  if (wakeFd >= 0) {
    const char b = 'q';
    [[maybe_unused]] const ssize_t n = ::write(wakeFd, &b, 1);
  }
#endif
  if (m_activeStdioLoop) {
    m_activeStdioLoop->quit();
  }
}

int McpServerHost::runStdioLoop() {
  QEventLoop loop;
  m_activeStdioLoop = &loop;
  m_pendingStdioEof = false;
  if (McpPluginBridge* pb = m_registry.pluginBridge()) {
    pb->setMcpServerState(true, m_registry.accessMode() == McpAccessMode::ReadWrite);
  }

  auto bridge = std::make_shared<StdioBridge>();
  bridge->host = this;

#ifdef Q_OS_UNIX
  int wakePipe[2] = {-1, -1};
  if (::pipe2(wakePipe, O_NONBLOCK | O_CLOEXEC) == 0) {
    m_stdioWakeupWriteFd = wakePipe[1];
  }
  const int wakeReadFd = wakePipe[0];
#endif

  std::thread reader([bridge
#ifdef Q_OS_UNIX
                      , wakeReadFd
#endif
  ]() {
    char buf[4096];
    while (!bridge->stopRequested.load(std::memory_order_acquire)) {
#ifdef Q_OS_UNIX
      struct pollfd pfds[2];
      nfds_t nfds = 1;
      pfds[0].fd = STDIN_FILENO;
      pfds[0].events = POLLIN;
      pfds[0].revents = 0;
      if (wakeReadFd >= 0) {
        pfds[1].fd = wakeReadFd;
        pfds[1].events = POLLIN;
        pfds[1].revents = 0;
        nfds = 2;
      }
      const int pr = ::poll(pfds, nfds, 250);
      if (pr < 0) {
        if (errno == EINTR) continue;
        break;
      }
      if (pr == 0) continue;
      if (nfds == 2 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
        break;
      }
      if (pfds[0].revents & POLLNVAL) break;
      if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
        const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
        if (n < 0) {
          if (errno == EINTR || errno == EAGAIN) continue;
          break;
        }
        if (n == 0) break;  // Clean EOF.
        const QByteArray chunk(buf, static_cast<int>(n));
        std::lock_guard<std::mutex> lock(bridge->mtx);
        if (!bridge->host) break;
        McpServerHost* target = bridge->host;
        QMetaObject::invokeMethod(
            target,
            [bridge, chunk]() {
              McpServerHost* h = nullptr;
              {
                std::lock_guard<std::mutex> lk(bridge->mtx);
                h = bridge->host;
              }
              if (h) h->feedStdioBytes(chunk);
            },
            Qt::QueuedConnection);
      }
#else
      if (!std::fgets(buf, static_cast<int>(sizeof(buf)), stdin)) break;
      const QByteArray chunk(buf, static_cast<int>(std::strlen(buf)));
      std::lock_guard<std::mutex> lock(bridge->mtx);
      if (!bridge->host) break;
      McpServerHost* target = bridge->host;
      QMetaObject::invokeMethod(
          target,
          [bridge, chunk]() {
            McpServerHost* h = nullptr;
            {
              std::lock_guard<std::mutex> lk(bridge->mtx);
              h = bridge->host;
            }
            if (h) h->feedStdioBytes(chunk);
          },
          Qt::QueuedConnection);
#endif
    }

    std::lock_guard<std::mutex> lock(bridge->mtx);
    if (bridge->host) {
      McpServerHost* target = bridge->host;
      QMetaObject::invokeMethod(
          target,
          [bridge]() {
            McpServerHost* h = nullptr;
            {
              std::lock_guard<std::mutex> lk(bridge->mtx);
              h = bridge->host;
            }
            if (h) h->finishStdioLoopIfIdle();
          },
          Qt::QueuedConnection);
    }
  });

  loop.exec();
  bridge->stopRequested.store(true, std::memory_order_release);
  {
    std::lock_guard<std::mutex> lock(bridge->mtx);
    bridge->host = nullptr;
  }
#ifdef Q_OS_UNIX
  if (m_stdioWakeupWriteFd >= 0) {
    const char b = 'q';
    [[maybe_unused]] const ssize_t n = ::write(m_stdioWakeupWriteFd, &b, 1);
  }
#endif
  if (reader.joinable()) reader.join();
#ifdef Q_OS_UNIX
  if (wakePipe[0] >= 0) ::close(wakePipe[0]);
  if (wakePipe[1] >= 0) ::close(wakePipe[1]);
  m_stdioWakeupWriteFd = -1;
#endif
  m_activeStdioLoop = nullptr;
  return 0;
}

void McpServerHost::handleNewTcpConnection() {
  while (m_tcpServer && m_tcpServer->hasPendingConnections()) {
    QTcpSocket* socket = m_tcpServer->nextPendingConnection();
    if (!socket) continue;
    if (!isLoopbackPeer(socket)) {
      socket->abort();
      socket->deleteLater();
      continue;
    }

    m_httpBuffers.insert(socket, QByteArray());
    connect(socket, &QTcpSocket::readyRead, this,
            [this, socket]() { handleSocketReadyRead(socket); });
    connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
      m_httpBuffers.remove(socket);
      for (auto it = m_sseClients.begin(); it != m_sseClients.end();) {
        if (it.value().data() == socket || it.value().isNull()) {
          it = m_sseClients.erase(it);
        } else {
          ++it;
        }
      }
      socket->deleteLater();
    });
  }
}

void McpServerHost::handleSocketReadyRead(QTcpSocket* socket) {
  if (!socket || !m_httpBuffers.contains(socket)) return;
  QByteArray& buf = m_httpBuffers[socket];
  buf.append(socket->readAll());

  const int headerEnd = buf.indexOf("\r\n\r\n");
  if (headerEnd < 0) {
    if (buf.size() > kMaxHttpHeaderBytes) {
      m_httpBuffers.remove(socket);
      sendHttpResponse(socket, 431, "Request Header Fields Too Large", "application/json",
                       R"({"error":"HTTP header exceeds 16 KiB limit"})");
    }
    return;
  }
  if (headerEnd > kMaxHttpHeaderBytes) {
    m_httpBuffers.remove(socket);
    sendHttpResponse(socket, 431, "Request Header Fields Too Large", "application/json",
                     R"({"error":"HTTP header exceeds 16 KiB limit"})");
    return;
  }
  if (buf.size() > kMaxHttpBodyBytes + kMaxHttpHeaderBytes) {
    m_httpBuffers.remove(socket);
    sendHttpResponse(socket, 413, "Payload Too Large", "application/json",
                     R"({"error":"Request body exceeds 1 MiB limit"})");
    return;
  }

  const QByteArray headerPart = buf.left(headerEnd);
  const QList<QByteArray> lines = headerPart.split('\n');
  if (lines.isEmpty()) {
    m_httpBuffers.remove(socket);
    sendHttpResponse(socket, 400, "Bad Request", "application/json", R"({"error":"Malformed HTTP"})");
    return;
  }

  const QList<QByteArray> reqLine = lines.first().trimmed().split(' ');
  if (reqLine.size() < 2) {
    m_httpBuffers.remove(socket);
    sendHttpResponse(socket, 400, "Bad Request", "application/json", R"({"error":"Malformed request line"})");
    return;
  }
  const QByteArray method = reqLine.at(0).toUpper();
  const QByteArray rawTarget = reqLine.at(1);

  int contentLength = 0;
  bool seenContentLength = false;
  QByteArray hostHeader;
  QByteArray originHeader;
  QByteArray contentTypeHeader;
  for (int i = 1; i < lines.size(); ++i) {
    const QByteArray ln = lines.at(i).trimmed();
    if (ln.isEmpty()) continue;
    const int colon = ln.indexOf(':');
    if (colon <= 0) continue;
    const QByteArray hdrName = ln.left(colon).trimmed().toLower();
    const QByteArray hdrVal = ln.mid(colon + 1).trimmed();
    if (hdrName == "content-length") {
      bool ok = false;
      const int parsedLen = hdrVal.toInt(&ok);
      if (!ok || parsedLen < 0 || parsedLen > kMaxHttpBodyBytes) {
        m_httpBuffers.remove(socket);
        sendHttpResponse(socket, 413, "Payload Too Large", "application/json",
                         R"({"error":"Invalid or oversized Content-Length"})");
        return;
      }
      if (seenContentLength && parsedLen != contentLength) {
        m_httpBuffers.remove(socket);
        sendHttpResponse(socket, 400, "Bad Request", "application/json",
                         R"({"error":"Conflicting duplicate Content-Length headers"})");
        return;
      }
      seenContentLength = true;
      contentLength = parsedLen;
    } else if (hdrName == "transfer-encoding") {
      m_httpBuffers.remove(socket);
      sendHttpResponse(socket, 501, "Not Implemented", "application/json",
                       R"({"error":"Transfer-Encoding is not supported; use Content-Length"})");
      return;
    } else if (hdrName == "host") {
      hostHeader = hdrVal;
    } else if (hdrName == "origin") {
      originHeader = hdrVal;
    } else if (hdrName == "content-type") {
      contentTypeHeader = hdrVal.toLower();
    }
  }

  if (!isLoopbackHostHeader(hostHeader) || !isAllowedOriginHeader(originHeader)) {
    m_httpBuffers.remove(socket);
    sendHttpResponse(socket, 403, "Forbidden", "application/json",
                     R"({"error":"Non-loopback Host or Origin rejected"})");
    return;
  }

  const int totalExpected = headerEnd + 4 + contentLength;
  if (buf.size() < totalExpected) return;  // Wait for full POST body.

  const QByteArray body = buf.mid(headerEnd + 4, contentLength);
  // Remove from active HTTP buffer map BEFORE dispatch to prevent re-entrant readyRead during nested QEventLoop.
  m_httpBuffers.remove(socket);
  processHttpRequest(socket, method, rawTarget, contentTypeHeader, body);
}

void McpServerHost::processHttpRequest(QTcpSocket* socket,
                                       const QByteArray& method,
                                       const QByteArray& rawTarget,
                                       const QByteArray& contentType,
                                       const QByteArray& body) {
  const QPointer<McpServerHost> selfGuard(this);
  const QPointer<QTcpSocket> sockGuard(socket);
  if (!sockGuard) return;

  const QUrl url = QUrl::fromEncoded(rawTarget);
  const QString path = url.path();
  const QUrlQuery query(url);

  if (method == "GET" && path == QLatin1String("/sse")) {
    const QString sessionId = QStringLiteral("mcp-%1").arg(m_nextSessionSeq++);
    m_sseClients.insert(sessionId, sockGuard);

    QByteArray resp;
    resp.append("HTTP/1.1 200 OK\r\n");
    resp.append("Content-Type: text/event-stream\r\n");
    resp.append("Cache-Control: no-cache\r\n");
    resp.append("Connection: keep-alive\r\n");
    resp.append("X-Content-Type-Options: nosniff\r\n\r\n");
    resp.append("event: endpoint\n");
    resp.append("data: /message?sessionId=");
    resp.append(sessionId.toUtf8());
    resp.append("\n\n");
    sockGuard->write(resp);
    sockGuard->flush();
    return;
  }

  if (method == "GET" && path == QLatin1String("/discover")) {
    const QByteArray json =
        QJsonDocument(m_registry.buildDiscoveryPayload()).toJson(QJsonDocument::Compact);
    sendHttpResponse(sockGuard.data(), 200, "OK", "application/json", json);
    return;
  }

  if (method == "GET" && path == QLatin1String("/health")) {
    const QJsonObject health = {
        {QStringLiteral("status"), QStringLiteral("ok")},
        {QStringLiteral("bind"), QStringLiteral("127.0.0.1")},
        {QStringLiteral("port"), static_cast<int>(ssePort())},
        {QStringLiteral("accessMode"), m_registry.accessModeString()},
        {QStringLiteral("sseClients"), activeSseClientCount()},
    };
    sendHttpResponse(sockGuard.data(), 200, "OK", "application/json",
                     QJsonDocument(health).toJson(QJsonDocument::Compact));
    return;
  }

  if (method == "POST" && (path == QLatin1String("/message") || path == QLatin1String("/mcp"))) {
    if (!contentType.startsWith("application/json")) {
      sendHttpResponse(sockGuard.data(), 415, "Unsupported Media Type", "application/json",
                       R"({"error":"Content-Type must be application/json"})");
      return;
    }
    const QString sessionId = query.queryItemValue(QStringLiteral("sessionId"));
    QByteArray responsePayload;
    dispatchJsonPayload(body, [&](const QByteArray& out) { responsePayload = out; });
    if (!selfGuard) return;

    if (!sessionId.isEmpty() && !responsePayload.isEmpty()) {
      pushSseMessage(sessionId, responsePayload);
    }
    if (!sockGuard || sockGuard->state() != QAbstractSocket::ConnectedState) return;
    if (responsePayload.isEmpty()) {
      sendHttpResponse(sockGuard.data(), 202, "Accepted", "application/json", QByteArrayLiteral("{}"));
    } else {
      sendHttpResponse(sockGuard.data(), 200, "OK", "application/json", responsePayload);
    }
    return;
  }

  sendHttpResponse(sockGuard.data(), 404, "Not Found", "application/json",
                   R"({"error":"Unknown MCP endpoint"})");
}

void McpServerHost::sendHttpResponse(QTcpSocket* socket,
                                     int statusCode,
                                     const QByteArray& statusText,
                                     const QByteArray& contentType,
                                     const QByteArray& body,
                                     bool closeAfter) {
  if (!socket || socket->state() != QAbstractSocket::ConnectedState) return;
  QByteArray resp;
  resp.append("HTTP/1.1 ");
  resp.append(QByteArray::number(statusCode));
  resp.append(' ');
  resp.append(statusText);
  resp.append("\r\nContent-Type: ");
  resp.append(contentType);
  resp.append("\r\nContent-Length: ");
  resp.append(QByteArray::number(body.size()));
  resp.append("\r\nCache-Control: no-store");
  resp.append(closeAfter ? "\r\nConnection: close\r\n\r\n" : "\r\nConnection: keep-alive\r\n\r\n");
  resp.append(body);
  socket->write(resp);
  socket->flush();
  if (closeAfter) {
    socket->disconnectFromHost();
  }
}

void McpServerHost::pushSseMessage(const QString& sessionId, const QByteArray& compactJson) {
  auto it = m_sseClients.find(sessionId);
  if (it == m_sseClients.end() || it.value().isNull()) return;
  QTcpSocket* sseSock = it.value().data();
  if (sseSock->state() != QAbstractSocket::ConnectedState) return;
  QByteArray ev;
  ev.append("event: message\ndata: ");
  ev.append(compactJson);
  ev.append("\n\n");
  sseSock->write(ev);
  sseSock->flush();
}

}  // namespace gridlock::core::mcp
