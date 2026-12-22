/// @file BatchLuaInspection.cpp
/// @brief Stop-time debugger inspection queries (eval, locals, backtrace, registers, memory) and report export for `BatchLuaSession`.

#include "BatchLuaSession.hpp"

#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonObject>
#include <QSaveFile>
#include <QTimer>

namespace gridlock::cli {

namespace {

QString escapeHtml(const QString& in) {
  QString out;
  out.reserve(in.size() + 16);
  for (const QChar c : in) {
    switch (c.unicode()) {
      case '&': out.append(QStringLiteral("&amp;")); break;
      case '<': out.append(QStringLiteral("&lt;")); break;
      case '>': out.append(QStringLiteral("&gt;")); break;
      case '"': out.append(QStringLiteral("&quot;")); break;
      case '\'': out.append(QStringLiteral("&#39;")); break;
      default: out.append(c); break;
    }
  }
  return out;
}

}  // namespace

bool BatchLuaSession::evalExpression(int rank, const QString& expr, QString* outValue, QString* outError) {
  if (!m_coordinator || !m_sessionStarted) {
    if (outError) *outError = QStringLiteral("No active debug session.");
    return false;
  }
  int token = -1;
  const int rc = m_coordinator->requestPluginExpressionEval(rank, expr, &token);
  if (rc < 0 || token < 0) {
    if (outError) *outError = QStringLiteral("Expression evaluation request rejected for rank %1.").arg(rank);
    return false;
  }

  QEventLoop loop;
  bool gotReply = false;
  bool evalOk = false;
  QString reply;

  auto conn = QObject::connect(
      m_coordinator.get(), &gridlock::GdbRankCoordinator::pluginExpressionReady, &loop,
      [&](int r, int tok, bool ok, const QString& resOrErr) {
        if (r == rank && tok == token) {
          gotReply = true;
          evalOk = ok;
          reply = resOrErr;
          loop.quit();
        }
      });

  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2500);
  loop.exec();
  QObject::disconnect(conn);

  if (!gotReply) {
    m_coordinator->cancelPluginEvalRequest(token);
    if (outError) *outError = QStringLiteral("Timed out evaluating expression '%1'.").arg(expr);
    return false;
  }
  if (!evalOk) {
    if (outError) *outError = reply.isEmpty() ? QStringLiteral("Evaluation failed.") : reply;
    return false;
  }
  if (outValue) *outValue = reply;
  return true;
}

QJsonArray BatchLuaSession::queryLocals(int rank) {
  if (!m_coordinator || !m_sessionStarted) return {};
  QEventLoop loop;
  bool gotReply = false;
  QJsonArray result;

  auto conn = QObject::connect(
      m_coordinator.get(), &gridlock::GdbRankCoordinator::localsUpdated, &loop,
      [&](int r, const QJsonArray& arr) {
        if (r == rank) {
          gotReply = true;
          result = arr;
          loop.quit();
        }
      });

  m_coordinator->requestFrameLocals(rank);
  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2000);
  loop.exec();
  QObject::disconnect(conn);

  return gotReply ? result : m_latestLocals.value(rank);
}

QVector<StackFrameEntry> BatchLuaSession::queryBacktrace(int rank, int maxDepth) {
  if (!m_coordinator || !m_sessionStarted) return {};
  QEventLoop loop;
  bool gotReply = false;
  QVector<StackFrameEntry> frames;

  auto conn = QObject::connect(
      m_coordinator.get(), &IBackendCoordinator::stackTraceUpdated, &loop,
      [&](int r, const QVector<StackFrameEntry>& fr) {
        if (r == rank) {
          gotReply = true;
          frames = fr;
          loop.quit();
        }
      });

  m_coordinator->requestStackAndThreads(rank);
  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2000);
  loop.exec();
  QObject::disconnect(conn);

  QVector<StackFrameEntry> out = gotReply ? frames : m_latestStacks.value(rank);
  if (maxDepth > 0 && out.size() > maxDepth) {
    out.resize(maxDepth);
  }
  return out;
}

QJsonArray BatchLuaSession::queryRegisters(int rank) {
  if (!m_coordinator || !m_sessionStarted) return {};
  QEventLoop loop;
  bool gotReply = false;
  QJsonArray regs;

  auto conn = QObject::connect(
      m_coordinator.get(), &IBackendCoordinator::registersUpdated, &loop,
      [&](int r, const QJsonArray& arr) {
        if (r == rank) {
          gotReply = true;
          regs = arr;
          loop.quit();
        }
      });

  m_coordinator->sendCommand(rank, QStringLiteral("-data-list-register-values x"));
  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2000);
  loop.exec();
  QObject::disconnect(conn);

  if (gotReply && !regs.isEmpty()) return regs;
  if (const auto cached = m_latestRegisters.value(rank); !cached.isEmpty()) return cached;

  QJsonArray fallback;
  const RankState st = m_coordinator->getRankState(rank);
  for (auto it = st.registers.constBegin(); it != st.registers.constEnd(); ++it) {
    fallback.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("r%1").arg(it.key())},
                                {QStringLiteral("value"), it.value()}});
  }
  return fallback;
}

bool BatchLuaSession::readMemoryBytes(int rank,
                                      uint64_t address,
                                      int length,
                                      QByteArray* outBytes,
                                      QString* outError) {
  if (!m_coordinator || !m_sessionStarted) {
    if (outError) *outError = QStringLiteral("No active debug session.");
    return false;
  }
  if (length <= 0 || length > kMaxSafeMemoryReadBytes) {
    if (outError) {
      *outError = QStringLiteral("Invalid memory read length %1 (allowed 1..%2).")
                      .arg(length)
                      .arg(kMaxSafeMemoryReadBytes);
    }
    return false;
  }

  const int token = m_coordinator->allocatePluginMiToken();
  QEventLoop loop;
  bool gotReply = false;
  QByteArray data;
  QString errStr;

  auto conn = QObject::connect(
      m_coordinator.get(), &gridlock::GdbRankCoordinator::pluginMemoryChunkReady, &loop,
      [&](int r, int tok, const QByteArray& bytes, const QString& err) {
        if (r == rank && tok == token) {
          gotReply = true;
          data = bytes;
          errStr = err;
          loop.quit();
        }
      });

  m_coordinator->sendPluginMemoryRead(rank, token, address, static_cast<size_t>(length));
  QTimer timer(&loop);
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(2500);
  loop.exec();
  QObject::disconnect(conn);

  if (!gotReply) {
    m_coordinator->cancelPluginMemoryRequest(rank, token);
    if (outError) *outError = QStringLiteral("Timed out reading target memory.");
    return false;
  }
  if (!errStr.isEmpty()) {
    if (outError) *outError = errStr;
    return false;
  }
  if (outBytes) *outBytes = data;
  return true;
}

bool BatchLuaSession::exportReport(const QString& path, const QString& format, QString* errorOut) const {
  const QString fmt = format.trimmed().toLower();
  if (fmt == QLatin1String("html")) {
    const QFileInfo fi(path);
    if (!fi.absolutePath().isEmpty()) QDir().mkpath(fi.absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
      if (errorOut) *errorOut = f.errorString();
      return false;
    }
    QString html = QStringLiteral(
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>GridLock Batch Report</title></head>"
        "<body><h1>GridLock Batch Report</h1>"
        "<p><strong>Target:</strong> %1</p>"
        "<p><strong>Status:</strong> %2 (exit code %3, ranks: %4)</p>"
        "<h2>Findings (%5)</h2><ul>")
                       .arg(escapeHtml(m_report.targetPath),
                            escapeHtml(m_report.summaryStatus))
                       .arg(m_report.exitCode)
                       .arg(m_report.requestedRanks)
                       .arg(m_report.findings.size());
    for (const auto& finding : m_report.findings) {
      html.append(QStringLiteral("<li><strong>%1</strong>: %2</li>")
                      .arg(escapeHtml(finding.ruleId), escapeHtml(finding.message)));
    }
    html.append(QStringLiteral("</ul></body></html>\n"));
    f.write(html.toUtf8());
    if (!f.commit()) {
      if (errorOut) *errorOut = f.errorString();
      return false;
    }
    return true;
  }

  const auto parsed = BatchReportExporter::parseFormat(fmt.isEmpty() ? QStringLiteral("json") : fmt);
  if (!parsed.has_value()) {
    if (errorOut) *errorOut = QStringLiteral("Unsupported report format '%1' (expected json, sarif, junit, or html).").arg(format);
    return false;
  }
  return BatchReportExporter::writeToFileOrStdout(m_report, *parsed, path, errorOut);
}

}  // namespace gridlock::cli
