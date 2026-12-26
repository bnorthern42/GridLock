/**
 * @file DapCoordinator.cpp
 * @brief DAP adapter process lifecycle, `Content-Length` framing, and response/event dispatch.
 *
 * Manages the `lldb-dap` child process, incremental `Content-Length` JSON-RPC
 * stream parsing, session shutdown/teardown, and incoming `response`/`event`
 * state transitions.
 */

#include "DapCoordinator.hpp"

#include <csignal>

#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QJsonArray>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStringList>
#include <QtConcurrent/QtConcurrent>

#include "../memory/NativeMemoryReader.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/mpi/MpiLimits.hpp"
#include <algorithm>
#include <utility>

/**
 * @brief Constructs `DapCoordinator` and connects `QProcess` stdout, error, and lifecycle signals.
 */
DapCoordinator::DapCoordinator(QObject* parent)
    : IBackendCoordinator(parent), m_process(new QProcess(this)) {
  m_requestClock.start();
  m_requestTimeoutTimer = new QTimer(this);
  connect(m_requestTimeoutTimer, &QTimer::timeout, this, &DapCoordinator::sweepExpiredRequests);
  connect(this, &DapCoordinator::localsUpdated, this, &IBackendCoordinator::dapLocalsUpdated);
  connect(this, &DapCoordinator::scopesUpdated, this, &IBackendCoordinator::dapScopesUpdated);
  bindProcessSignals();
}

QJsonArray DapCoordinator::buildLaunchEnvArray(const QString& rawEnv) {
  const QHash<QString, QString> envMap = gridlock::core::LaunchConfigManager::parseEnvironmentLines(rawEnv);
  QStringList keys = envMap.keys();
  std::sort(keys.begin(), keys.end());
  QJsonArray envArray;
  for (const QString& key : keys) {
    if (key.isEmpty()) continue;
    envArray.append(QStringLiteral("%1=%2").arg(key, envMap.value(key)));
  }
  return envArray;
}

void DapCoordinator::bindProcessSignals() {
  if (!m_process) return;
  m_process->disconnect();
  connect(m_process, &QProcess::readyReadStandardOutput, this, &DapCoordinator::readyReadStandardOutput);
  connect(m_process, &QProcess::errorOccurred, this, &DapCoordinator::handleProcessError);
  connect(m_process, &QProcess::finished, this, &DapCoordinator::handleProcessFinished);
  connect(m_process, &QProcess::started, this, [this]() {
    if (m_shuttingDown) return;
    emit adapterStarted();
    m_state = SessionState::Running;
    emit stateChanged(m_state);
    initializeAdapter();
  });
}

/** @brief Disconnects `QProcess` signals and halts the adapter process on destruction without teardown signals. */
DapCoordinator::~DapCoordinator() {
  m_shuttingDown = true;
  QSignalBlocker blocker(this);
  stopSession(true);
}

QString DapCoordinator::resolveAdapterExecutable(const QString& explicitProgram, QString* outError) {
  QString candidate = explicitProgram.trimmed();
  if (candidate.isEmpty()) candidate = gridlock::core::ConfigManager::instance().globalDapAdapterPath().trimmed();
  QString resolved;
  if (!candidate.isEmpty()) {
    if (candidate.contains(QLatin1Char('/'))) {
      const QFileInfo fi(candidate);
      if (fi.exists() && fi.isFile() && fi.isExecutable()) resolved = fi.absoluteFilePath();
      else {
        if (outError) *outError = QStringLiteral("LLDB-DAP adapter executable '%1' does not exist or is not executable.").arg(candidate);
        return {};
      }
    } else {
      resolved = QStandardPaths::findExecutable(candidate);
      if (resolved.isEmpty()) {
        if (outError) *outError = QStringLiteral("LLDB-DAP adapter executable '%1' was not found in PATH or is not executable.").arg(candidate);
        return {};
      }
    }
  } else {
    resolved = QStandardPaths::findExecutable(QStringLiteral("lldb-dap"));
    if (resolved.isEmpty()) resolved = QStandardPaths::findExecutable(QStringLiteral("lldb-vscode"));
    if (resolved.isEmpty()) {
      if (outError) *outError = QStringLiteral("LLDB-DAP adapter executable ('lldb-dap' or 'lldb-vscode') was not found in PATH.");
      return {};
    }
  }
  const QFileInfo finalInfo(resolved);
  if (!finalInfo.exists() || !finalInfo.isFile() || !finalInfo.isExecutable()) {
    if (outError) *outError = QStringLiteral("LLDB-DAP adapter executable '%1' is not a runnable file.").arg(resolved);
    return {};
  }
  return finalInfo.absoluteFilePath();
}

/** @brief Spawns the DAP adapter executable if verified and no session is currently active. */
void DapCoordinator::startAdapter(const QString& program) {
  if (m_state != SessionState::Disconnected) return;
  QString err;
  const QString resolved = resolveAdapterExecutable(program, &err);
  if (resolved.isEmpty()) {
    m_processCount = 0; m_pendingAttachPid = 0; m_isAttachedSession = false;
    clearPendingRequests();
    invalidateActiveFrames(-1);
    m_state = SessionState::Disconnected;
    qWarning() << "[DAP]" << err;
    emit errorOccurred(err);
    emit sessionErrorOccurred(err);
    return;
  }
  m_shuttingDown = false;
  clearPendingRequests();
  invalidateActiveFrames(-1);
  bindProcessSignals();
  m_state = SessionState::Launching;
  emit stateChanged(m_state);
  const QString cwd = !workingDirectory().trimmed().isEmpty()
                          ? workingDirectory().trimmed()
                          : QString::fromStdString(gridlock::core::ConfigManager::instance().loadProjectSettings().workingDirectory).trimmed();
  if (!cwd.isEmpty() && QFileInfo(cwd).isDir()) m_process->setWorkingDirectory(cwd);
  m_process->start(resolved, QStringList());
}

/** @brief Gracefully terminates the adapter process with bounded 250ms steps, escalating to `SIGKILL`. */
void DapCoordinator::stopAdapter() {
  if (!m_process) return;
  m_process->disconnect();
  if (m_process->state() == QProcess::Starting) m_process->waitForStarted(250);
  if (m_process->state() != QProcess::NotRunning && !m_process->waitForFinished(250)) {
    m_process->terminate();
    if (!m_process->waitForFinished(250)) { m_process->kill(); m_process->waitForFinished(250); }
  }
}

/**
 * @brief Transmits the DAP `initialize` request advertising 1-based line and column indexing.
 */
void DapCoordinator::initializeAdapter() {
  QJsonObject args;
  args["clientID"] = "gridlock";
  args["clientName"] = "GridLock IDE";
  args["adapterID"] = "lldb";
  args["linesStartAt1"] = true;
  args["columnsStartAt1"] = true;
  sendRequest("initialize", args);
}

/**
 * @brief Assigns a monotonic sequence number and sends a DAP `request` envelope with timeout tracking.
 */
int DapCoordinator::sendRequest(const QString& command,
                                const QJsonObject& arguments,
                                std::function<void(const QString&)> onTimeout) {
  // Reject non-disconnect requests once session teardown has started.
  if ((m_state == SessionState::Terminating ||
       m_state == SessionState::Disconnected) &&
      command != "disconnect") {
    return -1;
  }
  const int seq = m_sequenceNumber++;
  QJsonObject request;
  request["type"] = "request";
  request["seq"] = seq;
  request["command"] = command;
  if (!arguments.isEmpty()) {
    request["arguments"] = arguments;
  }
  if (command != QLatin1String("disconnect") && m_requestTimeout > std::chrono::milliseconds::zero() &&
      (m_state == SessionState::Launching || m_state == SessionState::Queued ||
       m_state == SessionState::Running || m_state == SessionState::Paused)) {
    const qint64 nowMs = m_requestClock.isValid() ? m_requestClock.elapsed() : 0;
    const qint64 requestBudgetMs = static_cast<qint64>(m_requestTimeout / std::chrono::milliseconds(1));
    m_pendingRequests.insert(seq, PendingDapRequest{command, nowMs + requestBudgetMs, std::move(onTimeout)});
    if (m_requestTimeoutTimer && !m_requestTimeoutTimer->isActive()) {
      m_requestTimeoutTimer->start(std::clamp(m_requestTimeout / 2, std::chrono::milliseconds(10), std::chrono::milliseconds(1000)));
    }
  }
  sendRawMessage(request);
  return seq;
}

void DapCoordinator::setRequestTimeout(std::chrono::milliseconds timeout) {
  m_requestTimeout = timeout;
  if (!m_requestTimeoutTimer) return;
  if (m_requestTimeout <= std::chrono::milliseconds::zero()) { m_requestTimeoutTimer->stop(); return; }
  if (m_requestTimeoutTimer->isActive()) {
    m_requestTimeoutTimer->start(std::clamp(m_requestTimeout / 2, std::chrono::milliseconds(10), std::chrono::milliseconds(1000)));
  }
}

void DapCoordinator::clearPendingRequests() {
  if (m_requestTimeoutTimer) m_requestTimeoutTimer->stop();
  m_pendingRequests.clear();
  m_stackTraceRequests.clear(); m_scopesRequests.clear(); m_variablesRequests.clear();
  m_varChildRequests.clear(); m_registersRequests.clear(); m_registerGroupRequests.clear();
  m_registerBatches.clear(); m_memoryRequests.clear();
  m_evaluateRequests.clear(); m_sizeFallbackRequests.clear(); m_replRequests.clear(); m_dataBpInfoRequests.clear();
  m_setDataBpRequests.clear();
  m_setVariableRequests.clear(); m_heatmapRequests.clear();
}

int DapCoordinator::sweepExpiredRequests() {
  if (m_shuttingDown || m_pendingRequests.isEmpty()) {
    if (m_requestTimeoutTimer && m_pendingRequests.isEmpty()) m_requestTimeoutTimer->stop();
    return 0;
  }
  const QPointer<DapCoordinator> self(this);
  const qint64 nowMs = m_requestClock.isValid() ? m_requestClock.elapsed() : 0;
  QList<int> expiredSeqs;
  for (auto it = m_pendingRequests.constBegin(); it != m_pendingRequests.constEnd(); ++it) {
    if (nowMs >= it.value().deadlineMs) expiredSeqs.append(it.key());
  }
  int expiredCount = 0;
  for (int seq : expiredSeqs) {
    if (!self || m_shuttingDown) break;
    if (!m_pendingRequests.contains(seq)) continue;
    const PendingDapRequest req = m_pendingRequests.take(seq);
    ++expiredCount;
    const QString errMsg = QStringLiteral("DAP request '%1' (seq %2) timed out after %3 ms.")
                               .arg(req.command, QString::number(seq),
                                    QString::number(static_cast<qint64>(m_requestTimeout / std::chrono::milliseconds(1))));
    m_stackTraceRequests.remove(seq);
    m_scopesRequests.remove(seq);
    m_variablesRequests.remove(seq);
    m_registersRequests.remove(seq);
    if (m_registerGroupRequests.contains(seq)) handleRegistersVariablesResponse(seq, false, QJsonArray{});
    m_memoryRequests.remove(seq);
    m_dataBpInfoRequests.remove(seq);
    m_setDataBpRequests.remove(seq);
    m_setVariableRequests.remove(seq);
    m_heatmapRequests.remove(seq);
    if (m_varChildRequests.contains(seq)) {
      const auto cr = m_varChildRequests.take(seq);
      emit variableChildrenUpdated(cr.first, cr.second, {});
      if (!self || m_shuttingDown) break;
    }
    if (m_replRequests.contains(seq)) {
      emit debuggerConsoleOutput(m_replRequests.take(seq), errMsg, true);
      if (!self || m_shuttingDown) break;
    }
    if (m_sizeFallbackRequests.contains(seq)) {
      const auto pair = m_sizeFallbackRequests.take(seq);
      emit expressionEvaluated(pair.first, pair.second, QStringLiteral("Error: ") + errMsg);
      if (!self || m_shuttingDown) break;
    }
    if (m_evaluateRequests.contains(seq)) {
      const auto pair = m_evaluateRequests.take(seq);
      emit expressionEvaluated(pair.first, pair.second, QStringLiteral("Error: ") + errMsg);
      if (!self || m_shuttingDown) break;
    }
    qWarning() << "[DAP]" << errMsg;
    if (req.onTimeout) {
      req.onTimeout(errMsg);
      if (!self || m_shuttingDown) break;
    }
    emit requestTimedOut(seq, req.command, errMsg);
    if (!self || m_shuttingDown) break;
    emit errorOccurred(errMsg);
    if (!self || m_shuttingDown) break;
    if (req.command == QLatin1String("initialize") || req.command == QLatin1String("launch") ||
        req.command == QLatin1String("attach")) {
      emit sessionErrorOccurred(errMsg);
    }
  }
  if (self && m_pendingRequests.isEmpty() && m_requestTimeoutTimer) m_requestTimeoutTimer->stop();
  return expiredCount;
}

namespace {
Q_LOGGING_CATEGORY(lcGridlockDap, "gridlock.dap", QtWarningMsg)

void logDapTrace(const char* prefix, const QJsonObject& payload) {
  const QByteArray compact = QJsonDocument(payload).toJson(QJsonDocument::Compact);
  if (lcGridlockDap().isDebugEnabled()) {
    qCDebug(lcGridlockDap) << prefix << compact;
  } else {
    qInfo() << prefix << compact;
  }
}
}  // namespace

bool DapCoordinator::isTraceLoggingEnabled() {
  if (lcGridlockDap().isDebugEnabled()) return true;
  if (!qEnvironmentVariableIsSet("GRIDLOCK_DAP_TRACE")) return false;
  const QByteArray val = qgetenv("GRIDLOCK_DAP_TRACE").trimmed().toLower();
  return !val.isEmpty() && val != "0" && val != "false";
}

/**
 * @brief Serializes @p messageObj with a `Content-Length` HTTP header and writes to the adapter.
 */
void DapCoordinator::sendRawMessage(const QJsonObject& messageObj) {
  if (m_state == SessionState::Disconnected) {
    return;
  }

  if (isTraceLoggingEnabled()) {
    logDapTrace("[DAP Sniffer] TX:", messageObj);
  }

  writeToAdapter(gridlock::core::JsonRpcFramer::encode(messageObj));
}

/**
 * @brief Returns `true` when the child `QProcess` is in `QProcess::Running` state.
 */
bool DapCoordinator::isAdapterRunning() const {
  return m_process && m_process->state() == QProcess::Running &&
         m_process->isOpen() && m_process->isWritable();
}

/**
 * @brief Writes raw framed bytes to the child adapter's standard input if open and writable.
 */
void DapCoordinator::writeToAdapter(const QByteArray& data) {
  if (!m_process) return;
  if (m_process->state() == QProcess::Starting) {
    m_process->waitForStarted(1000);
  }
  if (m_process->state() != QProcess::Running || !m_process->isOpen() ||
      !m_process->isWritable()) {
    return;
  }
  m_process->write(data);
}

/** @brief Cancels any active SLURM allocation, sends DAP `disconnect`, and stops the adapter. */
void DapCoordinator::terminateSession() { stopSession(m_shuttingDown); }

bool DapCoordinator::cancelSlurmJobDetached(int jobId, const QString& scancelExecutable) {
  if (jobId <= 0) return false;
  const QString exe = scancelExecutable.trimmed().isEmpty() ? QStringLiteral("scancel") : scancelExecutable.trimmed();
  const bool started = QProcess::startDetached(exe, {QString::number(jobId)});
  if (!started) {
    qWarning() << "[DAP] Failed to start detached scancel for Slurm job" << jobId << "using" << exe;
  }
  return started;
}

void DapCoordinator::invalidateActiveFrames(int rankId) {
  if (rankId < 0) {
    m_activeFrameIds.clear();
    m_localsScopeRef.clear();
    m_rankFrames.clear();
  } else {
    m_activeFrameIds.remove(rankId);
    m_localsScopeRef.remove(rankId);
    m_rankFrames.remove(rankId);
  }
}

void DapCoordinator::transitionToRunningState(int rankId) {
  invalidateActiveFrames(rankId);
  if (m_state == SessionState::Paused) {
    m_state = SessionState::Running;
    emit stateChanged(m_state);
  }
}

int DapCoordinator::resolveRankIdForThread(int threadId) const {
  if (threadId <= 0) return 0;
  for (auto it = m_activeThreadIds.constBegin(); it != m_activeThreadIds.constEnd(); ++it) {
    if (it.value() == threadId && it.key() >= 0 && it.key() < gridlock::core::mpi::kMaxMpiRanks) {
      return it.key();
    }
  }
  if (m_processCount == 1) return 0;
  const int upper = (m_processCount > 1)
                        ? (std::min)(m_processCount, gridlock::core::mpi::kMaxMpiRanks)
                        : gridlock::core::mpi::kMaxMpiRanks;
  if (threadId >= 1 && threadId <= upper) {
    return threadId - 1;
  }
  return 0;
}

int DapCoordinator::resolveDapThreadIdForRank(int rankId) const {
  const int safeRank = (std::max)(0, rankId);
  const int stored = m_activeThreadIds.value(safeRank, 0);
  return (stored > 0) ? stored : (safeRank + 1);
}

std::pair<int, int> DapCoordinator::resolveTargetRankAndThread(int callerThreadId) const {
  if (callerThreadId <= 0) return {0, resolveDapThreadIdForRank(0)};
  for (auto it = m_activeThreadIds.constBegin(); it != m_activeThreadIds.constEnd(); ++it) {
    if (it.value() == callerThreadId && it.key() >= 0 && it.key() < gridlock::core::mpi::kMaxMpiRanks) {
      return {it.key(), callerThreadId};
    }
  }
  const int maxRanks = (std::max)(1, (std::min)(m_processCount > 0 ? m_processCount : 1,
                                                gridlock::core::mpi::kMaxMpiRanks));
  if (callerThreadId <= maxRanks) {
    const int rank = callerThreadId - 1;
    return {rank, resolveDapThreadIdForRank(rank)};
  }
  const int rank = resolveRankIdForThread(callerThreadId);
  return {rank, callerThreadId};
}

void DapCoordinator::resetSessionState() {
  m_slurmJobId = -1;
  m_processCount = 0;
  m_pendingAttachPid = 0;
  m_isAttachedSession = false;
  m_framer.clear();
  clearPendingRequests();
  m_rankToPid.clear();
  invalidateActiveFrames(-1);
  m_activeThreadIds.clear();
  m_pendingFrameSelect.clear();
  m_rankThreads.clear();
  m_reverseRecordingRanks.clear();
  m_activeDataBreakpoints.clear();
  m_dataBpIdToExpr.clear();
}

void DapCoordinator::stopSession(bool silentShutdown) {
  m_shuttingDown = true;
  const bool wasAttached = m_isAttachedSession;
  m_state = SessionState::Terminating;
  if (!silentShutdown) emit stateChanged(m_state);
  if (m_slurmJobId > 0) (void)cancelSlurmJobDetached(m_slurmJobId);
  const bool hadRunningAdapter = m_process && m_process->state() != QProcess::NotRunning;
  if (m_process) m_process->disconnect();
  if (isAdapterRunning()) sendRequest("disconnect", QJsonObject{{"terminateDebuggee", !wasAttached}});
  if (m_process) {
    if (m_process->state() == QProcess::Starting) m_process->waitForStarted(250);
    if (m_process->state() != QProcess::NotRunning && !m_process->waitForFinished(250)) {
      m_process->terminate();
      if (!m_process->waitForFinished(250)) { m_process->kill(); m_process->waitForFinished(250); }
    }
  }
  if (hadRunningAdapter && !wasAttached) {
    const pid_t selfPid = static_cast<pid_t>(QCoreApplication::applicationPid());
    for (auto it = m_rankToPid.constBegin(); it != m_rankToPid.constEnd(); ++it)
      if (it.value() > 0 && it.value() != selfPid && ::kill(it.value(), 0) == 0) ::kill(it.value(), SIGTERM);
  }
  resetSessionState();
  m_state = SessionState::Disconnected;
  if (!silentShutdown) {
    m_shuttingDown = false;
    bindProcessSignals();
    emit stackTraceUpdated(0, {});
    emit threadsUpdated(0, {});
    emit stateChanged(m_state);
  }
}

/** @brief Drains available stdout bytes from the adapter into `processRawData()`. */
void DapCoordinator::readyReadStandardOutput() {
  if (!m_shuttingDown && m_process) processRawData(m_process->readAllStandardOutput());
}

/** @brief Incrementally extracts `Content-Length` framed JSON payloads via the bounded framer in strict FIFO order. */
void DapCoordinator::processRawData(const QByteArray& data) {
  if (m_shuttingDown) return;
  const auto framed = m_framer.feed(data);
  for (const QString& err : framed.errors) {
    qWarning() << "[DAP]" << err;
    emit errorOccurred(err);
  }
  for (const QByteArray& payloadData : framed.payloads) {
    if (m_shuttingDown) break;
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(payloadData, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
      qWarning() << "Failed to parse DAP JSON payload:" << parseError.errorString();
      continue;
    }
    if (doc.isObject()) {
      handleMessage(doc.object());
    }
  }
}

/**
 * @brief Routes incoming DAP `response` and `event` objects to the corresponding state handlers.
 * @param message Deserialized DAP JSON envelope (`type`: `"response"` or `"event"`).
 */
void DapCoordinator::handleMessage(const QJsonObject& message) {
  // Log incoming DAP traffic only when opt-in GRIDLOCK_DAP_TRACE or gridlock.dap debug logging is enabled.
  if (isTraceLoggingEnabled()) {
    if (message["type"].toString() == "response" && message["command"].toString() == "evaluate") {
      logDapTrace("[DAP Sniffer] Evaluate Response:", message);
    } else {
      logDapTrace("[DAP Sniffer] RX:", message);
    }
  }

  const QString type = message["type"].toString();
  if (type == "response") {
    const int respSeq = message["request_seq"].toInt(-1);
    if (respSeq > 0) {
      m_pendingRequests.remove(respSeq);
      if (m_pendingRequests.isEmpty() && m_requestTimeoutTimer) m_requestTimeoutTimer->stop();
    }
    const QString command = message["command"].toString();
    const bool okResp = message["success"].toBool(true);
    if (!okResp) {
      QString errMsg = message["message"].toString().trimmed();
      if (errMsg.isEmpty()) {
        errMsg = message["body"].toObject()["error"].toObject()["format"].toString().trimmed();
      }
      if (errMsg.isEmpty()) errMsg = QStringLiteral("DAP %1 failed").arg(command);
      if (respSeq > 0) {
        if (m_stackTraceRequests.contains(respSeq)) {
          const int rankId = m_stackTraceRequests.take(respSeq);
          invalidateActiveFrames(rankId);
          emit stackTraceUpdated(rankId, {});
        }
        if (m_scopesRequests.contains(respSeq)) {
          emit scopesUpdated(m_scopesRequests.take(respSeq), QJsonArray{});
        }
        if (m_varChildRequests.contains(respSeq)) {
          const auto cr = m_varChildRequests.take(respSeq);
          emit variableChildrenUpdated(cr.first, cr.second, {});
        }
        if (m_variablesRequests.contains(respSeq)) {
          const auto pair = m_variablesRequests.take(respSeq);
          emit localsUpdated(pair.first, pair.second, QJsonArray{});
        }
        if (m_registersRequests.contains(respSeq) || m_registerGroupRequests.contains(respSeq)) {
          handleRegistersVariablesResponse(respSeq, false, QJsonArray{});
        }
        m_memoryRequests.remove(respSeq);
        m_heatmapRequests.remove(respSeq);
        m_dataBpInfoRequests.remove(respSeq);
        if (m_setVariableRequests.contains(respSeq)) {
          const auto sv = m_setVariableRequests.take(respSeq);
          sendDebuggerCommand(sv.rankId, QStringLiteral("expr %1 = %2").arg(sv.expression, sv.newValue));
          const int activeFrame = activeFrameId(sv.rankId);
          if (activeFrame >= 0) requestScopes(activeFrame, sv.rankId);
        }
        if (m_replRequests.contains(respSeq)) {
          emit debuggerConsoleOutput(m_replRequests.take(respSeq), errMsg, true);
        }
        if (m_sizeFallbackRequests.contains(respSeq)) {
          const auto pair = m_sizeFallbackRequests.take(respSeq);
          emit expressionEvaluated(pair.first, pair.second, QStringLiteral("Error: ") + errMsg);
        } else if (m_evaluateRequests.contains(respSeq)) {
          const auto pair = m_evaluateRequests.take(respSeq);
          if (!tryFallbackSizeEvaluate(pair.first, pair.second, errMsg)) {
            emit expressionEvaluated(pair.first, pair.second, QStringLiteral("Error: ") + errMsg);
          }
        }
      }
      emit errorOccurred(errMsg);
      if (command == QLatin1String("initialize") || command == QLatin1String("attach") || command == QLatin1String("launch")) {
        terminateSession();
        emit sessionErrorOccurred(errMsg);
      }
      emit messageReceived(message);
      return;
    }

    if (command == "initialize") {
      // Dispatch live PID `attach` when `attachToProcess(pid)` initiated this session.
      if (m_pendingAttachPid > 0) {
        const qint64 attachPid = m_pendingAttachPid;
        m_pendingAttachPid = 0;
        sendRequest("attach", QJsonObject{{"pid", attachPid}, {"stopOnEntry", true}});
        emit messageReceived(message);
        return;
      }
      // Upon `initialize` response, send `launch` configured from execution context / `ProjectSettings`.
      const auto settings = gridlock::core::ConfigManager::instance().loadProjectSettings();
      QJsonObject launchArgs;
      const QString programToLaunch = m_currentBinaryPath.isEmpty() ? QString::fromStdString(settings.targetBinary) : m_currentBinaryPath;
      launchArgs["program"] = programToLaunch;
      launchArgs["stopOnEntry"] = false;

      // Tokenize target CLI arguments (preserving quoted strings) and environment assignments.
      QString rawArgs = targetArguments().trimmed();
      if (rawArgs.isEmpty()) rawArgs = !settings.targetArguments.isEmpty() ? settings.targetArguments.trimmed() : QString::fromStdString(settings.programArguments).trimmed();
      QJsonArray argsArray;
      for (const QString& arg : QProcess::splitCommand(rawArgs)) argsArray.append(arg);
      launchArgs["args"] = argsArray;
      const QJsonArray envArray = buildLaunchEnvArray(QString::fromStdString(settings.environmentVariables));
      if (!envArray.isEmpty()) launchArgs["env"] = envArray;
      QString cwd = workingDirectory().trimmed();
      if (cwd.isEmpty()) cwd = QString::fromStdString(settings.workingDirectory).trimmed();
      if (cwd.isEmpty()) cwd = gridlock::core::ConfigManager::instance().workspacePath().trimmed();
      if (cwd.isEmpty()) cwd = QFileInfo(programToLaunch).absolutePath();
      launchArgs["cwd"] = cwd;
      sendRequest("launch", launchArgs);
    } else if (command == "stackTrace") {
      // Parse up to 64 unwound stack frames, cache frame descriptors, and broadcast `stackTraceUpdated`.
      if (m_stackTraceRequests.contains(respSeq)) {
        const int rankId = m_stackTraceRequests.take(respSeq);
        const QJsonArray stackFrames = message["body"].toObject()["stackFrames"].toArray();
        QVector<StackFrameEntry> frames; frames.reserve(stackFrames.size());
        for (int idx = 0; idx < stackFrames.size(); ++idx) {
          const QJsonObject fObj = stackFrames.at(idx).toObject();
          StackFrameEntry entry; entry.level = idx; entry.frameId = fObj["id"].toInt();
          entry.function = fObj["name"].toString(QStringLiteral("??"));
          if (fObj.contains("source")) entry.file = fObj["source"].toObject()["path"].toString();
          entry.line = fObj["line"].toInt(0);
          const QString ipRef = fObj["instructionPointerReference"].toString();
          if (ipRef.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) { bool ok = false; entry.address = ipRef.mid(2).toULongLong(&ok, 16); }
          frames.append(entry);
        }
        m_rankFrames[rankId] = frames;
        const bool hadPendingSelect = m_pendingFrameSelect.contains(rankId);
        const int targetLevel = hadPendingSelect ? m_pendingFrameSelect.take(rankId) : 0;
        const StackFrameEntry* chosen = nullptr;
        if (!frames.isEmpty()) {
          for (const auto& f : frames) {
            if (f.level == targetLevel) { chosen = &f; break; }
          }
          if (!chosen) chosen = &frames.front();
          m_activeFrameIds[rankId] = chosen->frameId;
        } else {
          m_activeFrameIds.remove(rankId);
        }
        emit stackTraceUpdated(rankId, frames);
        if (chosen) {
          if (!chosen->file.isEmpty() && chosen->line > 0) emit locationChanged(rankId, chosen->file, chosen->line);
          requestScopes(chosen->frameId, rankId);
          evaluateRegisteredWatches(rankId);
        }
      }
    } else if (command == "threads") {
      const QJsonArray rawThreads = message["body"].toObject()["threads"].toArray();
      const int curThread = m_activeThreadIds.value(0, 1);
      QVector<ThreadEntry> threads; threads.reserve(rawThreads.size());
      for (const QJsonValue& tv : rawThreads) {
        const QJsonObject tObj = tv.toObject();
        ThreadEntry th; th.threadId = tObj["id"].toInt(1); th.name = tObj["name"].toString(QStringLiteral("main"));
        th.osTid = parseOsTidFromTargetId(th.name);
        if (th.osTid <= 0) { const qint64 rawId = tObj["id"].toInteger(0); if (rawId > 0) th.osTid = static_cast<int64_t>(rawId); }
        th.state = QStringLiteral("stopped"); th.isCurrent = (th.threadId == curThread);
        threads.append(th);
      }
      m_rankThreads[0] = threads;
      emit threadsUpdated(0, threads);
    } else if (command == "scopes") {
      if (m_scopesRequests.contains(respSeq)) {
        const int rankId = m_scopesRequests.take(respSeq);
        const QJsonArray scopes = message["body"].toObject()["scopes"].toArray();
        int localsRef = 0;
        int fallbackRef = 0;
        for (const QJsonValue& scVal : scopes) {
          const QJsonObject scObj = scVal.toObject();
          const QString scName = scObj["name"].toString();
          const int ref = scObj["variablesReference"].toInt(0);
          if (ref <= 0) continue;
          if (scName.contains(QStringLiteral("Register"), Qt::CaseInsensitive)) {
            const int regSeq = sendRequest("variables", QJsonObject{{"variablesReference", ref}});
            if (regSeq > 0) m_registersRequests[regSeq] = rankId;
          } else if (scName.contains(QStringLiteral("Local"), Qt::CaseInsensitive)) {
            if (localsRef == 0) localsRef = ref;
          } else if (fallbackRef == 0) {
            fallbackRef = ref;
          }
        }
        const int resolvedLocalsRef = (localsRef > 0) ? localsRef : fallbackRef;
        if (resolvedLocalsRef > 0) m_localsScopeRef[rankId] = resolvedLocalsRef;
        else m_localsScopeRef.remove(rankId);
        emit scopesUpdated(rankId, scopes);
      }
    } else if (command == "setVariable") {
      if (m_setVariableRequests.contains(respSeq)) {
        const auto sv = m_setVariableRequests.take(respSeq);
        const int activeFrame = activeFrameId(sv.rankId);
        if (activeFrame >= 0) requestScopes(activeFrame, sv.rankId);
      }
    } else if (command == "variables") {
      const QJsonArray vars = message["body"].toObject()["variables"].toArray();
      if (m_varChildRequests.contains(respSeq)) {
        const auto cr = m_varChildRequests.take(respSeq); QVariantList children;
        for (const QJsonValue& v : vars) { const QJsonObject o = v.toObject(); const int vr = o["variablesReference"].toInt(0); const QString val = o["value"].toString();
          children.append(QVariantMap{{"name", o["name"].toString()}, {"value", val}, {"type", o["type"].toString()}, {"hasChildren", vr > 0 || val.trimmed().startsWith('{')}, {"variablesReference", vr}}); }
        emit variableChildrenUpdated(cr.first, cr.second, children);
      }
      if (m_variablesRequests.contains(respSeq)) { const auto pair = m_variablesRequests.take(respSeq); emit localsUpdated(pair.first, pair.second, vars); }
      else if (m_registersRequests.contains(respSeq) || m_registerGroupRequests.contains(respSeq)) {
        handleRegistersVariablesResponse(respSeq, true, vars);
      }
    } else if (command == "readMemory") {
      if (m_memoryRequests.contains(respSeq)) {
        const int rankId = m_memoryRequests.take(respSeq);
        const QJsonObject body = message["body"].toObject();
        emit memoryRead(rankId, body["address"].toString(), QByteArray::fromBase64(body["data"].toString().toUtf8()));
      }
    } else if (command == "evaluate") {
      const QString result = message["body"].toObject()["result"].toString();
      if (m_replRequests.contains(respSeq)) {
        emit debuggerConsoleOutput(m_replRequests.take(respSeq), result, false);
      } else if (m_heatmapRequests.contains(respSeq)) {
        const auto req = m_heatmapRequests.take(respSeq);
        static const QRegularExpression re("(0x[0-9a-fA-F]+)");
        const QRegularExpressionMatch match = re.match(result);
        if (match.hasMatch() && m_rankToPid.contains(req.rankId)) {
          bool ok = false;
          const uintptr_t baseAddress = match.captured(1).toULongLong(&ok, 16);
          if (ok) dispatchAsyncHeatmapRead(m_rankToPid[req.rankId], baseAddress, req.rows, req.cols);
        }
      } else if (m_sizeFallbackRequests.contains(respSeq)) {
        const auto pair = m_sizeFallbackRequests.take(respSeq);
        static const QRegularExpression kSizeSummaryRe(QStringLiteral("\\bsize\\s*=\\s*(\\d+)"));
        const auto sm = kSizeSummaryRe.match(result);
        emit expressionEvaluated(pair.first, pair.second, sm.hasMatch() ? sm.captured(1) : result);
      } else if (m_evaluateRequests.contains(respSeq)) {
        const auto pair = m_evaluateRequests.take(respSeq);
        emit expressionEvaluated(pair.first, pair.second, result);
      }
    } else if (command == "dataBreakpointInfo") {
      if (m_dataBpInfoRequests.contains(respSeq)) {
        const auto spec = m_dataBpInfoRequests.take(respSeq);
        const QString dataId = message["body"].toObject()["dataId"].toString();
        if (!dataId.isEmpty()) { m_activeDataBreakpoints[spec.first] = std::make_pair(dataId, spec.second); syncDataBreakpoints(); }
      }
    } else if (command == "setBreakpoints") {
      if (m_setBreakpointsRequests.contains(respSeq)) {
        const auto req = m_setBreakpointsRequests.take(respSeq);
        const QJsonArray bps = message["body"].toObject()["breakpoints"].toArray();
        for (int i = 0; i < bps.size() && i < req.second.size(); ++i) {
          const QJsonObject obj = bps.at(i).toObject();
          ResolvedBreakpointInfo info;
          info.rank = 0;
          info.backendId = obj.value(QStringLiteral("id")).toInt(-1);
          info.requestedFile = req.first;
          info.requestedLine = req.second.at(i);
          const QJsonObject srcObj = obj.value(QStringLiteral("source")).toObject();
          info.resolvedFile = srcObj.value(QStringLiteral("path")).toString(req.first);
          info.resolvedLine = obj.value(QStringLiteral("line")).toInt(info.requestedLine);
          const QString ref = obj.value(QStringLiteral("instructionReference")).toString().trimmed();
          if (ref.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
            bool ok = false;
            const uint64_t addr = ref.mid(2).toULongLong(&ok, 16);
            if (ok) info.resolvedAddress = addr;
          }
          if (info.resolvedLine > 0 || info.resolvedAddress != 0ULL) {
            emit breakpointResolved(info);
          }
        }
      }
    } else if (command == "setFunctionBreakpoints") {
      const QJsonArray bps = message["body"].toObject()["breakpoints"].toArray();
      for (const auto& v : bps) {
        const QJsonObject obj = v.toObject();
        ResolvedBreakpointInfo info;
        info.rank = 0;
        info.backendId = obj.value(QStringLiteral("id")).toInt(-1);
        info.resolvedFile = obj.value(QStringLiteral("source")).toObject().value(QStringLiteral("path")).toString();
        info.resolvedLine = obj.value(QStringLiteral("line")).toInt(0);
        const QString ref = obj.value(QStringLiteral("instructionReference")).toString().trimmed();
        if (ref.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
          bool ok = false;
          const uint64_t addr = ref.mid(2).toULongLong(&ok, 16);
          if (ok) info.resolvedAddress = addr;
        }
        if (info.resolvedLine > 0 || info.resolvedAddress != 0ULL) emit breakpointResolved(info);
      }
    } else if (command == "setInstructionBreakpoints") {
      const QJsonArray bps = message["body"].toObject()["breakpoints"].toArray();
      for (const auto& v : bps) {
        const QJsonObject obj = v.toObject();
        ResolvedBreakpointInfo info;
        info.rank = 0;
        info.backendId = obj.value(QStringLiteral("id")).toInt(-1);
        info.isAddressBreakpoint = true;
        info.resolvedFile = obj.value(QStringLiteral("source")).toObject().value(QStringLiteral("path")).toString();
        info.resolvedLine = obj.value(QStringLiteral("line")).toInt(0);
        const QString ref = obj.value(QStringLiteral("instructionReference")).toString().trimmed();
        if (ref.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
          bool ok = false;
          const uint64_t addr = ref.mid(2).toULongLong(&ok, 16);
          if (ok) info.resolvedAddress = addr;
        }
        if (info.resolvedAddress != 0ULL) emit breakpointResolved(info);
      }
    } else if (command == "setDataBreakpoints") {
      if (m_setDataBpRequests.contains(respSeq)) {
        const QStringList exprs = m_setDataBpRequests.take(respSeq);
        const QJsonArray bps = message["body"].toObject()["breakpoints"].toArray();
        m_dataBpIdToExpr.clear();
        for (int i = 0; i < bps.size() && i < exprs.size(); ++i) {
          const int bpId = bps.at(i).toObject()["id"].toInt(-1);
          if (bpId >= 0) m_dataBpIdToExpr.insert(bpId, exprs.at(i));
        }
      }
    }
  } else if (type == "event") {
    // Handle asynchronous adapter notifications (`initialized`, `stopped`, `continued`, `output`, `process`, `terminated`).
    const QString event = message["event"].toString();
    if (event == "initialized") {
      for (auto it = m_breakpoints.constBegin(); it != m_breakpoints.constEnd(); ++it) {
        if (!it.value().isEmpty()) sendFileBreakpoints(it.key());
      }
      if (!m_symbolicBreakpoints.isEmpty()) {
        sendFunctionBreakpoints();
      }
      if (!m_instructionBreakpoints.isEmpty()) {
        QJsonArray arr;
        for (uint64_t addr : std::as_const(m_instructionBreakpoints)) {
          arr.append(QJsonObject{{QStringLiteral("instructionReference"), QStringLiteral("0x%1").arg(addr, 0, 16)}});
        }
        sendRequest(QStringLiteral("setInstructionBreakpoints"), QJsonObject{{QStringLiteral("breakpoints"), arr}});
      }
      sendRequest("configurationDone");
      m_state = SessionState::Running;
      emit stateChanged(m_state);
    } else if (event == "continued") {
      const QJsonObject body = message["body"].toObject();
      const bool allCont = body["allThreadsContinued"].toBool(true);
      const int tid = body["threadId"].toInt(0);
      transitionToRunningState((allCont || tid <= 0) ? -1 : resolveRankIdForThread(tid));
    } else if (event == "stopped") {
      const QJsonObject body = message["body"].toObject();
      const QString reason = body["reason"].toString();
      const int threadId = body["threadId"].toInt(1);
      const int rankId = resolveRankIdForThread(threadId);
      m_activeThreadIds[rankId] = threadId;
      invalidateActiveFrames(rankId);

      m_state = SessionState::Paused;
      emit stateChanged(m_state);
      if (reason.contains(QStringLiteral("data"), Qt::CaseInsensitive) || reason.contains(QStringLiteral("watchpoint"), Qt::CaseInsensitive)) {
        QString expr;
        const QJsonArray hitIds = body["hitBreakpointIds"].toArray();
        for (const QJsonValue& idVal : hitIds) {
          const int bpId = idVal.toInt(-1);
          if (bpId >= 0 && m_dataBpIdToExpr.contains(bpId)) {
            expr = m_dataBpIdToExpr.value(bpId);
            break;
          }
        }
        if (expr.isEmpty()) {
          if (!m_activeDataBreakpoints.isEmpty()) {
            QStringList keys = m_activeDataBreakpoints.keys();
            keys.sort();
            expr = keys.first();
          } else {
            expr = QStringLiteral("watchpoint");
          }
        }
        emit watchpointHit(rankId, expr, QString(), body["description"].toString(body["text"].toString()));
      }
      emit executionStopped(rankId, reason);
      if (m_processCount > 0) sendRequest("threads");
      requestStackTrace(rankId);
    } else if (event == "output") {
      const QJsonObject body = message["body"].toObject();
      const QString output = body["output"].toString();
      static const QRegularExpression re("(?:Submitted batch job |Granted job allocation )(\\d+)");
      const QRegularExpressionMatch match = re.match(output);
      if (match.hasMatch()) { m_slurmJobId = match.captured(1).toInt(); m_state = SessionState::Queued; emit stateChanged(m_state); }
      const QString category = body["category"].toString();
      emit targetOutputReceived(category, output);
      if (category == QLatin1String("stdout") || category == QLatin1String("stderr")) {
        emit programOutputReceived(0, output.trimmed(), category == QLatin1String("stderr"));
      }
    } else if (event == "process") {
      const qint64 pid = message["body"].toObject()["systemProcessId"].toVariant().toLongLong();
      if (pid > 0) {
        const pid_t targetPid = static_cast<pid_t>(pid);
        bool alreadyMapped = false;
        for (auto it = m_rankToPid.constBegin(); it != m_rankToPid.constEnd(); ++it) {
          if (it.value() == targetPid) { alreadyMapped = true; break; }
        }
        const int maxRanks = (std::max)(1, m_processCount);
        if (!alreadyMapped && m_rankToPid.size() < maxRanks) {
          m_rankToPid[m_rankToPid.size()] = targetPid;
        }
      }
    } else if (event == "terminated" || event == "exited") {
      resetSessionState();
      m_state = SessionState::Disconnected;
      emit stateChanged(m_state);
    }
  }
  emit messageReceived(message);
}

void DapCoordinator::handleProcessError(QProcess::ProcessError error) {
  if (m_shuttingDown) return;
  resetSessionState();
  const QString errStr = m_process ? m_process->errorString() : QStringLiteral("DAP adapter process error");
  qWarning() << "[DAP] Adapter process error:" << error << "-" << errStr;
  emit errorOccurred(errStr);
  m_state = SessionState::Disconnected; emit stateChanged(m_state);
}

void DapCoordinator::handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus) {
  if (m_shuttingDown) return;
  resetSessionState();
  emit adapterExited(exitCode, exitStatus);
  m_state = SessionState::Disconnected; emit stateChanged(m_state);
}

void DapCoordinator::dispatchAsyncHeatmapRead(pid_t pid, uintptr_t baseAddress, int rows, int cols) {
  if (pid <= 0 || baseAddress == 0 || rows <= 0 || cols <= 0) return;
  const qint64 count64 = static_cast<qint64>(rows) * static_cast<qint64>(cols);
  if (count64 <= 0 || count64 > (32LL * 1024 * 1024) / static_cast<qint64>(sizeof(double))) return;
  const QPointer<DapCoordinator> self(this);
  const size_t count = static_cast<size_t>(count64);
  try {
    (void)QtConcurrent::run([self, pid, baseAddress, count, rows, cols]() {
      try {
        std::vector<double> data = NativeMemoryReader::readDoubles(pid, baseAddress, count);
        if (data.empty()) return;
        if (QCoreApplication* app = QCoreApplication::instance()) {
          QMetaObject::invokeMethod(
              app,
              [self, data = std::move(data), rows, cols]() {
                if (self) emit self->heatmapDataReady(data, rows, cols);
              },
              Qt::QueuedConnection);
        }
      } catch (const std::exception& e) {
        qWarning() << "[Heatmap] Native memory read failed:" << e.what();
      } catch (...) {
        qWarning() << "[Heatmap] Native memory read failed with unknown exception.";
      }
    });
  } catch (const std::exception& e) {
    qWarning() << "Heatmap memory read failed:" << e.what();
  }
}
