/**
 * @file DapCoordinator.cpp
 * @brief DAP adapter process lifecycle, `Content-Length` framing, and response/event dispatch.
 *
 * Manages the `lldb-dap` child process, incremental `Content-Length` JSON-RPC
 * stream parsing, session shutdown/teardown, and incoming `response`/`event`
 * state transitions.
 */

#include "DapCoordinator.hpp"

#include <cerrno>
#include <csignal>
#include <sys/wait.h>

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStringList>
#include <QThread>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/mpi/MpiLimits.hpp"
#include "core/project/ToolchainBuildRunner.hpp"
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
  connect(this, &DapCoordinator::stateChanged, this, [this](SessionState s) {
    BackendSessionState unified = BackendSessionState::Disconnected;
    switch (s) {
      case SessionState::Disconnected: unified = BackendSessionState::Disconnected; break;
      case SessionState::Launching: unified = BackendSessionState::Launching; break;
      case SessionState::Queued: unified = BackendSessionState::Queued; break;
      case SessionState::Running: unified = BackendSessionState::Running; break;
      case SessionState::Paused: unified = BackendSessionState::Paused; break;
      case SessionState::Terminating: unified = BackendSessionState::Terminating; break;
    }
    emit sessionStateChanged(unified);
    if (s == SessionState::Running || s == SessionState::Disconnected) {
      const auto execState = (s == SessionState::Running) ? gridlock::RankExecutionState::Running
                                                          : gridlock::RankExecutionState::Offline;
      const int ranks = (std::max)(1, m_processCount);
      for (int r = 0; r < ranks; ++r) {
        auto& st = m_rankStates[r];
        st.rankId = r;
        st.currentState = execState;
        emit rankStateChanged(r, st);
      }
    }
  });
  connect(this, &DapCoordinator::executionStopped, this, [this](int rankId, const QString& /*reason*/) {
    auto& st = m_rankStates[rankId];
    st.rankId = rankId;
    st.currentState = gridlock::RankExecutionState::Stopped;
    emit rankStateChanged(rankId, st);
  });
  connect(this, &IBackendCoordinator::locationChanged, this, [this](int rankId, const QString& file, int line) {
    auto& st = m_rankStates[rankId];
    st.rankId = rankId;
    st.currentFile = file;
    st.currentLine = line;
  });
  connect(this, &IBackendCoordinator::rankStopped, this,
          [this](int rank, int /*threadId*/, const QString& /*reason*/, const QString& file, int line, const QString& func, uint64_t /*pc*/) {
            auto& st = m_rankStates[rank];
            st.rankId = rank;
            st.currentState = gridlock::RankExecutionState::Stopped;
            if (!file.isEmpty()) st.currentFile = file;
            if (line > 0) st.currentLine = line;
            if (!func.isEmpty()) st.currentFunction = func;
            emit rankStateChanged(rank, st);
          });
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
  m_inDestructor = true;
  m_shuttingDown = true;
  QSignalBlocker blocker(this);
  stopSession(true);
}

QString DapCoordinator::resolveAdapterExecutable(const QString& explicitProgram, QString* outError) {
  QString candidate = explicitProgram.trimmed();
  auto& cfg = gridlock::core::ConfigManager::instance();
  if (candidate.isEmpty()) candidate = cfg.globalDapAdapterPath().trimmed();
  if (candidate.isEmpty()) {
    candidate = gridlock::core::ToolchainBuildRunner::resolveTrustedRustDebuggerPath(
        cfg.workspacePath(), /*preferLldb=*/true);
  }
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

/** @brief Transmits the DAP `initialize` request with safe LLDB init defaults. */
void DapCoordinator::initializeAdapter() {
  sendRequest(QStringLiteral("initialize"), buildInitializeArguments());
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
}  // namespace

void DapCoordinator::logDapTrace(const char* prefix, const QJsonObject& payload) {
  const QByteArray compact = QJsonDocument(payload).toJson(QJsonDocument::Compact);
  if (lcGridlockDap().isDebugEnabled()) {
    qCDebug(lcGridlockDap) << prefix << compact;
  } else {
    qInfo() << prefix << compact;
  }
}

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
  if (rankId < 0) m_pendingStoppedEvents.clear();
  else m_pendingStoppedEvents.remove(rankId);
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
  m_currentBinaryPath.clear();
  m_framer.clear();
  clearPendingRequests();
  m_setBreakpointsRequests.clear();
  m_pendingStoppedEvents.clear();
  m_pendingDataWatchpoints.clear();
  m_rankToPid.clear();
  m_launchedPidStartTicks.clear();
  invalidateActiveFrames(-1);
  m_activeThreadIds.clear();
  m_pendingFrameSelect.clear();
  m_rankThreads.clear();
  m_rankStates.clear();
  m_reverseRecordingRanks.clear();
  m_activeDataBreakpoints.clear();
  m_dataBpIdToExpr.clear();
}

QJsonObject DapCoordinator::buildDisconnectArguments(bool wasAttached) {
  return QJsonObject{
      {QStringLiteral("restart"), false},
      {QStringLiteral("terminateDebuggee"), !wasAttached},
  };
}

quint64 DapCoordinator::readProcessStartTicks(pid_t pid) {
  if (pid <= 0) return 0;
  QFile statFile(QStringLiteral("/proc/%1/stat").arg(static_cast<qint64>(pid)));
  if (!statFile.open(QIODevice::ReadOnly)) return 0;
  const QByteArray raw = statFile.readAll();
  const qsizetype rparen = raw.lastIndexOf(')');
  if (rparen < 0 || rparen + 2 >= raw.size()) return 0;
  const QList<QByteArray> fields = raw.mid(rparen + 2).split(' ');
  // Field 3 is fields[0] (state); field 22 (starttime) is fields[19].
  if (fields.size() <= 19) return 0;
  bool ok = false;
  const quint64 ticks = fields.at(19).toULongLong(&ok);
  return ok ? ticks : 0;
}

namespace {

char readProcStateChar(pid_t pid) {
  if (pid <= 0) return '\0';
  QFile statFile(QStringLiteral("/proc/%1/stat").arg(static_cast<qint64>(pid)));
  if (!statFile.open(QIODevice::ReadOnly)) return '\0';
  const QByteArray raw = statFile.readAll();
  const qsizetype rparen = raw.lastIndexOf(')');
  if (rparen < 0 || rparen + 2 >= raw.size()) return '\0';
  return raw.at(rparen + 2);
}

bool reapOrCheckGone(pid_t pid) {
  int status = 0;
  const pid_t w = ::waitpid(pid, &status, WNOHANG);
  if (w == pid) return true;
  if (::kill(pid, 0) != 0 && errno == ESRCH) return true;
  return readProcStateChar(pid) == 'Z';
}

}  // namespace

void DapCoordinator::terminateAndReapLaunchedPid(pid_t pid, quint64 expectedStartTicks) {
  if (pid <= 0) return;
  const pid_t selfPid = static_cast<pid_t>(QCoreApplication::applicationPid());
  if (pid == selfPid) return;
  if (expectedStartTicks != 0) {
    const quint64 curTicks = readProcessStartTicks(pid);
    if (curTicks == 0 || curTicks != expectedStartTicks) return;
  }
  if (reapOrCheckGone(pid)) return;

  const char state = readProcStateChar(pid);
  if (state == 'T' || state == 't') {
    // Stopped/ptrace-stopped inferiors (STAT=T/Tl) cannot handle SIGTERM; kill directly.
    (void)::kill(pid, SIGKILL);
  } else {
    (void)::kill(pid, SIGTERM);
    QElapsedTimer grace;
    grace.start();
    while (grace.elapsed() < 150) {
      if (reapOrCheckGone(pid)) return;
      const char st = readProcStateChar(pid);
      if (st == 'T' || st == 't') break;
      QThread::msleep(10);
    }
    if (reapOrCheckGone(pid)) return;
    if (expectedStartTicks != 0) {
      const quint64 curTicks = readProcessStartTicks(pid);
      if (curTicks == 0 || curTicks != expectedStartTicks) return;
    }
    (void)::kill(pid, SIGKILL);
  }

  QElapsedTimer reapWait;
  reapWait.start();
  while (reapWait.elapsed() < 150) {
    if (reapOrCheckGone(pid)) return;
    QThread::msleep(10);
  }
}

void DapCoordinator::stopSession(bool silentShutdown) {
  m_shuttingDown = true;
  const bool wasAttached = m_isAttachedSession;
  m_state = SessionState::Terminating;
  if (!silentShutdown) emit stateChanged(m_state);
  if (m_slurmJobId > 0) (void)cancelSlurmJobDetached(m_slurmJobId);

  QHash<pid_t, quint64> trackedLaunchedPids;
  if (!wasAttached) {
    trackedLaunchedPids = m_launchedPidStartTicks;
    for (auto it = m_rankToPid.constBegin(); it != m_rankToPid.constEnd(); ++it) {
      if (it.value() > 0 && !trackedLaunchedPids.contains(it.value())) {
        trackedLaunchedPids.insert(it.value(), 0);
      }
    }
  }

  if (m_process) m_process->disconnect();
  if (isAdapterRunning()) {
    sendRequest(QStringLiteral("disconnect"), buildDisconnectArguments(wasAttached));
    if (m_process && m_process->state() == QProcess::Running) {
      m_process->waitForBytesWritten(150);
    }
  }
  if (m_process) {
    if (m_process->state() == QProcess::Starting) m_process->waitForStarted(250);
    if (m_process->state() != QProcess::NotRunning && !m_process->waitForFinished(500)) {
      m_process->terminate();
      if (!m_process->waitForFinished(250)) {
        m_process->kill();
        m_process->waitForFinished(250);
      }
    }
  }
  if (!wasAttached) {
    for (auto it = trackedLaunchedPids.constBegin(); it != trackedLaunchedPids.constEnd(); ++it) {
      terminateAndReapLaunchedPid(it.key(), it.value());
    }
  }
  resetSessionState();
  m_state = SessionState::Disconnected;
  if (!m_inDestructor) {
    m_shuttingDown = false;
    bindProcessSignals();
  }
  if (!silentShutdown && !m_inDestructor) {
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
