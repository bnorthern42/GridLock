/// @file IBackendCoordinator.hpp
/// @brief Abstract base interface for parallel debugger backend coordinators (`GDB/MI3` and `LLDB-DAP`).

#pragma once

#include <sys/types.h>

#include <algorithm>
#include <cstdint>
#include <functional>

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QProcessEnvironment>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVector>

#include "../../RankState.hpp"
#include "BackendCoordinatorTypes.hpp"
#include "gdb/LanguageExpressionHelper.hpp"
#include "system/ProcessScanner.hpp"
#include "system/RemoteTargetConfig.hpp"

/// @brief Polymorphic Qt interface for multi-rank debugger session engines (`GDB/MI3` and `LLDB-DAP`).
/// @par Threading & Rank Indexing
/// Coordinators live on the Qt GUI thread. Conventionally, 1-based `threadId` execution methods
/// map MPI rank `r` to `r + 1` (with `<= 0` targeting all active ranks), while rank-oriented APIs
/// take zero-based `rankId` (`< 0` for all ranks). Subclasses (`GdbRankCoordinator`, `DapCoordinator`)
/// implement the backend-specific wire protocol and advertise capability gaps via `BackendCapabilities`.
class IBackendCoordinator : public QObject {
  Q_OBJECT

 public:
  explicit IBackendCoordinator(QObject* parent = nullptr) : QObject(parent) {}
  ~IBackendCoordinator() override = default;

  // --- Execution control ---

  virtual void stepOver(int threadId) = 0;
  virtual void stepInto(int threadId) = 0;
  virtual void stepOut(int threadId) { Q_UNUSED(threadId); }
  virtual void stepInstruction(int threadId) = 0;
  virtual void nextInstruction(int rank = -1) { Q_UNUSED(rank); }
  virtual void runToCursor(const QString& filePath, int line, int rank = -1) {
    Q_UNUSED(filePath); Q_UNUSED(line); Q_UNUSED(rank);
  }
  virtual void runToAddress(uint64_t address, int rank = -1) {
    Q_UNUSED(address); Q_UNUSED(rank);
  }
  virtual void jumpToLocation(const QString& filePath, int line, int rank = -1) {
    Q_UNUSED(filePath); Q_UNUSED(line); Q_UNUSED(rank);
  }
  virtual void jumpToAddress(uint64_t address, int rank = -1) {
    Q_UNUSED(address); Q_UNUSED(rank);
  }
  virtual void forceEarlyReturn(const QString& returnExpr = QString(), int rank = -1) {
    Q_UNUSED(returnExpr); Q_UNUSED(rank);
  }
  virtual void continueExecution(int threadId) = 0;
  virtual void continueRank(int rankId) {
    if (rankId < 0) continueExecution(-1);
    else continueExecution(rankId + 1);
  }
  virtual void pauseExecution(int threadId) = 0;
  virtual void pauseRank(int rankId) { if (rankId < 0) haltAll(); else pauseExecution(rankId + 1); }
  virtual void haltAll() { pauseExecution(-1); }

  /// @brief Sets the focused continue scope rank (`< 0` = all ranks, `>= 0` = specific rank).
  virtual void setScopedContinueRank(int rankId) { m_scopedContinueRank = rankId; }
  /// @brief Returns the configured scoped continue rank (`-1` = all ranks).
  [[nodiscard]] int scopedContinueRank() const noexcept { return m_scopedContinueRank; }

  // --- Reverse execution ---

  virtual void setReverseRecordingEnabled(int rank, bool enabled) {
    if (enabled) m_reverseRecordingRanks.insert((std::max)(0, rank));
    else m_reverseRecordingRanks.remove((std::max)(0, rank));
  }
  virtual bool isReverseRecordingEnabled(int rank) const {
    return m_reverseRecordingRanks.contains((std::max)(0, rank));
  }
  virtual void reverseContinue(int rank) { Q_UNUSED(rank); }
  virtual void reverseStepOver(int rank) { Q_UNUSED(rank); }
  virtual void reverseStepInto(int rank) { Q_UNUSED(rank); }
  virtual void reverseStepInstruction(int rank) { Q_UNUSED(rank); }

  // --- Session lifecycle & target context ---

  virtual void evaluateExpression(int rankId, const QString& expression) = 0;
  virtual void terminateSession() = 0;
  virtual void stopAll(bool silentShutdown = false) {
    Q_UNUSED(silentShutdown);
    terminateSession();
  }
  /// @brief Requests that stopping the next remote attach session also terminates the remote stub.
  virtual void setTerminateRemoteTargetOnStop(bool terminate) {
    m_terminateRemoteTargetOnStop = terminate;
  }
  [[nodiscard]] bool terminateRemoteTargetOnStop() const noexcept {
    return m_terminateRemoteTargetOnStop;
  }
  virtual void readMemory(int rankId, const QString& memoryReference, int count) = 0;
  virtual void launchParallelSession(const QString& binaryPath, int ranks) = 0;
  virtual void launchParallelSession(const QString& binaryPath,
                                     int ranks,
                                     const QString& mpiArgs) {
    Q_UNUSED(mpiArgs);
    launchParallelSession(binaryPath, ranks);
  }

  /// @brief Optional pre-launch callback invoked before spawning inferior/debugger processes.
  using LaunchHookCallback = std::function<void(const QString& targetPath,
                                                const QString& workingDir,
                                                int32_t rankCount,
                                                uint32_t launchFlags,
                                                QProcessEnvironment& env,
                                                QStringList& wrapperArgs,
                                                QStringList& targetArgs)>;
  /// @brief Installs an optional pre-launch hook callback used by Plugin ABI v2.1 `register_launch_hook`.
  virtual void setLaunchHookCallback(LaunchHookCallback cb) { Q_UNUSED(cb); }

  /// @brief Stores typed inferior CLI arguments, working directory, and optional environment overrides.
  virtual void setTargetExecutionContext(const TargetExecutionContext& context) {
    m_targetExecContext = context;
  }
  /// @brief Convenience overload storing inferior CLI `targetArgs` and `workingDir`.
  virtual void setTargetExecutionContext(const QString& targetArgs, const QString& workingDir) {
    m_targetExecContext.targetArgs = targetArgs;
    m_targetExecContext.workingDir = workingDir;
  }
  [[nodiscard]] const TargetExecutionContext& targetExecutionContext() const noexcept {
    return m_targetExecContext;
  }
  [[nodiscard]] QString targetArguments() const { return m_targetExecContext.targetArgs; }
  [[nodiscard]] QString workingDirectory() const { return m_targetExecContext.workingDir; }

  /// @brief Attaches to one or more discovered local processes.
  virtual bool attachToProcesses(const QList<gridlock::ProcessEntry>& targets) {
    if (targets.isEmpty()) return false;
    return attachToProcess(static_cast<qint64>(targets.first().pid));
  }
  /// @brief Connects to one or more remote `gdbserver` / remote debug endpoints.
  virtual bool attachToRemoteTargets(const QList<gridlock::RemoteTargetSpec>& targets) {
    Q_UNUSED(targets);
    return false;
  }

  // --- Breakpoints ---

  struct BreakpointExtraOptions {
    QString logMessage;
    QStringList commands;
    int ignoreCount = 0;
    bool enabled = true;
    bool temporary = false;
  };

  struct BreakpointSpec {
    QString file;
    QString condition;
    QString logMessage;
    QStringList commands;
    QString regexPattern;
    QString symbol;
    int line = 0;
    int rankFilter = -1;
    int ignoreCount = 0;
    int gdbId = -1;
    bool enabled = true;
    bool temporary = false;
    bool pending = true;
  };

  virtual void setBreakpoint(const QString& file,
                             int line,
                             const QString& condition = QString(),
                             int rankFilter = -1) = 0;
  virtual void setBreakpointForRanks(const QString& file,
                                     int line,
                                     const QString& condition,
                                     const QVector<int>& rankTargets) {
    if (rankTargets.isEmpty()) return;
    if (rankTargets.contains(-1)) {
      setBreakpoint(file, line, condition, -1);
      return;
    }
    for (int rf : rankTargets) setBreakpoint(file, line, condition, rf);
  }
  virtual void removeBreakpoint(const QString& file, int line) {
    Q_UNUSED(file);
    Q_UNUSED(line);
  }
  /// @brief Sets or removes `file:line` across ranks (honoring any staged rank filter on set).
  virtual void broadcastBreakpoint(const QString& file,
                                   int line,
                                   bool isSet,
                                   const QString& condition = QString()) {
    const int rf = consumePendingBreakpointRankFilter(file, line);
    if (isSet) setBreakpoint(file, line, condition, rf);
    else removeBreakpoint(file, line);
  }
  /// @brief Inserts a breakpoint from a raw `"file:line"` or symbol `location` string.
  virtual void insertBreakpoint(const QString& location) {
    const QString trimmed = location.trimmed();
    if (trimmed.isEmpty()) return;
    const int colon = trimmed.lastIndexOf(QLatin1Char(':'));
    if (colon > 0 && colon + 1 < trimmed.size()) {
      bool ok = false;
      const int ln = trimmed.mid(colon + 1).toInt(&ok);
      if (ok && ln > 0) {
        setBreakpoint(trimmed.left(colon), ln);
        return;
      }
    }
    setSymbolicBreakpoint(trimmed);
  }
  /// @brief Stages a one-shot rank filter hint paired with the next `broadcastBreakpoint(file, line, true)`.
  virtual void setPendingBreakpointRankFilter(const QString& file, int line, int rankFilter) {
    m_pendingBpRankKey = QStringLiteral("%1:%2").arg(file).arg(line);
    m_pendingBpRankVal = (rankFilter < 0) ? -1 : rankFilter;
  }
  virtual void configureBreakpointOptions(const QString& file, int line, int ignoreCount, const QString& logMessage) {
    auto& opts = m_breakpointExtras[QStringLiteral("%1:%2").arg(file).arg(line)];
    opts.ignoreCount = (std::max)(0, ignoreCount);
    opts.logMessage = logMessage.trimmed();
  }
  virtual void setBreakpointEnabled(const QString& filePath, int line, bool enabled) {
    m_breakpointExtras[QStringLiteral("%1:%2").arg(filePath).arg(line)].enabled = enabled;
  }
  virtual void insertTemporaryBreakpoint(const QString& filePath,
                                         int line,
                                         const QString& condition = QString(),
                                         int targetRank = -1) {
    Q_UNUSED(condition); Q_UNUSED(targetRank);
    m_breakpointExtras[QStringLiteral("%1:%2").arg(filePath).arg(line)].temporary = true;
  }
  virtual void insertRegexBreakpoint(const QString& regexPattern) { Q_UNUSED(regexPattern); }
  [[nodiscard]] static QString normalizeSymbolicName(const QString& rawSymbol) {
    QString s = rawSymbol.trimmed();
    while (s.startsWith(QLatin1String("[fn]"), Qt::CaseInsensitive)) {
      const QString rest = s.mid(4);
      if (!rest.isEmpty() && !rest.at(0).isSpace()) break;
      s = rest.trimmed();
    }
    return s;
  }
  virtual void setSymbolicBreakpoint(const QString& symbol,
                                     const QString& condition = QString(),
                                     int rankFilter = -1,
                                     bool pending = true) {
    Q_UNUSED(symbol); Q_UNUSED(condition); Q_UNUSED(rankFilter); Q_UNUSED(pending);
  }
  virtual void setSymbolicBreakpointForRanks(const QString& symbol,
                                             const QString& condition,
                                             const QVector<int>& rankTargets,
                                             bool pending = true) {
    if (rankTargets.isEmpty()) return;
    if (rankTargets.contains(-1)) {
      setSymbolicBreakpoint(symbol, condition, -1, pending);
      return;
    }
    for (int rf : rankTargets) setSymbolicBreakpoint(symbol, condition, rf, pending);
  }
  virtual void removeSymbolicBreakpoint(const QString& symbol) { Q_UNUSED(symbol); }
  virtual void setSymbolicBreakpointEnabled(const QString& symbol, bool enabled) {
    Q_UNUSED(symbol); Q_UNUSED(enabled);
  }
  [[nodiscard]] virtual bool hasSymbolicBreakpoint(const QString& symbol) const {
    Q_UNUSED(symbol);
    return false;
  }
  virtual void setBreakpointCommands(const QString& filePath, int line, const QStringList& commands) {
    m_breakpointExtras[QStringLiteral("%1:%2").arg(filePath).arg(line)].commands = commands;
  }
  BreakpointExtraOptions breakpointExtraOptions(const QString& filePath, int line) const {
    return m_breakpointExtras.value(QStringLiteral("%1:%2").arg(filePath).arg(line));
  }
  virtual void setAddressBreakpoint(uint64_t address, bool enabled, int rankFilter = -1) {
    Q_UNUSED(address); Q_UNUSED(enabled); Q_UNUSED(rankFilter);
  }
  virtual void clearBreakpoints() = 0;

  // --- Engine identity, capabilities & state snapshots ---

  virtual QString activeEngineName() const = 0;
  [[nodiscard]] virtual gridlock::core::execution::DebuggerBackendKind backendKind() const {
    return activeEngineName().contains(QStringLiteral("dap"), Qt::CaseInsensitive)
               ? gridlock::core::execution::DebuggerBackendKind::LldbDap
               : gridlock::core::execution::DebuggerBackendKind::GdbMi3;
  }
  [[nodiscard]] virtual bool isSingleAdapterBackend() const {
    return backendKind() == gridlock::core::execution::DebuggerBackendKind::LldbDap;
  }
  [[nodiscard]] virtual bool supportsHoverEvaluation() const { return false; }
  [[nodiscard]] virtual bool supportsNativeTimepoints() const { return false; }
  [[nodiscard]] virtual bool supportsRawMiProtocol() const { return false; }
  [[nodiscard]] virtual gridlock::RankState getRankState(int rankId) const {
    Q_UNUSED(rankId);
    gridlock::RankState st{};
    st.currentState = gridlock::RankExecutionState::Offline;
    return st;
  }
  virtual qint64 pidForRank(int rank) const = 0;
  virtual bool attachToProcess(qint64 pid) = 0;
  virtual QString currentBinaryPath() const = 0;
  virtual int processCount() const = 0;
  [[nodiscard]] virtual QString activePmpiShmPrefix() const { return {}; }
  [[nodiscard]] virtual QString activePthreadTraceFile() const { return {}; }

  // --- Inspection, variables, hover, disassembly & diagnostics ---

  virtual void requestStackAndThreads(int rank) { Q_UNUSED(rank); }
  virtual void requestDisassemblyFallback(int rankId) { Q_UNUSED(rankId); }
  virtual void requestHoverEvaluation(int rankId,
                                      const QString& expression,
                                      QPoint globalPos,
                                      int frameLevel = -1) {
    Q_UNUSED(rankId); Q_UNUSED(frameLevel);
    emit hoverEvaluationUnavailable(expression,
                                    QStringLiteral("Hover evaluation is unavailable for this debugger backend."),
                                    globalPos);
  }
  virtual void registerWatchVariable(const QString& varName) { Q_UNUSED(varName); }
  virtual void unregisterWatchVariable(const QString& varName) { Q_UNUSED(varName); }
  virtual void requestFrameLocals(int rankId) { Q_UNUSED(rankId); }
  virtual void requestVariablesForReference(int rankId, int variablesReference) {
    Q_UNUSED(rankId); Q_UNUSED(variablesReference);
  }
  virtual void createVariableObject(int rankId, const QString& varobjName, const QString& expression) {
    Q_UNUSED(rankId); Q_UNUSED(varobjName); Q_UNUSED(expression);
  }
  virtual void listVariableObjectChildren(int rankId, const QString& varobjName) {
    Q_UNUSED(rankId); Q_UNUSED(varobjName);
  }
  virtual void deleteVariableObject(int rankId, const QString& varobjName) {
    Q_UNUSED(rankId); Q_UNUSED(varobjName);
  }
  virtual void evaluateTokenizedAddress(int rankId, int token, const QString& symbolName) {
    Q_UNUSED(rankId); Q_UNUSED(token); Q_UNUSED(symbolName);
  }
  virtual void selectStackFrame(int rank, int threadId, int frameLevel) {
    Q_UNUSED(rank); Q_UNUSED(threadId); Q_UNUSED(frameLevel);
  }

  enum class WatchpointAccessMode {
    Write = 0,
    Read = 1,
    ReadWrite = 2
  };

  Q_INVOKABLE virtual void sendDebuggerCommand(int rank, const QString& command) {
    Q_UNUSED(rank); Q_UNUSED(command);
  }
  virtual void writeVariableValue(int rank, const QString& expression, const QString& newValue) {
    Q_UNUSED(rank); Q_UNUSED(expression); Q_UNUSED(newValue);
  }
  virtual void writeRegisterValue(int rank, const QString& regName, const QString& newValue) {
    Q_UNUSED(rank); Q_UNUSED(regName); Q_UNUSED(newValue);
  }
  /// @brief Arms or clears hardware floating-point exception traps on `rankId`.
  /// @returns True when supported and dispatched; false with an actionable status message otherwise.
  virtual bool applyFloatingPointTrapMask(int rankId,
                                          uint32_t trapMask,
                                          int cpuArchHint = 0,
                                          QString* outStatusMessage = nullptr) {
    Q_UNUSED(trapMask); Q_UNUSED(cpuArchHint);
    if (outStatusMessage) {
      *outStatusMessage = QStringLiteral("FP Traps (Rank %1): only supported under GDB/MI3 (unsupported on %2)")
                              .arg((std::max)(0, rankId))
                              .arg(activeEngineName());
    }
    return false;
  }
  virtual void setDataWatchpoint(const QString& expression,
                                 WatchpointAccessMode mode,
                                 int rankFilter = -1) {
    Q_UNUSED(expression); Q_UNUSED(mode); Q_UNUSED(rankFilter);
  }
  Q_INVOKABLE void setDataWatchpoint(const QString& expression,
                                     int mode,
                                     int rankFilter = -1) {
    const WatchpointAccessMode parsedMode =
        (mode == 1)   ? WatchpointAccessMode::Read
        : (mode == 2) ? WatchpointAccessMode::ReadWrite
                      : WatchpointAccessMode::Write;
    setDataWatchpoint(expression, parsedMode, rankFilter);
  }
  Q_INVOKABLE virtual void removeDataWatchpoint(const QString& expression) {
    Q_UNUSED(expression);
  }
  virtual void requestVariableChildren(int rank, const QString& parentExpression) {
    Q_UNUSED(rank); Q_UNUSED(parentExpression);
  }
  virtual QString lastLaunchCommandSummary() const { return {}; }
  virtual void setSignalDisposition(const QString& signalName,
                                    SignalDispositionFlags flags) {
    Q_UNUSED(signalName); Q_UNUSED(flags);
  }
  virtual void requestSignalDispositions() {}
  virtual void insertCatchpoint(const CatchpointSpec& spec) { Q_UNUSED(spec); }
  virtual void removeCatchpoint(int gdbId) { Q_UNUSED(gdbId); }
  [[nodiscard]] virtual QVector<CatchpointSpec> activeCatchpoints() const { return {}; }
  virtual void requestConsoleCompletions(const QString& prefix) { Q_UNUSED(prefix); }
  /// @brief Requests toggling debugger-side CLI styling (e.g. GDB `set style enabled on/off`) without raising errors if unsupported.
  virtual void setConsoleStyleEnabled(bool enabled) { Q_UNUSED(enabled); }
  virtual void createCheckpoint(int rank, const QString& note = QString()) { Q_UNUSED(rank); Q_UNUSED(note); }
  virtual void restoreCheckpoint(int rank, int checkpointId) { Q_UNUSED(rank); Q_UNUSED(checkpointId); }
  virtual void deleteCheckpoint(int rank, int checkpointId) { Q_UNUSED(rank); Q_UNUSED(checkpointId); }
  virtual void requestCheckpoints(int rank) { Q_UNUSED(rank); }
  [[nodiscard]] virtual QVector<ProcessCheckpoint> checkpointsForRank(int rank) const {
    Q_UNUSED(rank);
    return {};
  }
  virtual bool validateLaunchEnvironment(int ranks, QString* outError = nullptr) const {
    Q_UNUSED(ranks); Q_UNUSED(outError);
    return true;
  }
  virtual void writeMemory(int rankId, uint64_t address, const QByteArray& data) {
    Q_UNUSED(rankId); Q_UNUSED(address); Q_UNUSED(data);
  }
  virtual bool setSchedulerLockingMode(const QString& mode, QString* outError = nullptr) {
    Q_UNUSED(mode);
    if (outError) *outError = QStringLiteral("Scheduler locking is unsupported by the active debugger backend (requires GDB/MI3).");
    return false;
  }
  virtual bool loadCoreDump(const QString& coreFilePath,
                            const QString& executablePath = QString(),
                            QString* outError = nullptr) {
    Q_UNUSED(coreFilePath); Q_UNUSED(executablePath);
    if (outError) *outError = QStringLiteral("Core dump loading is unsupported by the active debugger backend (requires GDB/MI3).");
    return false;
  }
  virtual gridlock::SourceLanguage activeLanguageForRank(int rank) const {
    Q_UNUSED(rank);
    return gridlock::SourceLanguage::Unknown;
  }
  /// @brief Exports a sanitized wire-protocol transcript to `filePath` (when supported by backend).
  virtual bool exportSanitizedMiTraceToFile(const QString& filePath, QString* outError = nullptr) const {
    Q_UNUSED(filePath);
    if (outError) *outError = QStringLiteral("Protocol trace export is unsupported by the active debugger backend.");
    return false;
  }
  /// @brief Allocates a monotonic request token for host/plugin tokenized debugger queries (`0` if unsupported).
  virtual int allocatePluginMiToken() noexcept { return 0; }
  /// @brief Dispatches a tokenized plugin expression evaluation on `rank` (`0` if unsupported).
  virtual int requestPluginExpressionEval(int rank, const QString& expr, int* outToken = nullptr) {
    Q_UNUSED(rank); Q_UNUSED(expr);
    if (outToken) *outToken = 0;
    return 0;
  }
  /// @brief Sends a raw protocol command on backends advertising `supportsRawMiProtocol()`.
  virtual void sendRawMiCommand(int rankId, const QString& cmd) {
    Q_UNUSED(rankId); Q_UNUSED(cmd);
  }

 signals:
  void rankStateChanged(int rankId, const gridlock::RankState& state);
  void sessionStateChanged(BackendSessionState state);
  void localsUpdated(int rankId, const QJsonArray& locals);
  void rankProcessCrashed(int rankId, const QString& reason);
  void consoleOutputReceived(int rankId, const QString& output);
  void consoleCommandSent(int rankId, const QString& cmd);
  void hoverEvaluationComplete(const QString& varName, const QString& result, QPoint globalPos);
  void hoverEvaluationUnavailable(const QString& varName, const QString& errorMsg, QPoint globalPos);
  void memoryDataReady(int rankId, qint64 beginAddress, const QString& hexContents);
  void pluginExpressionReady(int rank, int token, bool ok, const QString& resultOrError);
  void locationChanged(int rankId, const QString& file, int line);
  void frameLanguageChanged(int rank, gridlock::SourceLanguage language);
  void rankStopped(int rank,
                   int threadId,
                   const QString& reason,
                   const QString& file,
                   int line,
                   const QString& func,
                   uint64_t pc);
  void expressionEvaluated(int rankId, const QString& expr, const QString& result);
  void targetOutputReceived(const QString& category, const QString& output);
  void programOutputReceived(int rank, const QString& text, bool isError);
  void memoryRead(int rankId, const QString& address, const QByteArray& data);
  void registersUpdated(int rankId, const QJsonArray& registers);
  void stackTraceUpdated(int rank, const QVector<StackFrameEntry>& frames);
  void variableChildrenUpdated(int rank,
                               const QString& parentExpression,
                               const QVariantList& children);
  void stackVariableNamesListed(int rankId, const QStringList& names);
  void variableObjectCreated(int rankId, const QString& varobjName,
                             const QString& symbolName, const QString& type,
                             const QString& value, int numChildren);
  void variableObjectChildrenListed(int rankId,
                                    const QString& parentVarObjName,
                                    const QVariantList& children);
  void tokenizedAddressEvaluated(int rankId, int token,
                                 const QString& hexAddress);
  void dapLocalsUpdated(int rankId, int parentVariablesReference,
                        const QJsonArray& variables);
  void dapScopesUpdated(int rankId, const QJsonArray& scopes);
  void threadsUpdated(int rank, const QVector<ThreadEntry>& threads);
  void debuggerConsoleOutput(int rank, const QString& output, bool isError);
  void watchpointHit(int rank,
                     const QString& expression,
                     const QString& oldValue,
                     const QString& newValue);
  void signalDispositionsReady(int rank, const QVector<SignalDisposition>& dispositions);
  void catchpointsUpdated(const QVector<CatchpointSpec>& catchpoints);
  void consoleCompletionsReady(const QString& prefix, const QStringList& completions);
  void breakpointRecordCreated(int rank, const QString& file, int line, int gdbId, bool temporary);
  void breakpointResolved(const ResolvedBreakpointInfo& info);
  void temporaryBreakpointHit(int rank, const QString& file, int line);
  void checkpointsReady(int rank, const QVector<ProcessCheckpoint>& checkpoints);
  void sessionErrorOccurred(const QString& errorMessage);

 protected:
  int consumePendingBreakpointRankFilter(const QString& file, int line) {
    const QString locStr = QStringLiteral("%1:%2").arg(file).arg(line);
    if (m_pendingBpRankKey == locStr) {
      const int rf = m_pendingBpRankVal;
      m_pendingBpRankKey.clear();
      m_pendingBpRankVal = -1;
      return rf;
    }
    return -1;
  }

  bool consumeTerminateRemoteTargetOnStop() noexcept {
    const bool v = m_terminateRemoteTargetOnStop;
    m_terminateRemoteTargetOnStop = false;
    return v;
  }

  QHash<QString, BreakpointExtraOptions> m_breakpointExtras;
  QSet<int> m_reverseRecordingRanks;
  TargetExecutionContext m_targetExecContext;
  int m_scopedContinueRank = -1;
  QString m_pendingBpRankKey;
  int m_pendingBpRankVal = -1;
  bool m_terminateRemoteTargetOnStop = false;
};

using WatchpointAccessMode = IBackendCoordinator::WatchpointAccessMode;
