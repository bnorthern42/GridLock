/**
 * @file McpServerHost.cpp
 * @brief Model Context Protocol (MCP) JSON-RPC 2.0 host over `stdio` and localhost `127.0.0.1` SSE.
 */

#include "McpServerHost.hpp"

#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMetaObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>

#include <cstdio>
#include <thread>
#include <utility>
#ifdef Q_OS_UNIX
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

}  // namespace

McpServerHost::McpServerHost(QObject* parent) : QObject(parent) {
  m_stdioWriter = [](const QByteArray& frame) {
    std::fwrite(frame.constData(), 1, static_cast<size_t>(frame.size()), stdout);
    std::fflush(stdout);
  };
}

McpServerHost::~McpServerHost() {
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
  if (m_stdioBuffer.size() + bytes.size() > kMaxStdioBufferBytes) {
    m_stdioBuffer.clear();
    const QJsonObject err = McpToolRegistry::makeErrorResponse(
        QJsonValue(QJsonValue::Null), ErrorCode::kInvalidRequest,
        QStringLiteral("Stdio frame exceeded maximum buffer size."));
    emitStdioFrame(QJsonDocument(err).toJson(QJsonDocument::Compact));
    return;
  }
  m_stdioBuffer.append(bytes);

  while (!m_stdioBuffer.isEmpty()) {
    // Strip leading whitespace/newlines between messages.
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
      if (headerEnd < 0) break;  // Incomplete headers.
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
      if (m_stdioBuffer.size() < totalLen) break;  // Wait for full body.
      const QByteArray payload = m_stdioBuffer.mid(headerEnd + 4, contentLen);
      m_stdioBuffer.remove(0, totalLen);
      m_useContentLengthReply = true;
      dispatchJsonPayload(payload, [this](const QByteArray& out) { emitStdioFrame(out); });
      continue;
    }

    // Standard MCP stdio newline-delimited JSON-RPC framing.
    const int nl = m_stdioBuffer.indexOf('\n');
    if (nl < 0) break;
    const QByteArray line = m_stdioBuffer.left(nl).trimmed();
    m_stdioBuffer.remove(0, nl + 1);
    if (line.isEmpty()) continue;
    m_useContentLengthReply = false;
    dispatchJsonPayload(line, [this](const QByteArray& out) { emitStdioFrame(out); });
  }
}

int McpServerHost::runStdioLoop() {
  QEventLoop loop;
  QPointer<McpServerHost> guard(this);

  std::thread reader([guard, &loop]() {
    char buf[4096];
    while (true) {
#ifdef Q_OS_UNIX
      const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
      if (n <= 0) break;
      const QByteArray chunk(buf, static_cast<int>(n));
#else
      const size_t n = std::fread(buf, 1, sizeof(buf), stdin);
      if (n == 0) break;
      const QByteArray chunk(buf, static_cast<int>(n));
#endif
      if (!guard) break;
      QMetaObject::invokeMethod(
          guard.data(),
          [guard, chunk]() {
            if (guard) guard->feedStdioBytes(chunk);
          },
          Qt::QueuedConnection);
    }
    if (guard) {
      QMetaObject::invokeMethod(
          guard.data(),
          [guard, &loop]() {
            if (guard) {
              // Flush any trailing line without newline before closing.
              if (!guard->m_stdioBuffer.trimmed().isEmpty()) {
                guard->feedStdioBytes("\n");
              }
              emit guard->stdioClosed();
            }
            loop.quit();
          },
          Qt::QueuedConnection);
    } else {
      QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
    }
  });

  loop.exec();
  if (reader.joinable()) reader.join();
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
  if (buf.size() > kMaxHttpBodyBytes + 16384) {
    sendHttpResponse(socket, 413, "Payload Too Large", "application/json",
                     R"({"error":"Request body exceeds 1 MiB limit"})");
    m_httpBuffers.remove(socket);
    return;
  }

  const int headerEnd = buf.indexOf("\r\n\r\n");
  if (headerEnd < 0) return;

  const QByteArray headerPart = buf.left(headerEnd);
  const QList<QByteArray> lines = headerPart.split('\n');
  if (lines.isEmpty()) {
    sendHttpResponse(socket, 400, "Bad Request", "application/json", R"({"error":"Malformed HTTP"})");
    m_httpBuffers.remove(socket);
    return;
  }

  const QList<QByteArray> reqLine = lines.first().trimmed().split(' ');
  if (reqLine.size() < 2) {
    sendHttpResponse(socket, 400, "Bad Request", "application/json", R"({"error":"Malformed request line"})");
    m_httpBuffers.remove(socket);
    return;
  }
  const QByteArray method = reqLine.at(0).toUpper();
  const QByteArray rawTarget = reqLine.at(1);

  int contentLength = 0;
  for (int i = 1; i < lines.size(); ++i) {
    const QByteArray ln = lines.at(i).trimmed();
    if (ln.toLower().startsWith("content-length:")) {
      bool ok = false;
      contentLength = ln.mid(15).trimmed().toInt(&ok);
      if (!ok || contentLength < 0 || contentLength > kMaxHttpBodyBytes) {
        sendHttpResponse(socket, 413, "Payload Too Large", "application/json",
                         R"({"error":"Invalid or oversized Content-Length"})");
        m_httpBuffers.remove(socket);
        return;
      }
    }
  }

  const int totalExpected = headerEnd + 4 + contentLength;
  if (buf.size() < totalExpected) return;  // Wait for full POST body.

  const QByteArray body = buf.mid(headerEnd + 4, contentLength);
  buf.remove(0, totalExpected);
  processHttpRequest(socket, method, rawTarget, body);
}

void McpServerHost::processHttpRequest(QTcpSocket* socket,
                                       const QByteArray& method,
                                       const QByteArray& rawTarget,
                                       const QByteArray& body) {
  const QUrl url = QUrl::fromEncoded(rawTarget);
  const QString path = url.path();
  const QUrlQuery query(url);

  if (method == "GET" && path == QLatin1String("/sse")) {
    const QString sessionId = QStringLiteral("mcp-%1").arg(m_nextSessionSeq++);
    m_sseClients.insert(sessionId, socket);
    m_httpBuffers.remove(socket);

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
    socket->write(resp);
    socket->flush();
    return;
  }

  if (method == "GET" && path == QLatin1String("/discover")) {
    const QByteArray json =
        QJsonDocument(m_registry.buildDiscoveryPayload()).toJson(QJsonDocument::Compact);
    sendHttpResponse(socket, 200, "OK", "application/json", json);
    return;
  }

  if (method == "GET" && path == QLatin1String("/health")) {
    const QJsonObject health{
        {QStringLiteral("status"), QStringLiteral("ok")},
        {QStringLiteral("bind"), QStringLiteral("127.0.0.1")},
        {QStringLiteral("port"), static_cast<int>(ssePort())},
        {QStringLiteral("accessMode"), m_registry.accessModeString()},
        {QStringLiteral("sseClients"), activeSseClientCount()},
    };
    sendHttpResponse(socket, 200, "OK", "application/json",
                     QJsonDocument(health).toJson(QJsonDocument::Compact));
    return;
  }

  if (method == "POST" && (path == QLatin1String("/message") || path == QLatin1String("/mcp"))) {
    const QString sessionId = query.queryItemValue(QStringLiteral("sessionId"));
    QByteArray responsePayload;
    dispatchJsonPayload(body, [&](const QByteArray& out) { responsePayload = out; });

    if (!sessionId.isEmpty() && !responsePayload.isEmpty()) {
      pushSseMessage(sessionId, responsePayload);
    }
    if (responsePayload.isEmpty()) {
      sendHttpResponse(socket, 202, "Accepted", "application/json", QByteArrayLiteral("{}"));
    } else {
      sendHttpResponse(socket, 200, "OK", "application/json", responsePayload);
    }
    return;
  }

  sendHttpResponse(socket, 404, "Not Found", "application/json",
                   R"({"error":"Unknown MCP endpoint"})");
}

void McpServerHost::sendHttpResponse(QTcpSocket* socket,
                                     int statusCode,
                                     const QByteArray& statusText,
                                     const QByteArray& contentType,
                                     const QByteArray& body,
                                     bool closeAfter) {
  if (!socket) return;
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
