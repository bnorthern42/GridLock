/// @file FakeBackendCoordinator.hpp
/// @brief Reusable in-memory fake `IBackendCoordinator` for deterministic, process-free tests.

#pragma once

#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QPoint>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/hpc/IBackendCoordinator.hpp"

namespace gridlock::testing {

/// @brief Deterministic in-memory `IBackendCoordinator` fake that never spawns GDB or LLDB.
///
/// Records every polymorphic control, breakpoint, attach, hover, FP trap, and command call
/// while exposing helper methods (`emitRankState`, `emitSessionState`, `emitLocals`, etc.)
/// to drive analyzers, models, docks, and MainWindow controllers purely via `IBackendCoordinator*`.
class FakeBackendCoordinator : public IBackendCoordinator {
  Q_OBJECT

 public:
  explicit FakeBackendCoordinator(
      int rankCount = 2,
      gridlock::core::execution::DebuggerBackendKind kind =
          gridlock::core::execution::DebuggerBackendKind::GdbMi3,
      QObject* parent = nullptr);
  ~FakeBackendCoordinator() override = default;

  // --- Recorded call structs ---
  struct BreakpointCall {
    QString file;
    int line = 0;
    bool isSet = true;
    QString condition;
    int rankFilter = -1;
  };
  struct HoverCall {
    int rankId = 0;
    QString expression;
    QPoint globalPos;
    int frameLevel = -1;
  };
  struct FpTrapCall {
    int rankId = 0;
    uint32_t trapMask = 0;
    int cpuArchHint = 0;
  };
  struct DebuggerCommandCall {
    int rank = -1;
    QString command;
  };

  // --- Configurable capabilities & test state ---
  void setEngineName(const QString& name) { m_engineName = name; }
  void setBackendKind(gridlock::core::execution::DebuggerBackendKind kind) { m_backendKind = kind; }
  void setSingleAdapter(bool single) { m_singleAdapter = single; }
  void setHoverSupported(bool supported) { m_supportsHover = supported; }
  void setNativeTimepointsSupported(bool supported) { m_supportsNativeTimepoints = supported; }
  void setRawMiSupported(bool supported) { m_supportsRawMi = supported; }
  void setRankCount(int count);
  void setRankState(int rankId, const gridlock::RankState& state);
  void setPmpiShmPrefix(const QString& prefix) { m_pmpiShmPrefix = prefix; }
  void setPthreadTraceFile(const QString& path) { m_pthreadTraceFile = path; }
  void setActiveCatchpoints(const QVector<CatchpointSpec>& cps) { m_catchpoints = cps; }
  void setCheckpointsForRank(int rank, const QVector<ProcessCheckpoint>& cps) {
    m_checkpoints[rank] = cps;
  }
  void setFakeHoverResponse(const QString& expression, const QString& result) {
    m_fakeHoverResults.insert(expression, result);
  }
  void setNextTraceExportContent(const QString& text) { m_traceExportContent = text; }

  // --- Signal emission helpers ---
  void emitRankState(int rankId, const gridlock::RankState& state);
  void emitSessionState(BackendSessionState state);
  void emitLocals(int rankId, const QJsonArray& locals);
  void emitConsoleOutput(int rankId, const QString& text);
  void emitConsoleCommand(int rankId, const QString& cmd);
  void emitPluginExpressionResult(int rank, int token, bool ok, const QString& resultOrError);
  void emitRankStoppedEvent(int rank,
                            int threadId,
                            const QString& reason,
                            const QString& file,
                            int line,
                            const QString& func,
                            uint64_t pc = 0);

  // --- IBackendCoordinator overrides ---
  void stepOver(int threadId) override { recordedStepOvers.append(threadId); }
  void stepInto(int threadId) override { recordedStepIntos.append(threadId); }
  void stepOut(int threadId) override { recordedStepOuts.append(threadId); }
  void stepInstruction(int threadId) override { recordedStepInstructions.append(threadId); }
  void continueExecution(int threadId) override;
  void pauseExecution(int threadId) override { recordedPauses.append(threadId); }
  void evaluateExpression(int rankId, const QString& expression) override;
  void terminateSession() override { stopAll(false); }
  void stopAll(bool silentShutdown = false) override;
  void readMemory(int rankId, const QString& memoryReference, int count) override;
  void launchParallelSession(const QString& binaryPath, int ranks) override;
  bool attachToProcess(qint64 pid) override;
  bool attachToProcesses(const QList<gridlock::ProcessEntry>& targets) override;
  bool attachToRemoteTargets(const QList<gridlock::RemoteTargetSpec>& targets) override;
  void setBreakpoint(const QString& file,
                     int line,
                     const QString& condition = QString(),
                     int rankFilter = -1) override;
  void removeBreakpoint(const QString& file, int line) override;
  void broadcastBreakpoint(const QString& file,
                           int line,
                           bool isSet,
                           const QString& condition = QString()) override;
  void insertBreakpoint(const QString& location) override { recordedInsertLocations.append(location); }
  void clearBreakpoints() override { recordedClearBreakpointsCount++; }

  QString activeEngineName() const override { return m_engineName; }
  gridlock::core::execution::DebuggerBackendKind backendKind() const override { return m_backendKind; }
  bool isSingleAdapterBackend() const override { return m_singleAdapter; }
  bool supportsHoverEvaluation() const override { return m_supportsHover; }
  bool supportsNativeTimepoints() const override { return m_supportsNativeTimepoints; }
  bool supportsRawMiProtocol() const override { return m_supportsRawMi; }
  gridlock::RankState getRankState(int rankId) const override;
  qint64 pidForRank(int rank) const override { return m_rankPids.value(rank, 0); }
  QString currentBinaryPath() const override { return m_binaryPath; }
  int processCount() const override { return m_rankCount; }
  QString activePmpiShmPrefix() const override { return m_pmpiShmPrefix; }
  QString activePthreadTraceFile() const override { return m_pthreadTraceFile; }

  void requestStackAndThreads(int rank) override { recordedStackRequests.append(rank); }
  void requestDisassemblyFallback(int rankId) override { recordedDisasmRequests.append(rankId); }
  void requestHoverEvaluation(int rankId,
                              const QString& expression,
                              QPoint globalPos,
                              int frameLevel = -1) override;
  void registerWatchVariable(const QString& varName) override { recordedWatchVars.append(varName); }
  void requestFrameLocals(int rankId) override { recordedLocalRequests.append(rankId); }
  void sendDebuggerCommand(int rank, const QString& command) override;
  bool applyFloatingPointTrapMask(int rankId,
                                  uint32_t trapMask,
                                  int cpuArchHint = 0,
                                  QString* outStatusMessage = nullptr) override;
  QVector<CatchpointSpec> activeCatchpoints() const override { return m_catchpoints; }
  QVector<ProcessCheckpoint> checkpointsForRank(int rank) const override {
    return m_checkpoints.value(rank);
  }
  bool exportSanitizedMiTraceToFile(const QString& filePath, QString* outError = nullptr) const override;
  int allocatePluginMiToken() noexcept override { return m_nextPluginToken++; }
  int requestPluginExpressionEval(int rank, const QString& expr, int* outToken = nullptr) override;
  void sendRawMiCommand(int rankId, const QString& cmd) override;

  // --- Recorded call logs for assertions ---
  QVector<int> recordedStepOvers;
  QVector<int> recordedStepIntos;
  QVector<int> recordedStepOuts;
  QVector<int> recordedStepInstructions;
  QVector<int> recordedContinueResolvedRanks;
  QVector<int> recordedPauses;
  QVector<int> recordedStackRequests;
  QVector<int> recordedDisasmRequests;
  QVector<int> recordedLocalRequests;
  QVector<BreakpointCall> recordedBreakpoints;
  QStringList recordedInsertLocations;
  QStringList recordedWatchVars;
  QVector<HoverCall> recordedHoverCalls;
  QVector<FpTrapCall> recordedFpTraps;
  QVector<DebuggerCommandCall> recordedDebuggerCommands;
  QVector<DebuggerCommandCall> recordedRawMiCommands;
  QVector<DebuggerCommandCall> recordedPluginEvals;
  QList<qint64> recordedAttachedPids;
  QList<gridlock::ProcessEntry> recordedAttachedProcesses;
  QList<gridlock::RemoteTargetSpec> recordedAttachedRemotes;
  int recordedStopAllCount = 0;
  bool lastStopAllTerminatedRemoteStub = false;
  int recordedClearBreakpointsCount = 0;

 private:
  QString m_engineName = QStringLiteral("fake-backend");
  gridlock::core::execution::DebuggerBackendKind m_backendKind =
      gridlock::core::execution::DebuggerBackendKind::GdbMi3;
  bool m_singleAdapter = false;
  bool m_supportsHover = true;
  bool m_supportsNativeTimepoints = true;
  bool m_supportsRawMi = false;
  int m_rankCount = 2;
  int m_nextPluginToken = 500000;
  QString m_binaryPath;
  QString m_pmpiShmPrefix;
  QString m_pthreadTraceFile;
  QString m_traceExportContent = QStringLiteral("# Fake sanitized trace\n");
  QHash<int, gridlock::RankState> m_rankStates;
  QHash<int, qint64> m_rankPids;
  QVector<CatchpointSpec> m_catchpoints;
  QHash<int, QVector<ProcessCheckpoint>> m_checkpoints;
  QHash<QString, QString> m_fakeHoverResults;
};

}  // namespace gridlock::testing
