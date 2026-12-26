/**
 * @file FakeBackendCoordinator.cpp
 * @brief Implementation of the process-free `FakeBackendCoordinator` test double.
 */

#include "FakeBackendCoordinator.hpp"

#include <QFile>

namespace gridlock::testing {

FakeBackendCoordinator::FakeBackendCoordinator(
    int rankCount,
    gridlock::core::execution::DebuggerBackendKind kind,
    QObject* parent)
    : IBackendCoordinator(parent),
      m_backendKind(kind),
      m_singleAdapter(kind == gridlock::core::execution::DebuggerBackendKind::LldbDap) {
  setRankCount(rankCount);
}

void FakeBackendCoordinator::setRankCount(int count) {
  m_rankCount = (std::max)(0, count);
  for (int r = 0; r < m_rankCount; ++r) {
    if (!m_rankStates.contains(r)) {
      gridlock::RankState st{};
      st.rankId = r;
      st.currentState = gridlock::RankExecutionState::Stopped;
      m_rankStates.insert(r, st);
    }
    if (!m_rankPids.contains(r)) {
      m_rankPids.insert(r, 10000 + r);
    }
  }
}

void FakeBackendCoordinator::setRankState(int rankId, const gridlock::RankState& state) {
  m_rankStates.insert(rankId, state);
}

void FakeBackendCoordinator::emitRankState(int rankId, const gridlock::RankState& state) {
  m_rankStates.insert(rankId, state);
  emit rankStateChanged(rankId, state);
}

void FakeBackendCoordinator::emitSessionState(BackendSessionState state) {
  emit sessionStateChanged(state);
}

void FakeBackendCoordinator::emitLocals(int rankId, const QJsonArray& locals) {
  emit localsUpdated(rankId, locals);
}

void FakeBackendCoordinator::emitConsoleOutput(int rankId, const QString& text) {
  emit consoleOutputReceived(rankId, text);
}

void FakeBackendCoordinator::emitConsoleCommand(int rankId, const QString& cmd) {
  emit consoleCommandSent(rankId, cmd);
}

void FakeBackendCoordinator::emitPluginExpressionResult(int rank,
                                                        int token,
                                                        bool ok,
                                                        const QString& resultOrError) {
  emit pluginExpressionReady(rank, token, ok, resultOrError);
}

void FakeBackendCoordinator::emitRankStoppedEvent(int rank,
                                                  int threadId,
                                                  const QString& reason,
                                                  const QString& file,
                                                  int line,
                                                  const QString& func,
                                                  uint64_t pc) {
  auto st = getRankState(rank);
  st.rankId = rank;
  st.currentState = gridlock::RankExecutionState::Stopped;
  st.currentFile = file;
  st.currentLine = line;
  st.currentFunction = func;
  m_rankStates.insert(rank, st);
  emit rankStopped(rank, threadId, reason, file, line, func, pc);
  emit rankStateChanged(rank, st);
}

void FakeBackendCoordinator::continueExecution(int threadId) {
  const int resolved = (threadId > 0) ? (threadId - 1) : scopedContinueRank();
  recordedContinueResolvedRanks.append(resolved);
}

void FakeBackendCoordinator::evaluateExpression(int rankId, const QString& expression) {
  recordedDebuggerCommands.append({rankId, QStringLiteral("eval:") + expression});
  emit expressionEvaluated(rankId, expression, QStringLiteral("fake_value"));
}

void FakeBackendCoordinator::stopAll(bool silentShutdown) {
  ++recordedStopAllCount;
  lastStopAllTerminatedRemoteStub = consumeTerminateRemoteTargetOnStop();
  if (!silentShutdown) {
    emit sessionStateChanged(BackendSessionState::Disconnected);
  }
}

void FakeBackendCoordinator::readMemory(int rankId, const QString& memoryReference, int count) {
  Q_UNUSED(count);
  emit memoryRead(rankId, memoryReference, QByteArray());
}

void FakeBackendCoordinator::launchParallelSession(const QString& binaryPath, int ranks) {
  m_binaryPath = binaryPath;
  setRankCount(ranks);
  emit sessionStateChanged(BackendSessionState::Running);
}

bool FakeBackendCoordinator::attachToProcess(qint64 pid) {
  if (pid <= 0) return false;
  recordedAttachedPids.append(pid);
  m_rankPids.insert(0, pid);
  if (m_rankCount < 1) setRankCount(1);
  return true;
}

bool FakeBackendCoordinator::attachToProcesses(const QList<gridlock::ProcessEntry>& targets) {
  if (targets.isEmpty()) return false;
  recordedAttachedProcesses = targets;
  setRankCount(targets.size());
  for (int i = 0; i < targets.size(); ++i) {
    m_rankPids.insert(i, static_cast<qint64>(targets[i].pid));
  }
  return true;
}

bool FakeBackendCoordinator::attachToRemoteTargets(const QList<gridlock::RemoteTargetSpec>& targets) {
  if (targets.isEmpty()) return false;
  recordedAttachedRemotes = targets;
  setRankCount(targets.size());
  return true;
}

void FakeBackendCoordinator::setBreakpoint(const QString& file,
                                           int line,
                                           const QString& condition,
                                           int rankFilter) {
  recordedBreakpoints.append({file, line, true, condition, rankFilter});
}

void FakeBackendCoordinator::removeBreakpoint(const QString& file, int line) {
  recordedBreakpoints.append({file, line, false, QString(), -1});
}

void FakeBackendCoordinator::broadcastBreakpoint(const QString& file,
                                                 int line,
                                                 bool isSet,
                                                 const QString& condition) {
  const int rf = consumePendingBreakpointRankFilter(file, line);
  if (isSet) {
    setBreakpoint(file, line, condition, rf);
  } else {
    removeBreakpoint(file, line);
  }
}

gridlock::RankState FakeBackendCoordinator::getRankState(int rankId) const {
  if (m_rankStates.contains(rankId)) return m_rankStates.value(rankId);
  gridlock::RankState st{};
  st.rankId = rankId;
  st.currentState = gridlock::RankExecutionState::Offline;
  return st;
}

void FakeBackendCoordinator::requestHoverEvaluation(int rankId,
                                                    const QString& expression,
                                                    QPoint globalPos,
                                                    int frameLevel) {
  recordedHoverCalls.append({rankId, expression, globalPos, frameLevel});
  if (!m_supportsHover) {
    emit hoverEvaluationUnavailable(expression, QStringLiteral("Hover disabled in fake"), globalPos);
    return;
  }
  if (m_fakeHoverResults.contains(expression)) {
    emit hoverEvaluationComplete(expression, m_fakeHoverResults.value(expression), globalPos);
  } else {
    emit hoverEvaluationUnavailable(expression, QStringLiteral("Symbol not found in fake"), globalPos);
  }
}

void FakeBackendCoordinator::sendDebuggerCommand(int rank, const QString& command) {
  recordedDebuggerCommands.append({rank, command});
}

bool FakeBackendCoordinator::applyFloatingPointTrapMask(int rankId,
                                                        uint32_t trapMask,
                                                        int cpuArchHint,
                                                        QString* outStatusMessage) {
  recordedFpTraps.append({rankId, trapMask, cpuArchHint});
  if (outStatusMessage) {
    *outStatusMessage = QStringLiteral("Fake FP Traps (Rank %1): mask=0x%2")
                            .arg((std::max)(0, rankId))
                            .arg(trapMask, 0, 16);
  }
  return true;
}

bool FakeBackendCoordinator::exportSanitizedMiTraceToFile(const QString& filePath,
                                                          QString* outError) const {
  QFile f(filePath);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (outError) *outError = f.errorString();
    return false;
  }
  const QByteArray bytes = m_traceExportContent.toUtf8();
  if (f.write(bytes) != bytes.size()) {
    if (outError) *outError = f.errorString();
    return false;
  }
  return true;
}

int FakeBackendCoordinator::requestPluginExpressionEval(int rank,
                                                        const QString& expr,
                                                        int* outToken) {
  const int tok = allocatePluginMiToken();
  if (outToken) *outToken = tok;
  recordedPluginEvals.append({rank, expr});
  return tok;
}

void FakeBackendCoordinator::sendRawMiCommand(int rankId, const QString& cmd) {
  recordedRawMiCommands.append({rankId, cmd});
}

}  // namespace gridlock::testing
