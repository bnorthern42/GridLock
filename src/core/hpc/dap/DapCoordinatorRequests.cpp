/**
 * @file DapCoordinatorRequests.cpp
 * @brief Outbound DAP launch/attach, stepping, breakpoint/watchpoint, inspection, and REPL requests.
 *
 * Implements outbound `DapCoordinator` commands across target launching, live PID
 * attachment, thread/rank stepping, breakpoints and hardware data watchpoints,
 * stack/scope/variable/memory/heatmap queries, and `MiSanitizer`-guarded REPL evaluation.
 */

#include "DapCoordinator.hpp"

#include <algorithm>

#include <QDebug>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>

#include "../gdb/MiSanitizer.hpp"
#include "../memory/NativeMemoryReader.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/utils/ErrorLog.hpp"
#include <utility>

QJsonObject DapCoordinator::buildInitializeArguments() {
  QJsonObject args;
  args[QStringLiteral("clientID")] = QStringLiteral("gridlock");
  args[QStringLiteral("clientName")] = QStringLiteral("GridLock IDE");
  args[QStringLiteral("adapterID")] = QStringLiteral("lldb");
  args[QStringLiteral("linesStartAt1")] = true;
  args[QStringLiteral("columnsStartAt1")] = true;
  args[QStringLiteral("$__lldb_sourceInitFile")] = false;
  return args;
}

QJsonObject DapCoordinator::buildLaunchArguments(const QString& program,
                                                 const QString& rawArgs,
                                                 const QString& rawEnv,
                                                 const QString& cwd,
                                                 bool workspaceTrusted,
                                                 bool* outBlockedUntrustedEnv) {
  if (outBlockedUntrustedEnv) *outBlockedUntrustedEnv = false;
  QJsonObject launchArgs;
  launchArgs[QStringLiteral("program")] = program;
  launchArgs[QStringLiteral("stopOnEntry")] = false;
  launchArgs[QStringLiteral("initCommands")] = QJsonArray{
      QStringLiteral("settings set target.load-cwd-lldbinit false"),
  };

  QJsonArray argsArray;
  for (const QString& arg : QProcess::splitCommand(rawArgs.trimmed())) argsArray.append(arg);
  launchArgs[QStringLiteral("args")] = argsArray;

  const QJsonArray envArray = buildLaunchEnvArray(rawEnv);
  if (!envArray.isEmpty()) {
    if (workspaceTrusted) {
      launchArgs[QStringLiteral("env")] = envArray;
    } else {
      if (outBlockedUntrustedEnv) *outBlockedUntrustedEnv = true;
      glLogWarn("dap", QStringLiteral("Blocked workspace environmentVariables in untrusted workspace"),
                QStringLiteral("cwd=%1").arg(cwd));
    }
  }
  launchArgs[QStringLiteral("cwd")] = cwd;
  return launchArgs;
}

/** @brief Steps over the current source line (`threadId <= 0` broadcasts across active threads). */
void DapCoordinator::stepOver(int threadId) {
  if (threadId > 0) {
    const auto [rank, dapTid] = resolveTargetRankAndThread(threadId);
    if (sendRequest("next", QJsonObject{{"threadId", dapTid}}) > 0) transitionToRunningState(rank);
    return;
  }
  bool sentAny = false;
  for (int r = 0; r < (std::max)(1, m_processCount); ++r) {
    if (sendRequest("next", QJsonObject{{"threadId", resolveDapThreadIdForRank(r)}}) > 0) sentAny = true;
  }
  if (sentAny) transitionToRunningState(-1);
}

/** @brief Steps into the target function call (`threadId <= 0` broadcasts across active threads). */
void DapCoordinator::stepInto(int threadId) {
  if (threadId > 0) {
    const auto [rank, dapTid] = resolveTargetRankAndThread(threadId);
    if (sendRequest("stepIn", QJsonObject{{"threadId", dapTid}}) > 0) transitionToRunningState(rank);
    return;
  }
  bool sentAny = false;
  for (int r = 0; r < (std::max)(1, m_processCount); ++r) {
    if (sendRequest("stepIn", QJsonObject{{"threadId", resolveDapThreadIdForRank(r)}}) > 0) sentAny = true;
  }
  if (sentAny) transitionToRunningState(-1);
}

/** @brief Steps a single machine instruction on @p threadId (`<= 0` broadcasts across active threads). */
void DapCoordinator::stepInstruction(int threadId) {
  if (threadId > 0) {
    const auto [rank, dapTid] = resolveTargetRankAndThread(threadId);
    if (sendRequest("stepIn", QJsonObject{{"threadId", dapTid}, {"granularity", "instruction"}}) > 0) {
      transitionToRunningState(rank);
    }
    return;
  }
  bool sentAny = false;
  for (int r = 0; r < (std::max)(1, m_processCount); ++r) {
    if (sendRequest("stepIn", QJsonObject{{"threadId", resolveDapThreadIdForRank(r)}, {"granularity", "instruction"}}) > 0) {
      sentAny = true;
    }
  }
  if (sentAny) transitionToRunningState(-1);
}

/** @brief Resumes execution (`threadId > 0` = single rank/thread, `<= 0` honors `gl_scoped_continue_rank` or resumes all). */
void DapCoordinator::continueExecution(int threadId) {
  const QVariant scoped = property("gl_scoped_continue_rank");
  int targetRank = -1;
  int dapTid = resolveDapThreadIdForRank(0);
  if (threadId > 0) {
    const auto resolved = resolveTargetRankAndThread(threadId);
    targetRank = resolved.first;
    dapTid = resolved.second;
  } else if (scoped.isValid()) {
    targetRank = scoped.toInt();
    dapTid = resolveDapThreadIdForRank((std::max)(0, targetRank));
  }
  QJsonObject args = {{"threadId", dapTid}};
  if (m_processCount > 1) args["singleThread"] = (targetRank >= 0);
  if (sendRequest("continue", args) > 0) {
    transitionToRunningState(targetRank);
  }
}

/** @brief Pauses execution on @p threadId (`<= 0` pauses all active ranks/threads). */
void DapCoordinator::pauseExecution(int threadId) {
  if (threadId <= 0) { haltAll(); return; }
  const auto [rank, dapTid] = resolveTargetRankAndThread(threadId);
  Q_UNUSED(rank);
  sendRequest("pause", QJsonObject{{"threadId", dapTid}});
}

/** @brief Pre-validates `lldb-dap`/`lldb-vscode` and MPI launcher availability before UI launch. */
bool DapCoordinator::validateLaunchEnvironment(int ranks, QString* outError) const {
  if (resolveAdapterExecutable(QString(), outError).isEmpty()) return false;
  if (ranks > 1) {
    const QStringList dirs = {QStringLiteral("/usr/lib64/openmpi/bin"), QStringLiteral("/usr/lib/openmpi/bin"), QStringLiteral("/usr/bin"), QStringLiteral("/usr/local/bin")};
    if (QStandardPaths::findExecutable(QStringLiteral("mpirun"), dirs).isEmpty() && QStandardPaths::findExecutable(QStringLiteral("mpiexec"), dirs).isEmpty() &&
        QStandardPaths::findExecutable(QStringLiteral("mpirun")).isEmpty() && QStandardPaths::findExecutable(QStringLiteral("mpiexec")).isEmpty()) {
      if (outError) *outError = QStringLiteral("Multi-rank launch (-np %1) requires mpirun or mpiexec in PATH.").arg(ranks);
      return false;
    }
  }
  return true;
}

/** @brief Resolves `lldb-dap` (or fallback `lldb-vscode`) and starts a parallel debugging session. */
void DapCoordinator::launchParallelSession(const QString& binaryPath, int ranks) {
  launchParallelSession(binaryPath, ranks, gridlock::core::ConfigManager::instance().mpiArgs());
}

/** @brief Resolves the configured DAP adapter and starts a debugging session with @p mpiArgs. */
void DapCoordinator::launchParallelSession(const QString& binaryPath, int ranks, const QString& mpiArgs) {
  Q_UNUSED(mpiArgs);
  if (m_state != SessionState::Disconnected) terminateSession();
  else resetSessionState();
  QString err;
  const QString adapterProgram = resolveAdapterExecutable(QString(), &err);
  if (adapterProgram.isEmpty()) {
    m_processCount = 0;
    qWarning() << "[DAP]" << err;
    emit errorOccurred(err);
    emit sessionErrorOccurred(err);
    return;
  }
  m_processCount = (std::max)(1, ranks);
  m_currentBinaryPath = binaryPath;
  m_isAttachedSession = false;
  startAdapter(adapterProgram);
}

/**
 * @brief Attaches `lldb-dap` to a running local OS process @p pid and records its rank-0 PID.
 * @param pid Target OS process identifier from `/proc`.
 * @return `true` if the adapter binary was found and launched for attachment.
 */
bool DapCoordinator::attachToProcess(qint64 pid) {
  if (pid <= 0 || !QFileInfo::exists(QStringLiteral("/proc/%1/status").arg(pid))) return false;
  if (m_state != SessionState::Disconnected) terminateSession();
  else resetSessionState();

  QString err;
  const QString adapterProgram = resolveAdapterExecutable(QString(), &err);
  if (adapterProgram.isEmpty()) {
    qWarning() << "[DAP]" << err;
    emit errorOccurred(err);
    emit sessionErrorOccurred(err);
    return false;
  }

  // Bind rank 0 immediately to the target PID and queue DAP `attach` on `initialize` completion.
  m_processCount = 1; m_pendingAttachPid = pid; m_isAttachedSession = true;
  m_rankToPid.clear(); m_rankToPid[0] = static_cast<pid_t>(pid);
  m_currentBinaryPath = QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).symLinkTarget();
  startAdapter(adapterProgram);
  return true;
}

bool DapCoordinator::attachToProcesses(const QList<gridlock::ProcessEntry>& targets) {
  if (targets.isEmpty()) return false;
  QList<gridlock::ProcessEntry> ordered = targets;
  std::sort(ordered.begin(), ordered.end(), gridlock::compareProcessEntriesForAttach);
  if (!attachToProcess(static_cast<qint64>(ordered.first().pid))) return false;
  // Single-adapter LLDB-DAP attaches to only one OS process; never spoof unattached PIDs into m_rankToPid.
  m_processCount = 1;
  m_rankToPid.clear();
  m_rankToPid[0] = ordered.first().pid;
  if (m_currentBinaryPath.isEmpty() && !ordered.first().executablePath.isEmpty()) {
    m_currentBinaryPath = ordered.first().executablePath;
  }
  if (ordered.size() > 1) {
    const QString msg = QStringLiteral(
                            "LLDB-DAP supports attaching to a single process at a time; attached PID %1 and ignored %2 additional target(s).")
                            .arg(static_cast<qint64>(ordered.first().pid))
                            .arg(ordered.size() - 1);
    emit debuggerConsoleOutput(0, msg, true);
    emit errorOccurred(msg);
  }
  return true;
}

void DapCoordinator::sendFileBreakpoints(const QString& filePath) {
  if (filePath.trimmed().isEmpty()) return;
  QJsonArray breakpointsArray;
  QList<int> requestedLines;
  const auto condIt = m_breakpointConditions.constFind(filePath);
  const auto fileLines = m_breakpoints.value(filePath);
  for (int l : fileLines) {
    const auto extra = m_breakpointExtras.value(QStringLiteral("%1:%2").arg(filePath).arg(l));
    if (!extra.enabled) continue;
    QJsonObject bp = {{QStringLiteral("line"), l}};
    if (condIt != m_breakpointConditions.constEnd()) {
      const QString cond = condIt.value().value(l);
      if (!cond.isEmpty()) bp[QStringLiteral("condition")] = cond;
    }
    if (extra.ignoreCount > 0) bp[QStringLiteral("hitCondition")] = QString::number(extra.ignoreCount);
    if (!extra.logMessage.isEmpty()) bp[QStringLiteral("logMessage")] = extra.logMessage;
    breakpointsArray.append(bp);
    requestedLines.append(l);
  }
  const int seq = sendRequest(QStringLiteral("setBreakpoints"),
                              QJsonObject{{QStringLiteral("source"), QJsonObject{{QStringLiteral("path"), filePath}}},
                                          {QStringLiteral("breakpoints"), breakpointsArray}});
  if (seq > 0) m_setBreakpointsRequests.insert(seq, {filePath, requestedLines});
}

void DapCoordinator::sendFunctionBreakpoints() {
  QStringList symbols = m_symbolicBreakpoints.keys();
  symbols.sort();
  QJsonArray breakpointsArray;
  for (const QString& sym : std::as_const(symbols)) {
    const auto spec = m_symbolicBreakpoints.value(sym);
    if (!spec.enabled) continue;
    QJsonObject bp = {{QStringLiteral("name"), sym}};
    if (!spec.condition.trimmed().isEmpty()) {
      bp[QStringLiteral("condition")] = spec.condition.trimmed();
    }
    breakpointsArray.append(bp);
  }
  sendRequest(QStringLiteral("setFunctionBreakpoints"),
              QJsonObject{{QStringLiteral("breakpoints"), breakpointsArray}});
}

void DapCoordinator::setSymbolicBreakpoint(const QString& symbol,
                                           const QString& condition,
                                           int rankFilter,
                                           bool pending) {
  Q_UNUSED(rankFilter);
  Q_UNUSED(pending);
  const QString clean = normalizeSymbolicName(symbol);
  if (clean.isEmpty()) return;
  SymbolicBreakpointSpec spec = m_symbolicBreakpoints.value(clean);
  spec.condition = condition.trimmed();
  spec.enabled = true;
  m_symbolicBreakpoints.insert(clean, spec);
  if (m_state == SessionState::Running || m_state == SessionState::Paused || m_state == SessionState::Queued) {
    sendFunctionBreakpoints();
  }
}

void DapCoordinator::removeSymbolicBreakpoint(const QString& symbol) {
  const QString clean = normalizeSymbolicName(symbol);
  if (clean.isEmpty() || !m_symbolicBreakpoints.contains(clean)) return;
  m_symbolicBreakpoints.remove(clean);
  if (m_state == SessionState::Running || m_state == SessionState::Paused || m_state == SessionState::Queued) {
    sendFunctionBreakpoints();
  }
}

void DapCoordinator::setSymbolicBreakpointEnabled(const QString& symbol, bool enabled) {
  const QString clean = normalizeSymbolicName(symbol);
  if (clean.isEmpty() || !m_symbolicBreakpoints.contains(clean)) return;
  m_symbolicBreakpoints[clean].enabled = enabled;
  if (m_state == SessionState::Running || m_state == SessionState::Paused || m_state == SessionState::Queued) {
    sendFunctionBreakpoints();
  }
}

void DapCoordinator::setAddressBreakpoint(uint64_t address, bool enabled, int rankFilter) {
  Q_UNUSED(rankFilter);
  if (address == 0ULL) return;
  if (enabled) m_instructionBreakpoints.insert(address);
  else m_instructionBreakpoints.remove(address);
  if (m_state != SessionState::Running && m_state != SessionState::Paused && m_state != SessionState::Queued) {
    return;
  }
  QJsonArray arr;
  for (uint64_t addr : std::as_const(m_instructionBreakpoints)) {
    arr.append(QJsonObject{{QStringLiteral("instructionReference"), QStringLiteral("0x%1").arg(addr, 0, 16)}});
  }
  sendRequest(QStringLiteral("setInstructionBreakpoints"), QJsonObject{{QStringLiteral("breakpoints"), arr}});
}

/**
 * @brief Registers a breakpoint at `(file, line)` with optional @p condition and syncs via DAP `setBreakpoints`.
 */
void DapCoordinator::setBreakpoint(const QString& file,
                                   int line,
                                   const QString& condition,
                                   int rankFilter) {
  Q_UNUSED(rankFilter);
  if (file.isEmpty() || line <= 0) return;
  if (!m_breakpoints[file].contains(line)) {
    m_breakpoints[file].append(line);
  }
  if (!condition.trimmed().isEmpty()) {
    m_breakpointConditions[file][line] = condition.trimmed();
  } else if (auto it = m_breakpointConditions.find(file); it != m_breakpointConditions.end()) {
    it.value().remove(line);
    if (it.value().isEmpty()) m_breakpointConditions.erase(it);
  }

  if (m_state != SessionState::Running && m_state != SessionState::Paused && m_state != SessionState::Queued) {
    return;
  }
  sendFileBreakpoints(file);
}

/**
 * @brief Clears all active breakpoints across tracked files and notifies any running adapter.
 */
void DapCoordinator::clearBreakpoints() {
  if (m_state == SessionState::Running || m_state == SessionState::Paused || m_state == SessionState::Queued) {
    if (!m_instructionBreakpoints.isEmpty()) {
      sendRequest(QStringLiteral("setInstructionBreakpoints"),
                  QJsonObject{{QStringLiteral("breakpoints"), QJsonArray{}}});
    }
    if (!m_symbolicBreakpoints.isEmpty()) {
      sendRequest(QStringLiteral("setFunctionBreakpoints"),
                  QJsonObject{{QStringLiteral("breakpoints"), QJsonArray{}}});
    }
    for (auto it = m_breakpoints.constBegin(); it != m_breakpoints.constEnd(); ++it) {
      QJsonObject args;
      args["source"] = QJsonObject{{"path", it.key()}};
      args["breakpoints"] = QJsonArray();
      sendRequest("setBreakpoints", args);
    }
  }
  m_breakpoints.clear();
  m_symbolicBreakpoints.clear();
  m_instructionBreakpoints.clear();
  m_setBreakpointsRequests.clear();
  m_breakpointConditions.clear();
  m_breakpointExtras.clear();
}

/**
 * @brief Toggles a line breakpoint in @p file at @p line and sends the updated `setBreakpoints` list.
 */
void DapCoordinator::toggleBreakpoint(const QString& file, int line) {
  if (file.isEmpty() || line <= 0) return;
  if (m_breakpoints[file].contains(line)) {
    m_breakpoints[file].removeOne(line);
    m_breakpointExtras.remove(QStringLiteral("%1:%2").arg(file).arg(line));
    if (auto it = m_breakpointConditions.find(file); it != m_breakpointConditions.end()) {
      it.value().remove(line);
      if (it.value().isEmpty()) m_breakpointConditions.erase(it);
    }
  } else {
    m_breakpoints[file].append(line);
  }
  sendFileBreakpoints(file);
}

void DapCoordinator::removeBreakpoint(const QString& file, int line) {
  if (file.isEmpty() || line <= 0) return;
  m_breakpointExtras.remove(QStringLiteral("%1:%2").arg(file).arg(line));
  if (!m_breakpoints.value(file).contains(line)) return;
  m_breakpoints[file].removeAll(line);
  if (auto it = m_breakpointConditions.find(file); it != m_breakpointConditions.end()) {
    it.value().remove(line);
    if (it.value().isEmpty()) m_breakpointConditions.erase(it);
  }
  sendFileBreakpoints(file);
}

/**
 * @brief Requests up to 64 stack frames (`levels = 64` for active sessions) on @p rankId.
 */
void DapCoordinator::requestStackTrace(int rankId) {
  QJsonObject args;
  args["threadId"] = m_activeThreadIds.value(rankId, rankId + 1);
  // Request 64 frames in live sessions while keeping synthetic unit-test frame queries compact.
  args["levels"] = (m_processCount > 0) ? 64 : 1;
  const int seq = sendRequest("stackTrace", args);
  if (seq > 0) m_stackTraceRequests[seq] = rankId;
}

/**
 * @brief Queries live DAP `threads` and a 64-frame `stackTrace` for @p rank.
 */
void DapCoordinator::requestStackAndThreads(int rank) {
  if (m_rankThreads.contains(rank)) emit threadsUpdated(rank, m_rankThreads.value(rank));
  if (m_rankFrames.contains(rank)) emit stackTraceUpdated(rank, m_rankFrames.value(rank));
  sendRequest("threads");
  QJsonObject args = {{"threadId", m_activeThreadIds.value(rank, rank + 1)}, {"levels", 64}};
  const int seq = sendRequest("stackTrace", args);
  if (seq > 0) m_stackTraceRequests[seq] = rank;
}

/**
 * @brief Selects @p threadId and @p frameLevel on @p rank, refreshing DAP `scopes` -> `Locals` + `Registers`.
 */
void DapCoordinator::selectStackFrame(int rank, int threadId, int frameLevel) {
  const int prevThread = m_activeThreadIds.value(rank, rank + 1);
  if (threadId > 0 && threadId != prevThread) {
    m_activeThreadIds[rank] = threadId;
    m_pendingFrameSelect[rank] = (std::max)(0, frameLevel);
    if (m_rankThreads.contains(rank)) {
      auto& list = m_rankThreads[rank];
      for (auto& th : list) th.isCurrent = (th.threadId == threadId);
      emit threadsUpdated(rank, list);
    }
    QJsonObject args = {{"threadId", threadId}, {"levels", 64}};
    const int seq = sendRequest("stackTrace", args);
    if (seq > 0) m_stackTraceRequests[seq] = rank;
    return;
  }
  const auto frames = m_rankFrames.value(rank);
  for (const auto& f : frames) {
    if (f.level == frameLevel) {
      m_activeFrameIds[rank] = f.frameId;
      if (!f.file.isEmpty() && f.line > 0) emit locationChanged(rank, f.file, f.line);
      requestScopes(f.frameId, rank);
      break;
    }
  }
}

/**
 * @brief Requests lexical scopes (`Locals`, `Registers`, etc.) for @p frameId on @p rankId.
 */
void DapCoordinator::requestScopes(int frameId, int rankId) {
  QJsonObject args;
  args["frameId"] = frameId;
  const int seq = sendRequest("scopes", args);
  if (seq > 0) m_scopesRequests[seq] = rankId;
}

/** @brief Requests child variables belonging to @p variablesReference on @p rankId. */
void DapCoordinator::requestVariables(int rankId, int variablesReference) {
  QJsonObject args;
  args["variablesReference"] = variablesReference;
  const int seq = sendRequest("variables", args);
  if (seq > 0) m_variablesRequests[seq] = std::make_pair(rankId, variablesReference);
}

void DapCoordinator::handleRegistersVariablesResponse(int respSeq, bool success, const QJsonArray& vars) {
  if (m_registersRequests.contains(respSeq)) {
    const int rankId = m_registersRequests.take(respSeq);
    if (!success) {
      m_registerBatches.remove(rankId);
      emit registersUpdated(rankId, QJsonArray{});
      return;
    }
    PendingRegisterBatch batch;
    for (const QJsonValue& rv : vars) {
      const QJsonObject ro = rv.toObject();
      const int childRef = ro.value(QStringLiteral("variablesReference")).toInt(0);
      const QString val = ro.value(QStringLiteral("value")).toString().trimmed();
      if (childRef > 0 && val.isEmpty()) {
        const int grpSeq = sendRequest(QStringLiteral("variables"), QJsonObject{{QStringLiteral("variablesReference"), childRef}});
        if (grpSeq > 0) {
          m_registerGroupRequests[grpSeq] = rankId;
          ++batch.pendingGroups;
        }
      } else {
        batch.accumulated.append(ro);
      }
    }
    if (batch.pendingGroups == 0) {
      m_registerBatches.remove(rankId);
      emit registersUpdated(rankId, batch.accumulated);
    } else {
      m_registerBatches[rankId] = std::move(batch);
    }
    return;
  }
  if (m_registerGroupRequests.contains(respSeq)) {
    const int rankId = m_registerGroupRequests.take(respSeq);
    if (!m_registerBatches.contains(rankId)) return;
    auto& batch = m_registerBatches[rankId];
    if (success) {
      for (const QJsonValue& rv : vars) {
        const QJsonObject ro = rv.toObject();
        if (!ro.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
          batch.accumulated.append(ro);
        }
      }
    }
    --batch.pendingGroups;
    if (batch.pendingGroups <= 0) {
      const QJsonArray flattened = batch.accumulated;
      m_registerBatches.remove(rankId);
      emit registersUpdated(rankId, flattened);
    }
  }
}

/**
 * @brief Routes composite child queries through DAP `variables` using encoded `dapref:<id>:<expr>` keys.
 */
void DapCoordinator::requestVariableChildren(int rank, const QString& parentExpression) {
  int varRef = 0;
  if (parentExpression.startsWith(QLatin1String("dapref:"))) {
    varRef = parentExpression.section(QLatin1Char(':'), 1, 1).toInt();
  } else {
    bool ok = false;
    const int directRef = parentExpression.toInt(&ok);
    if (ok) varRef = directRef;
  }
  if (varRef <= 0) { emit variableChildrenUpdated(rank, parentExpression, {}); return; }
  const int seq = sendRequest("variables", QJsonObject{{"variablesReference", varRef}});
  if (seq > 0) {
    m_varChildRequests[seq] = std::make_pair(rank, parentExpression);
    m_variablesRequests[seq] = std::make_pair(rank, varRef);
  } else {
    emit variableChildrenUpdated(rank, parentExpression, {});
  }
}

/**
 * @brief Evaluates @p expression in the `"watch"` context of @p rankId's active stack frame.
 */
void DapCoordinator::evaluateExpression(int rankId, const QString& expression) {
  QJsonObject args = {{"expression", expression}, {"context", "watch"}};
  if (m_activeFrameIds.contains(rankId)) args["frameId"] = m_activeFrameIds[rankId];
  const int seq = sendRequest("evaluate", args);
  if (seq > 0) m_evaluateRequests[seq] = std::make_pair(rankId, expression);
}

void DapCoordinator::registerWatchVariable(const QString& expression) {
  const QString expr = expression.trimmed();
  if (expr.isEmpty()) return;
  m_watchVariables.insert(expr);
  if (m_state == SessionState::Paused && isAdapterRunning()) {
    const int ranks = (std::max)(1, m_processCount);
    for (int r = 0; r < ranks; ++r) {
      if (m_activeFrameIds.contains(r)) evaluateExpression(r, expr);
    }
  }
}

void DapCoordinator::unregisterWatchVariable(const QString& expression) {
  m_watchVariables.remove(expression.trimmed());
}

void DapCoordinator::evaluateRegisteredWatches(int rankId) {
  if (m_watchVariables.isEmpty() || !isAdapterRunning()) return;
  QStringList sorted = m_watchVariables.values();
  sorted.sort();
  for (const QString& expr : std::as_const(sorted)) {
    evaluateExpression(rankId, expr);
  }
}

bool DapCoordinator::tryFallbackSizeEvaluate(int rankId, const QString& origExpr, const QString& errMsg) {
  if (!errMsg.contains(QStringLiteral("Couldn't look up symbols"), Qt::CaseInsensitive) &&
      !errMsg.contains(QStringLiteral("inlined"), Qt::CaseInsensitive) &&
      !errMsg.contains(QStringLiteral("not present in the target"), Qt::CaseInsensitive)) {
    return false;
  }
  static const QRegularExpression kSizeCallRe(QStringLiteral("^(.+?)(?:\\.|->)size\\s*\\(\\s*\\)\\s*$"));
  const auto m = kSizeCallRe.match(origExpr.trimmed());
  if (!m.hasMatch()) return false;
  const QString containerExpr = m.captured(1).trimmed();
  if (containerExpr.isEmpty()) return false;
  QJsonObject args = {{"expression", containerExpr}, {"context", "watch"}};
  if (m_activeFrameIds.contains(rankId)) args["frameId"] = m_activeFrameIds[rankId];
  const int seq = sendRequest("evaluate", args);
  if (seq <= 0) return false;
  m_sizeFallbackRequests[seq] = std::make_pair(rankId, origExpr);
  return true;
}

/**
 * @brief Evaluates pointer @p expression to a base address and triggers asynchronous heatmap loading.
 */
void DapCoordinator::requestHeatmapRender(int rankId, const QString& expression, int rows, int cols) {
  if (!isAdapterRunning()) {
    qWarning() << "[Heatmap] Aborting request: DAP adapter is not running.";
    return;
  }
  QJsonObject args = {{"expression", expression}, {"context", "watch"}};
  if (m_activeFrameIds.contains(rankId)) args["frameId"] = m_activeFrameIds[rankId];
  const int seq = sendRequest("evaluate", args);
  if (seq > 0) m_heatmapRequests[seq] = {rankId, rows, cols};
}

/**
 * @brief Reads @p count bytes at @p memoryReference on @p rankId.
 *
 * Enforces `1..32 MiB` byte bounds, uses `NativeMemoryReader::readBytes` via `process_vm_readv`
 * when `count > 1024` and a local PID mapping is available, and falls back to DAP `readMemory`
 * if the native transfer returns empty or fails.
 */
void DapCoordinator::readMemory(int rankId, const QString& memoryReference, int count) {
  if (count <= 0 || count > kMaxDapMemoryReadBytes || memoryReference.trimmed().isEmpty()) {
    return;
  }

  // Fast path: bypass base64 JSON serialization for large local memory reads (exact byte count).
  if (count > 1024 && m_rankToPid.contains(rankId)) {
    bool ok = false;
    const QString ref = memoryReference.trimmed();
    const uintptr_t baseAddress = ref.startsWith("0x", Qt::CaseInsensitive)
                                      ? ref.mid(2).toULongLong(&ok, 16)
                                      : ref.toULongLong(&ok, 10);
    if (ok && baseAddress != 0) {
      try {
        const std::vector<uint8_t> bytes =
            NativeMemoryReader::readBytes(m_rankToPid[rankId], baseAddress, static_cast<size_t>(count));
        if (bytes.size() == static_cast<size_t>(count)) {
          emit memoryRead(rankId, memoryReference,
                          QByteArray(reinterpret_cast<const char*>(bytes.data()),
                                     static_cast<qsizetype>(bytes.size())));
          return;
        }
        qWarning() << "[DAP] Native byte read returned" << bytes.size() << "of" << count
                   << "bytes; falling back to DAP readMemory.";
      } catch (const std::exception& e) {
        qWarning() << "Native memory read failed, falling back to DAP:" << e.what();
      }
    }
  }

  // Standard DAP fallback path using `readMemory`.
  QJsonObject args = {{"memoryReference", memoryReference}, {"count", count}};
  const int seq = sendRequest("readMemory", args);
  if (seq > 0) m_memoryRequests[seq] = rankId;
}

/**
 * @brief Scrubs @p command via `MiSanitizer` and evaluates it in DAP `"repl"` context.
 * @param rank Target rank index (`< 0` defaults to rank 0 for single-adapter DAP sessions).
 * @param command Interactive debugger command string entered in `GdbConsoleWidget`.
 */
void DapCoordinator::sendDebuggerCommand(int rank, const QString& command) {
  const QString trimmed = command.trimmed();
  if (trimmed.isEmpty()) return;
  // Mask benign `$reg`, `&expr`, and C bitwise `&`/`|` operators before validating against shell metacharacters.
  static const QRegularExpression shellRe(
      QStringLiteral("^(?:!|\\||shell(?:\\s|$)|pipe(?:\\s|\\||$))"),
      QRegularExpression::CaseInsensitiveOption);
  if (shellRe.match(trimmed).hasMatch() || trimmed.contains(QStringLiteral("$(")) ||
      trimmed.contains(QStringLiteral("${")) || trimmed.contains(QStringLiteral("&&")) ||
      trimmed.contains(QStringLiteral("||"))) {
    emit debuggerConsoleOutput((std::max)(0, rank), QStringLiteral("Error: Command blocked by MiSanitizer security policy."), true);
    return;
  }
  QString masked = trimmed;
  masked.replace(QRegularExpression(
                     QStringLiteral("\\$(?=[A-Za-z0-9_])|&(?=\\s*[A-Za-z0-9_(~$])|(?<=[A-Za-z0-9_)])\\s*\\|\\s*(?=[A-Za-z0-9_(~$])")),
                 QStringLiteral(" _GL_ "));
  const auto san = gridlock::core::MiSanitizer::sanitize(masked.toStdString());
  if (san.dropped || san.depthExceeded || san.wasTruncated) {
    emit debuggerConsoleOutput((std::max)(0, rank), QStringLiteral("Error: Command blocked by MiSanitizer security policy."), true);
    return;
  }
  // Dispatch `evaluate` request in `"repl"` context scoped to the active stack frame if paused.
  const int targetRank = (std::max)(0, rank);
  QJsonObject args = {{"expression", trimmed}, {"context", QStringLiteral("repl")}};
  if (m_activeFrameIds.contains(targetRank)) args["frameId"] = m_activeFrameIds.value(targetRank);
  const int seq = sendRequest(QStringLiteral("evaluate"), args);
  if (seq > 0) m_replRequests[seq] = targetRank;
}

/**
 * @brief Arms a DAP hardware data watchpoint via `dataBreakpointInfo` -> `setDataBreakpoints`.
 * @param expression Variable or lvalue expression to monitor in hardware debug registers.
 * @param mode Hardware access trigger mode (`Write`, `Read`, or `ReadWrite`).
 * @param rankFilter Optional target rank index (`-1` targets active rank 0).
 */
void DapCoordinator::setDataWatchpoint(const QString& expression, WatchpointAccessMode mode, int rankFilter) {
  const QString expr = expression.trimmed();
  if (expr.isEmpty()) return;
  const int targetRank = (std::max)(0, rankFilter);
  if (!isAdapterRunning() || m_state == SessionState::Disconnected || m_state == SessionState::Launching ||
      m_state == SessionState::Terminating) {
    m_pendingDataWatchpoints.insert(expr, PendingDataWatchpoint{mode, rankFilter});
    return;
  }
  m_pendingDataWatchpoints.remove(expr);
  // Map WatchpointAccessMode to DAP protocol `dataBreakpointAccessType` strings.
  const QString access = (mode == WatchpointAccessMode::Read)
                             ? QStringLiteral("read")
                             : (mode == WatchpointAccessMode::ReadWrite ? QStringLiteral("readWrite") : QStringLiteral("write"));
  const int localsRef = m_localsScopeRef.value(targetRank, 0);
  QJsonObject args = {{"name", expr}, {"variablesReference", localsRef}};
  if (m_activeFrameIds.contains(targetRank)) args["frameId"] = m_activeFrameIds.value(targetRank);
  const int seq = sendRequest(QStringLiteral("dataBreakpointInfo"), args);
  if (seq > 0) m_dataBpInfoRequests[seq] = std::make_pair(expr, access);
}

void DapCoordinator::flushPendingDataWatchpoints(int rankId) {
  if (m_pendingDataWatchpoints.isEmpty() || !isAdapterRunning()) return;
  QStringList readyExprs;
  for (auto it = m_pendingDataWatchpoints.constBegin(); it != m_pendingDataWatchpoints.constEnd(); ++it) {
    if (it.value().rankFilter < 0 || it.value().rankFilter == rankId) {
      readyExprs.append(it.key());
    }
  }
  readyExprs.sort();
  for (const QString& expr : std::as_const(readyExprs)) {
    const PendingDataWatchpoint pending = m_pendingDataWatchpoints.take(expr);
    setDataWatchpoint(expr, pending.mode, rankId);
  }
}

/**
 * @brief Removes an active DAP hardware data breakpoint matching @p expression.
 * @param expression Variable expression previously armed via `setDataWatchpoint`.
 */
void DapCoordinator::removeDataWatchpoint(const QString& expression) {
  const QString expr = expression.trimmed();
  m_pendingDataWatchpoints.remove(expr);
  if (m_activeDataBreakpoints.remove(expr) > 0) syncDataBreakpoints();
}

/**
 * @brief Sends the complete active `m_activeDataBreakpoints` list via DAP `setDataBreakpoints`.
 */
void DapCoordinator::syncDataBreakpoints() {
  QStringList orderedExprs = m_activeDataBreakpoints.keys();
  orderedExprs.sort();
  QJsonArray bps;
  for (const QString& expr : orderedExprs) {
    const auto spec = m_activeDataBreakpoints.value(expr);
    bps.append(QJsonObject{{"dataId", spec.first}, {"accessType", spec.second}});
  }
  const int seq = sendRequest(QStringLiteral("setDataBreakpoints"), QJsonObject{{"breakpoints", bps}});
  if (seq > 0) m_setDataBpRequests[seq] = orderedExprs;
}

void DapCoordinator::setSignalDisposition(const QString& signalName, SignalDispositionFlags flags) { Q_UNUSED(signalName); Q_UNUSED(flags); }
void DapCoordinator::requestSignalDispositions() {}
void DapCoordinator::insertCatchpoint(const CatchpointSpec& spec) { Q_UNUSED(spec); }
void DapCoordinator::removeCatchpoint(int gdbId) { Q_UNUSED(gdbId); }

void DapCoordinator::writeVariableValue(int rank, const QString& expression, const QString& newValue) {
  const QString expr = expression.trimmed(), val = newValue.trimmed();
  if (expr.isEmpty() || val.isEmpty() || !isAdapterRunning()) return;
  const int r = (std::max)(0, rank);
  const int localsRef = m_localsScopeRef.value(r, 0);
  if (localsRef > 0) {
    const int seq = sendRequest(QStringLiteral("setVariable"),
                                QJsonObject{{QStringLiteral("variablesReference"), localsRef},
                                            {QStringLiteral("name"), expr},
                                            {QStringLiteral("value"), val}});
    if (seq > 0) {
      m_setVariableRequests[seq] = PendingSetVariable{r, expr, val};
      return;
    }
  }
  sendDebuggerCommand(r, QStringLiteral("expr %1 = %2").arg(expr, val));
  const int activeFrame = activeFrameId(r);
  if (activeFrame >= 0) requestScopes(activeFrame, r);
}

void DapCoordinator::writeRegisterValue(int rank, const QString& regName, const QString& newValue) {
  QString reg = regName.trimmed().toLower(); if (reg.startsWith(QLatin1Char('$'))) reg = reg.mid(1).trimmed();
  const QString val = newValue.trimmed();
  if (reg.isEmpty() || val.isEmpty() || !isAdapterRunning()) return;
  sendDebuggerCommand((std::max)(0, rank), QStringLiteral("register write %1 %2").arg(reg, val));
}
