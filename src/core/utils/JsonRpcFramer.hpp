/// @file JsonRpcFramer.hpp
/// @brief Shared bounded `Content-Length` JSON-RPC stream framer for LSP and DAP transports.

#pragma once

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core {

/// @brief Incremental `Content-Length` wire framer shared by `ClangdLspClient` and `DapCoordinator`.
/// @par Bounds & Recovery
/// Enforces strict upper bounds on individual frame payloads (`16 MiB` default) and rolling receive
/// buffers (`32 MiB` default), advances past `Content-Length: 0` headers without stalling, and resets
/// cleanly on malformed or oversized headers.
class JsonRpcFramer {
 public:
  /// @brief Default 16 MiB maximum single JSON-RPC payload size.
  static constexpr qsizetype kDefaultMaxFrameBytes = 16 * 1024 * 1024;
  /// @brief Default 32 MiB maximum rolling receive buffer size.
  static constexpr qsizetype kDefaultMaxBufferBytes = 32 * 1024 * 1024;
  /// @brief Maximum 16 KiB header block size before `\r\n\r\n`.
  static constexpr qsizetype kMaxHeaderBlockBytes = 16 * 1024;

  /// @brief Complete JSON payload slices extracted from an incoming chunk alongside any stream framing errors.
  struct FeedResult {
    /// @brief Ordered complete JSON-RPC message bodies ready for parsing.
    QVector<QByteArray> payloads;
    /// @brief Non-fatal framing diagnostics recorded when corrupted headers were skipped or the rolling buffer was reset.
    QStringList errors;
  };

  /// @brief Constructs a framer with optional `maxFrameBytes` and `maxBufferBytes` limits (non-positive values fall back to the defaults).
  /// @param maxFrameBytes Maximum single frame payload in bytes.
  /// @param maxBufferBytes Maximum rolling receive buffer capacity in bytes.
  explicit JsonRpcFramer(qsizetype maxFrameBytes = kDefaultMaxFrameBytes,
                         qsizetype maxBufferBytes = kDefaultMaxBufferBytes)
      : m_maxFrameBytes(maxFrameBytes > 0 ? maxFrameBytes : kDefaultMaxFrameBytes),
        m_maxBufferBytes(maxBufferBytes > 0 ? maxBufferBytes : kDefaultMaxBufferBytes) {}

  /// @brief Encodes `payload` into a compact `Content-Length: <N>\r\n\r\n<json>` wire frame.
  /// @param payload JSON object to serialize and frame.
  /// @returns Wire-formatted `Content-Length` frame bytes.
  static QByteArray encode(const QJsonObject& payload) {
    const QByteArray jsonBytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    QByteArray frame;
    frame.reserve(32 + jsonBytes.size());
    frame.append("Content-Length: ");
    frame.append(QByteArray::number(jsonBytes.size()));
    frame.append("\r\n\r\n");
    frame.append(jsonBytes);
    return frame;
  }

  /// @brief Updates frame and rolling-buffer byte caps (`<= 0` leaves the current cap unchanged).
  /// @param maxFrameBytes New single-frame limit in bytes.
  /// @param maxBufferBytes New rolling-buffer limit in bytes.
  void setLimits(qsizetype maxFrameBytes, qsizetype maxBufferBytes) {
    if (maxFrameBytes > 0) m_maxFrameBytes = maxFrameBytes;
    if (maxBufferBytes > 0) m_maxBufferBytes = maxBufferBytes;
  }

  /// @brief Returns the maximum permitted single payload length in bytes.
  qsizetype maxFrameBytes() const { return m_maxFrameBytes; }
  /// @brief Returns the maximum permitted rolling receive buffer size in bytes.
  qsizetype maxBufferBytes() const { return m_maxBufferBytes; }
  /// @brief Returns the number of unread bytes currently buffered.
  qsizetype bufferedBytes() const { return m_buffer.size(); }

  /// @brief Discards any buffered partial bytes and resets stream framing state.
  void clear() { m_buffer.clear(); }

  /// @brief Appends raw incoming `chunk` bytes and extracts every complete valid frame in FIFO order.
  /// @par Framing Guarantees
  /// Advances cleanly past `Content-Length: 0` headers, rejects negative, non-numeric, or oversized
  /// `Content-Length` headers, and caps both rolling buffer growth (`m_maxBufferBytes`) and
  /// unterminated headers (`kMaxHeaderBlockBytes`).
  /// @param chunk Newly received raw transport bytes.
  /// @returns Extracted payloads and any framing diagnostics.
  FeedResult feed(const QByteArray& chunk) {
    FeedResult result;
    if (chunk.isEmpty()) return result;

    if (chunk.size() > m_maxBufferBytes || m_buffer.size() > m_maxBufferBytes - chunk.size()) {
      result.errors.append(
          QStringLiteral("JSON-RPC receive buffer exceeded %1-byte limit; resetting stream")
              .arg(m_maxBufferBytes));
      m_buffer.clear();
      return result;
    }

    m_buffer.append(chunk);

    while (true) {
      const qsizetype headerEnd = m_buffer.indexOf("\r\n\r\n");
      if (headerEnd < 0) {
        if (m_buffer.size() > kMaxHeaderBlockBytes) {
          result.errors.append(
              QStringLiteral("JSON-RPC header block exceeded %1-byte limit without terminator; resetting stream")
                  .arg(kMaxHeaderBlockBytes));
          m_buffer.clear();
        }
        break;
      }
      if (headerEnd > kMaxHeaderBlockBytes) {
        result.errors.append(
            QStringLiteral("JSON-RPC header block (%1 bytes) exceeded %2-byte limit; resetting stream")
                .arg(headerEnd)
                .arg(kMaxHeaderBlockBytes));
        m_buffer.clear();
        break;
      }

      const QByteArray headerBlock = m_buffer.left(headerEnd);
      bool hasContentLength = false;
      bool parseOk = false;
      qint64 contentLength = -1;

      for (const QByteArray& rawLine : headerBlock.split('\n')) {
        const QByteArray trimmed = rawLine.trimmed();
        if (trimmed.toLower().startsWith("content-length:")) {
          hasContentLength = true;
          contentLength = trimmed.mid(15).trimmed().toLongLong(&parseOk);
          break;
        }
      }

      if (!hasContentLength || !parseOk || contentLength < 0) {
        result.errors.append(QStringLiteral("Invalid or missing Content-Length header; discarding header block"));
        m_buffer.remove(0, headerEnd + 4);
        const qsizetype nextHdr = m_buffer.toLower().indexOf("content-length:");
        if (nextHdr > 0) {
          m_buffer.remove(0, nextHdr);
        } else if (nextHdr < 0) {
          m_buffer.clear();
        }
        continue;
      }

      if (contentLength > static_cast<qint64>(m_maxFrameBytes)) {
        result.errors.append(
            QStringLiteral("JSON-RPC Content-Length %1 exceeds %2-byte frame limit; resetting stream")
                .arg(contentLength)
                .arg(m_maxFrameBytes));
        m_buffer.clear();
        break;
      }

      // Advance cleanly past empty frames so `Content-Length: 0` can never deadlock the parser.
      if (contentLength == 0) {
        m_buffer.remove(0, headerEnd + 4);
        continue;
      }

      const qsizetype bodyLen = static_cast<qsizetype>(contentLength);
      const qsizetype totalFrameBytes = headerEnd + 4 + bodyLen;
      if (m_buffer.size() < totalFrameBytes) {
        break;
      }

      result.payloads.append(m_buffer.mid(headerEnd + 4, bodyLen));
      m_buffer.remove(0, totalFrameBytes);
    }

    return result;
  }

 private:
  QByteArray m_buffer;
  qsizetype m_maxFrameBytes = kDefaultMaxFrameBytes;
  qsizetype m_maxBufferBytes = kDefaultMaxBufferBytes;
};

}  // namespace gridlock::core
