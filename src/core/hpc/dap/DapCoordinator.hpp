/// @file DapCoordinator.hpp
/// @brief Debug Adapter Protocol (DAP) coordinator for `lldb-dap` / `lldb-vscode` sessions.

#pragma once

#include <sys/types.h>

#include <atomic>
#include <functional>
#include <vector>

#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QList>
#include <QHash>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>

#include "../IBackendCoordinator.hpp"
#include "../system/ProcessScanner.hpp"
#include "../../utils/JsonRpcFramer.hpp"
#include <algorithm>
#include <chrono>
#include <utility>

/// @brief Lifecycle state machine of a `DapCoordinator` debugging session.
enum class SessionState {
  /// @brief No DAP adapter process is running.
  Disconnected,
  /// @brief `lldb-dap` has been spawned and is completing the `initialize` handshake.
  Launching,
  /// @brief Remote job is queued inside a Slurm batch allocation.
  Queued,
  /// @brief Target program is actively executing under the adapter.
  Running,
  /// @brief One or more target threads or ranks have halted on a `stopped` event.
  Paused,
  /// @brief Session teardown (`disconnect` / `scancel`) is underway.
  Terminating
};

/// @brief Concrete `IBackendCoordinator` driving an `lldb-dap` / `lldb-vscode` child process over framed JSON-RPC.
/// @par State & Protocol Invariants
/// Implements `IBackendCoordinator` over `Content-Length`-framed JSON-RPC (`JsonRpcFramer`), mapping
/// MPI rank `r` to DAP `threadId = r + 1`. Outbound requests carry monotonic atomic sequence numbers
/// (`m_sequenceNumber`) and per-request expiration deadlines swept periodically by
/// `sweepExpiredRequests()` so hung adapters fail cleanly instead of wedging UI drawers. Operations
/// without native DAP request equivalents (`runToCursor`, `jumpToLocation`, `forceEarlyReturn`,
/// regex breakpoints) fall back through sanitized LLDB `"repl"` evaluations, while GDB-only features
/// (POSIX signal matrices, syscall/fork catchpoints, CoW checkpoints) are intentionally no-ops gated
/// by `BackendCapabilities`. Reads larger than 1 KiB use Linux `process_vm_readv` via `NativeMemoryReader`.
class DapCoordinator : public IBackendCoordinator {
  Q_OBJECT

 public:
  /// @brief Constructs the DAP coordinator and wires `QProcess` and timeout timers.
  explicit DapCoordinator(QObject* parent = nullptr);

  /// @brief Disconnects adapter signals and terminates any running `lldb-dap` child.
  ~DapCoordinator() override;

  /// @brief Resolves and verifies the configured or explicit `lldb-dap` binary before spawning.
  /// @param explicitProgram Optional explicit adapter path override.
  /// @param outError Optional diagnostic error message populated on failure.
  /// @returns Resolved executable path, or empty string if unavailable.
  static QString resolveAdapterExecutable(const QString& explicitProgram = QString(),
                                          QString* outError = nullptr);

  /// @brief Spawns the DAP adapter executable at `program`.
  void startAdapter(const QString& program);

  /// @brief Terminates or kills the running DAP adapter process.
  void stopAdapter();

  /// @brief Sends the initial DAP `initialize` handshake request.
  void initializeAdapter();

  /// @brief Sends a framed DAP `command` with `arguments` and optional `onTimeout` callback.
  /// @param command DAP request command name (for example `"stackTrace"`, `"evaluate"`).
  /// @param arguments JSON arguments object.
  /// @param onTimeout Optional timeout handler invoked by `sweepExpiredRequests()`.
  /// @returns Assigned positive `seq` (`0` if adapter is closed).
  int sendRequest(const QString& command,
                  const QJsonObject& arguments = QJsonObject(),
                  std::function<void(const QString&)> onTimeout = {});

  /// @brief Configures per-request timeout expiration (`15,000 ms` default; `<= 0` disables timeout sweeping).
  void setRequestTimeout(std::chrono::milliseconds timeout);
  /// @brief Returns the configured per-request timeout duration.
  std::chrono::milliseconds requestTimeout() const { return m_requestTimeout; }
  /// @brief Returns the count of currently tracked in-flight outbound DAP requests.
  int pendingRequestCount() const { return m_pendingRequests.size(); }
  /// @brief Sweeps expired outbound DAP requests, invoking their timeout callbacks and emitting `requestTimedOut()`.
  /// @returns Number of requests expired in this sweep.
  int sweepExpiredRequests();

  /// @brief Feeds raw adapter stdout bytes through `JsonRpcFramer` and dispatches each complete JSON message.
  void processRawData(const QByteArray& data);

  /// @brief Returns the count of incomplete framed bytes currently buffered.
  qsizetype bufferedBytes() const { return m_framer.bufferedBytes(); }

  /// @brief Returns true when opt-in `GRIDLOCK_DAP_TRACE` wire tracing is enabled.
  static bool isTraceLoggingEnabled();

  /// @brief Cancels any active Slurm job, sends `disconnect`, and stops the adapter.
  void terminateSession() override;
  /// @brief Stops the adapter session via the polymorphic `stopAll()` contract.
  void stopAll(bool silentShutdown = false) override { stopSession(silentShutdown); }

  /// @brief Stops the adapter session, suppressing UI reset emissions when `silentShutdown` is true.
  void stopSession(bool silentShutdown = false);

  /// @brief Builds the DAP `disconnect` arguments object (`restart: false`, `terminateDebuggee: !wasAttached`).
  static QJsonObject buildDisconnectArguments(bool wasAttached);

  /// @brief Dispatches a detached non-blocking `scancel <jobId>` subprocess without stalling the GUI thread.
  static bool cancelSlurmJobDetached(int jobId, const QString& scancelExecutable = QStringLiteral("scancel"));

  /// @brief Toggles a source breakpoint at `file:line` and syncs via `setBreakpoints`.
  void toggleBreakpoint(const QString& file, int line);
  /// @brief Requests the call stack (`stackTrace`) for `rankId`.
  void requestStackTrace(int rankId);
  /// @brief Requests variable scopes (`scopes`) for `frameId` on `rankId`.
  void requestScopes(int frameId, int rankId);
  /// @brief Requests child variables (`variables`) for `variablesReference` on `rankId`.
  void requestVariables(int rankId, int variablesReference);

  /// @brief Queries local variables by requesting scopes for the cached active frame or fetching a fresh stack trace if none is cached.
  void requestFrameLocals(int rankId) override {
    const int activeFrame = activeFrameId(rankId);
    if (activeFrame >= 0) {
      requestScopes(activeFrame, rankId);
    } else {
      requestStackTrace(rankId);
    }
  }
  /// @brief Forwards DAP `variablesReference` child expansion to `requestVariables()`.
  void requestVariablesForReference(int rankId,
                                    int variablesReference) override {
    requestVariables(rankId, variablesReference);
  }

  /// @brief Expands composite `parentExpression` children on `rank` via its DAP `variablesReference`.
  void requestVariableChildren(int rank, const QString& parentExpression) override;
  /// @brief Evaluates `expression` in the active frame of `rankId`.
  void evaluateExpression(int rankId, const QString& expression) override;
  /// @brief Registers a Watch dock expression evaluated automatically on every stop.
  void registerWatchVariable(const QString& expression) override;
  /// @brief Unregisters a previously added Watch dock expression.
  void unregisterWatchVariable(const QString& expression) override;

  /// @brief Maximum permitted single memory read size (`32 MiB`).
  static constexpr int kMaxDapMemoryReadBytes = 32 * 1024 * 1024;

  /// @brief Reads `count` bytes from `memoryReference` on `rankId`, taking the `NativeMemoryReader` (`process_vm_readv`) fast path when `count > 1024` and a local PID is mapped.
  void readMemory(int rankId, const QString& memoryReference, int count) override;

  /// @brief Evaluates pointer `expression` and reads a `rows x cols` double matrix for heatmap rendering.
  void requestHeatmapRender(int rankId,
                            const QString& expression,
                            int rows,
                            int cols);

  /// @brief Returns the cached active DAP `frameId` for `rankId`, or `-1` if unknown.
  int activeFrameId(int rankId) const {
    return m_activeFrameIds.value(rankId, -1);
  }

  /// @brief Sends DAP `next` (step over) for 1-based `threadId`.
  void stepOver(int threadId) override;
  /// @brief Sends DAP `stepIn` for 1-based `threadId`.
  void stepInto(int threadId) override;
  /// @brief Sends DAP `stepOut` for 1-based `threadId` (`<= 0` broadcasts across ranks).
  void stepOut(int threadId) override {
    if (threadId > 0) {
      const auto [rank, dapTid] = resolveTargetRankAndThread(threadId);
      if (sendRequest(QStringLiteral("stepOut"), QJsonObject{{QStringLiteral("threadId"), dapTid}}) > 0) {
        transitionToRunningState(rank);
      }
      return;
    }
    bool sentAny = false;
    for (int r = 0; r < (std::max)(1, m_processCount); ++r) {
      if (sendRequest(QStringLiteral("stepOut"), QJsonObject{{QStringLiteral("threadId"), resolveDapThreadIdForRank(r)}}) > 0) {
        sentAny = true;
      }
    }
    if (sentAny) transitionToRunningState(-1);
  }
  /// @brief Sends instruction-granularity DAP `stepIn` for `threadId`.
  void stepInstruction(int threadId) override;
  /// @brief Sends instruction-granularity DAP `next` for `rank` (`< 0` broadcasts).
  void nextInstruction(int rank = -1) override {
    if (rank >= 0) {
      if (sendRequest(QStringLiteral("next"), QJsonObject{{QStringLiteral("threadId"), resolveDapThreadIdForRank(rank)}, {QStringLiteral("granularity"), QStringLiteral("instruction")}}) > 0) {
        transitionToRunningState(rank);
      }
      return;
    }
    bool sentAny = false;
    for (int r = 0; r < (std::max)(1, m_processCount); ++r) {
      if (sendRequest(QStringLiteral("next"), QJsonObject{{QStringLiteral("threadId"), resolveDapThreadIdForRank(r)}, {QStringLiteral("granularity"), QStringLiteral("instruction")}}) > 0) {
        sentAny = true;
      }
    }
    if (sentAny) transitionToRunningState(-1);
  }
  /// @brief Executes until `filePath:line` via LLDB REPL `thread until`.
  void runToCursor(const QString& filePath, int line, int rank = -1) override {
    if (isAdapterRunning() && !filePath.trimmed().isEmpty() && line > 0) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("thread until %1").arg(line));
  }
  /// @brief Executes until virtual `address` via LLDB REPL `thread until -a`.
  void runToAddress(uint64_t address, int rank = -1) override {
    if (isAdapterRunning() && address != 0ULL) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("thread until -a 0x%1").arg(address, 0, 16));
  }
  /// @brief Relocates PC to `filePath:line` via LLDB REPL `thread jump`.
  void jumpToLocation(const QString& filePath, int line, int rank = -1) override {
    if (isAdapterRunning() && !filePath.trimmed().isEmpty() && line > 0) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("thread jump --file \"%1\" --line %2").arg(filePath.trimmed()).arg(line));
  }
  /// @brief Relocates PC to `address` via LLDB REPL `register write pc`.
  void jumpToAddress(uint64_t address, int rank = -1) override {
    if (isAdapterRunning() && address != 0ULL) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("register write pc 0x%1").arg(address, 0, 16));
  }
  /// @brief Forces early return via LLDB REPL `thread return`.
  void forceEarlyReturn(const QString& returnExpr = QString(), int rank = -1) override {
    if (!isAdapterRunning()) return;
    const QString expr = returnExpr.trimmed();
    sendDebuggerCommand((std::max)(0, rank), expr.isEmpty() ? QStringLiteral("thread return") : QStringLiteral("thread return %1").arg(expr));
  }

  /// @brief Sends DAP `continue` for `threadId` (`<= 0` honors `scopedContinueRank()` or resumes all threads).
  void continueExecution(int threadId) override;
  /// @brief Sends DAP `pause` for `threadId` (`<= 0` pauses all threads).
  void pauseExecution(int threadId) override;
  /// @brief Sends DAP `pause` across all active ranks/threads.
  void haltAll() override {
    for (int r = 0; r < (std::max)(1, m_processCount); ++r)
      sendRequest(QStringLiteral("pause"), QJsonObject{{QStringLiteral("threadId"), resolveDapThreadIdForRank(r)}});
  }
  /// @brief Pauses zero-based `rankId` (`< 0` halts all ranks).
  void pauseRank(int rankId) override { if (rankId < 0) haltAll(); else pauseExecution(resolveDapThreadIdForRank(rankId)); }

  /// @brief Reports reverse recording as unsupported under `lldb-dap`.
  void setReverseRecordingEnabled(int rank, bool enabled) override {
    if (enabled) {
      const QString msg = QStringLiteral("Reverse execution recording is not supported under LLDB-DAP.");
      emit debuggerConsoleOutput((std::max)(0, rank), msg, true);
      emit errorOccurred(msg);
    }
    m_reverseRecordingRanks.remove((std::max)(0, rank));
  }
  /// @brief Returns `false` because `lldb-dap` does not support GDB-style execution recording.
  bool isReverseRecordingEnabled(int rank) const override {
    Q_UNUSED(rank);
    return false;
  }
  /// @brief Sends DAP `reverseContinue` for zero-based `rank`.
  void reverseContinue(int rank) override {
    const int targetRank = (std::max)(0, rank);
    if (sendRequest(QStringLiteral("reverseContinue"), QJsonObject{{QStringLiteral("threadId"), resolveDapThreadIdForRank(targetRank)}}) > 0) {
      transitionToRunningState(targetRank);
    }
  }
  /// @brief Sends statement-granularity DAP `stepBack` for zero-based `rank`.
  void reverseStepOver(int rank) override {
    const int targetRank = (std::max)(0, rank);
    if (sendRequest(QStringLiteral("stepBack"), QJsonObject{{QStringLiteral("threadId"), resolveDapThreadIdForRank(targetRank)}, {QStringLiteral("granularity"), QStringLiteral("statement")}}) > 0) {
      transitionToRunningState(targetRank);
    }
  }
  /// @brief Reports reverse step-into as unsupported under DAP instead of misrouting to `reverseStepOver`.
  void reverseStepInto(int rank) override {
    const int targetRank = (std::max)(0, rank);
    const QString msg = QStringLiteral("Reverse step-into is not supported by DAP (use Reverse Step Over or GDB record mode).");
    emit debuggerConsoleOutput(targetRank, msg, true);
    emit errorOccurred(msg);
  }
  /// @brief Sends instruction-granularity DAP `stepBack` for zero-based `rank`.
  void reverseStepInstruction(int rank) override {
    const int targetRank = (std::max)(0, rank);
    if (sendRequest(QStringLiteral("stepBack"), QJsonObject{{QStringLiteral("threadId"), resolveDapThreadIdForRank(targetRank)}, {QStringLiteral("granularity"), QStringLiteral("instruction")}}) > 0) {
      transitionToRunningState(targetRank);
    }
  }

  /// @brief Launches an `lldb-dap` session for `binaryPath` across `ranks`.
  void launchParallelSession(const QString& binaryPath, int ranks) override;
  /// @brief Launches an `lldb-dap` session with explicit `mpiArgs`.
  void launchParallelSession(const QString& binaryPath,
                             int ranks,
                             const QString& mpiArgs) override;

  /// @brief Sets a source breakpoint at `file:line` and syncs via `setBreakpoints`.
  void setBreakpoint(const QString& file,
                     int line,
                     const QString& condition = QString(),
                     int rankFilter = -1) override;
  /// @brief Removes the source breakpoint at `file:line` and resyncs `setBreakpoints`.
  void removeBreakpoint(const QString& file, int line) override;
  /// @brief Updates ignore count and logpoint metadata and resyncs active breakpoints.
  void configureBreakpointOptions(const QString& file, int line, int ignoreCount, const QString& logMessage) override {
    IBackendCoordinator::configureBreakpointOptions(file, line, ignoreCount, logMessage);
    if (file.trimmed().isEmpty() || line <= 0) return;
    if (m_state == SessionState::Running || m_state == SessionState::Paused || m_state == SessionState::Queued) {
      sendFileBreakpoints(file);
    }
  }
  /// @brief Toggles breakpoint enablement and resyncs `setBreakpoints` for `filePath`.
  void setBreakpointEnabled(const QString& filePath, int line, bool enabled) override {
    IBackendCoordinator::setBreakpointEnabled(filePath, line, enabled);
    if (!isAdapterRunning() || filePath.trimmed().isEmpty() || line <= 0) return;
    sendFileBreakpoints(filePath);
  }
  /// @brief Inserts a temporary breakpoint fallback in DAP mode.
  void insertTemporaryBreakpoint(const QString& filePath, int line, const QString& condition = QString(), int targetRank = -1) override {
    IBackendCoordinator::insertTemporaryBreakpoint(filePath, line, condition, targetRank);
    setBreakpoint(filePath, line, condition, targetRank);
  }
  /// @brief Installs a regex symbol breakpoint via LLDB REPL `breakpoint set -r`.
  void insertRegexBreakpoint(const QString& regexPattern) override {
    const QString pat = regexPattern.trimmed();
    if (pat.isEmpty() || pat.contains(QLatin1Char('\n')) || pat.contains(QLatin1Char('\r')) || pat.contains(QChar('\0'))) return;
    if (!isAdapterRunning()) {
      const QString msg = QStringLiteral("Regex breakpoint requires an active LLDB-DAP session.");
      emit debuggerConsoleOutput(0, msg, true);
      emit errorOccurred(msg);
      return;
    }
    QString esc = pat; esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
    sendDebuggerCommand(0, QStringLiteral("breakpoint set -r \"%1\"").arg(esc));
  }
  /// @brief Persists hit command list metadata for DAP sessions.
  void setBreakpointCommands(const QString& filePath, int line, const QStringList& commands) override {
    IBackendCoordinator::setBreakpointCommands(filePath, line, commands);
  }
  /// @brief Installs or updates a symbolic function breakpoint via DAP `setFunctionBreakpoints`.
  void setSymbolicBreakpoint(const QString& symbol,
                             const QString& condition = QString(),
                             int rankFilter = -1,
                             bool pending = true) override;
  /// @brief Removes a symbolic function breakpoint and resyncs DAP `setFunctionBreakpoints`.
  void removeSymbolicBreakpoint(const QString& symbol) override;
  /// @brief Enables or disables a symbolic function breakpoint and resyncs DAP `setFunctionBreakpoints`.
  void setSymbolicBreakpointEnabled(const QString& symbol, bool enabled) override;
  /// @brief Returns true when @p symbol is already registered in DAP symbolic breakpoints.
  [[nodiscard]] bool hasSymbolicBreakpoint(const QString& symbol) const override {
    return m_symbolicBreakpoints.contains(normalizeSymbolicName(symbol));
  }
  /// @brief Installs or removes an instruction-address breakpoint via DAP `setInstructionBreakpoints`.
  void setAddressBreakpoint(uint64_t address, bool enabled, int rankFilter = -1) override;
  /// @brief Clears all tracked breakpoints across source files.
  void clearBreakpoints() override;

  /// @brief Modifies lvalue `expression` to `newValue` via DAP `setVariable` / `setExpression`.
  void writeVariableValue(int rank, const QString& expression, const QString& newValue) override;
  /// @brief Modifies register `regName` via LLDB REPL `register write`.
  void writeRegisterValue(int rank, const QString& regName, const QString& newValue) override;
  /// @brief Returns `"lldb-dap"`.
  QString activeEngineName() const override {
    return QStringLiteral("lldb-dap");
  }
  [[nodiscard]] gridlock::core::execution::DebuggerBackendKind backendKind() const override {
    return gridlock::core::execution::DebuggerBackendKind::LldbDap;
  }
  [[nodiscard]] bool isSingleAdapterBackend() const override { return true; }
  [[nodiscard]] gridlock::RankState getRankState(int rankId) const override {
    if (m_rankStates.contains(rankId)) return m_rankStates.value(rankId);
    gridlock::RankState st{};
    st.rankId = rankId;
    st.currentState = (m_state == SessionState::Running) ? gridlock::RankExecutionState::Running
                      : (m_state == SessionState::Paused) ? gridlock::RankExecutionState::Stopped
                                                          : gridlock::RankExecutionState::Offline;
    return st;
  }
  /// @brief Pre-validates `lldb-dap`/`lldb-vscode` (and MPI launcher when `ranks > 1`).
  bool validateLaunchEnvironment(int ranks, QString* outError = nullptr) const override;
  /// @brief Parses newline-delimited `KEY=VALUE` environment settings into the sorted `["KEY=VALUE", ...]` JSON array expected by `lldb-dap`.
  static QJsonArray buildLaunchEnvArray(const QString& rawEnv);
  /// @brief Builds the DAP `initialize` arguments object including `$__lldb_sourceInitFile: false`.
  static QJsonObject buildInitializeArguments();
  /// @brief Builds the DAP `launch` arguments object with safe LLDB init commands and workspace-trust-gated `env`.
  static QJsonObject buildLaunchArguments(const QString& program,
                                          const QString& rawArgs,
                                          const QString& rawEnv,
                                          const QString& cwd,
                                          bool workspaceTrusted,
                                          bool* outBlockedUntrustedEnv = nullptr);
  /// @brief Writes raw `data` bytes to `address` via base64-encoded DAP `writeMemory`.
  void writeMemory(int rankId, uint64_t address, const QByteArray& data) override {
    Q_UNUSED(rankId);
    if (isAdapterRunning() && !data.isEmpty()) {
      sendRequest(QStringLiteral("writeMemory"),
                  QJsonObject{{QStringLiteral("memoryReference"), QStringLiteral("0x%1").arg(address, 0, 16)},
                              {QStringLiteral("data"), QString::fromLatin1(data.toBase64())}});
    }
  }
  /// @brief Returns the OS PID mapped to `rank`, or `0` if unmapped.
  qint64 pidForRank(int rank) const override {
    return static_cast<qint64>(m_rankToPid.value(rank, 0));
  }
  /// @brief Attaches an `lldb-dap` session to running local OS process `pid`.
  bool attachToProcess(qint64 pid) override;
  /// @brief Attaches an `lldb-dap` session to discovered `ProcessEntry` targets.
  bool attachToProcesses(const QList<gridlock::ProcessEntry>& targets) override;
  /// @brief Returns the target binary path for the active session.
  QString currentBinaryPath() const override { return m_currentBinaryPath; }
  /// @brief Returns the configured MPI rank count.
  int processCount() const override { return m_processCount; }
  /// @brief Queries DAP `threads` and 64-frame `stackTrace` for `rank`.
  void requestStackAndThreads(int rank) override;
  /// @brief Switches active DAP thread and frame on `rank`, refreshing scopes, variables, and registers.
  void selectStackFrame(int rank, int threadId, int frameLevel) override;
  /// @brief Sanitizes `command` via `MiSanitizer` and evaluates it in DAP `"repl"` context.
  void sendDebuggerCommand(int rank, const QString& command) override;
  /// @brief Queries `dataBreakpointInfo` and arms a DAP hardware data breakpoint.
  void setDataWatchpoint(const QString& expression,
                         WatchpointAccessMode mode,
                         int rankFilter = -1) override;
  /// @brief Removes an active DAP hardware data breakpoint matching `expression`.
  void removeDataWatchpoint(const QString& expression) override;
  /// @brief Unsupported no-op under `lldb-dap` (advertised via `BackendCapabilities`).
  void setSignalDisposition(const QString& signalName, SignalDispositionFlags flags) override;
  /// @brief Unsupported no-op under `lldb-dap`.
  void requestSignalDispositions() override;
  /// @brief Unsupported no-op under `lldb-dap`.
  void insertCatchpoint(const CatchpointSpec& spec) override;
  /// @brief Unsupported no-op under `lldb-dap`.
  void removeCatchpoint(int gdbId) override;

  /// @brief Dispatches an asynchronous `NativeMemoryReader::readDoubles()` read on a worker thread guarded by `QPointer<DapCoordinator>` and `Qt::QueuedConnection` so destroying the coordinator mid-read is safe.
  void dispatchAsyncHeatmapRead(pid_t pid, uintptr_t baseAddress, int rows, int cols);

 signals:
  /// @brief Emitted when `rankId` halts due to `reason` (`"breakpoint"`, `"step"`, etc.).
  void executionStopped(int rankId, const QString& reason);
  /// @brief Emitted for every parsed DAP JSON message received from the adapter.
  void messageReceived(const QJsonObject& message);
  /// @brief Emitted when `scopes` arrive for `rankId`.
  void scopesUpdated(int rankId, const QJsonArray& scopes);
  /// @brief Emitted when `variables` arrive for `parentVarRef` on `rankId`.
  void localsUpdated(int rankId, int parentVarRef, const QJsonArray& variables);
  /// @brief Emitted when an async heatmap `double` matrix read completes.
  void heatmapDataReady(const std::vector<double>& data, int rows, int cols);
  /// @brief Emitted once the child adapter process enters `Running` state.
  void adapterStarted();
  /// @brief Emitted when the child adapter process exits.
  void adapterExited(int exitCode, QProcess::ExitStatus exitStatus);
  /// @brief Emitted on `QProcess` launch, framing, or transport error.
  void errorOccurred(const QString& errorString);
  /// @brief Emitted when a pending outbound DAP request expires without a response.
  void requestTimedOut(int seq, const QString& command, const QString& errorMessage);
  /// @brief Emitted whenever `m_state` transitions to `newState`.
  void stateChanged(SessionState newState);

 private slots:
  void readyReadStandardOutput();
  void handleProcessError(QProcess::ProcessError error);
  void handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

 protected slots:
  /// @brief Dispatches a parsed DAP `response` or `event` JSON object on the GUI thread.
  void handleMessage(const QJsonObject& message);

 protected:
  /// @brief Frames `message` with `Content-Length` and writes it to the adapter.
  virtual void sendRawMessage(const QJsonObject& message);
  /// @brief Returns true when the child adapter process is currently running.
  virtual bool isAdapterRunning() const;
  /// @brief Writes raw framed bytes to the adapter's stdin pipe.
  virtual void writeToAdapter(const QByteArray& data);

  /// @brief Current session lifecycle state.
  SessionState m_state = SessionState::Disconnected;
  /// @brief Number of MPI ranks configured for this session.
  int m_processCount = 0;
  /// @brief Maps zero-based rank ID to OS `pid_t`.
  QHash<int, pid_t> m_rankToPid;
  /// @brief Records `/proc/<pid>/stat` start ticks for launched (non-attach) debuggee PIDs.
  QHash<pid_t, quint64> m_launchedPidStartTicks;

 private:
  /** @brief Connects `m_process` stdout, error, finished, and started signals to this coordinator. */
  void bindProcessSignals();
  /** @brief Clears all pending outbound request tracking maps and stops the timeout sweep timer. */
  void clearPendingRequests();
  /** @brief Resets all per-session runtime state (Slurm job ID, PIDs, frames, watchpoints, pending requests). */
  void resetSessionState();
  /** @brief Transmits the consolidated `setDataBreakpoints` array to the active DAP adapter. */
  void syncDataBreakpoints();
  /** @brief Sends any data watchpoints queued while disconnected once a rank pauses with a valid scope/frame. */
  void flushPendingDataWatchpoints(int rankId);
  /** @brief Logs a compact DAP JSON payload when wire trace logging is enabled. */
  static void logDapTrace(const char* prefix, const QJsonObject& payload);
  /** @brief Serializes and transmits all enabled breakpoints for @p filePath with condition, hitCondition, and logMessage. */
  void sendFileBreakpoints(const QString& filePath);
  /** @brief Serializes and transmits all enabled symbolic breakpoints via DAP `setFunctionBreakpoints`. */
  void sendFunctionBreakpoints();
  /** @brief Maps a raw DAP/OS `threadId` (such as Linux kernel TID `3727440`) to a bounded logical `rankId`. */
  int resolveRankIdForThread(int threadId) const;
  /** @brief Resolves the stored raw DAP/OS `threadId` for zero-based @p rankId (falling back to `rankId + 1`). */
  int resolveDapThreadIdForRank(int rankId) const;
  /** @brief Maps a caller-supplied 1-based rank or raw OS `threadId` into `(logicalRankId, dapThreadId)`. */
  std::pair<int, int> resolveTargetRankAndThread(int callerThreadId) const;
  /** @brief Processes a DAP `variables` response belonging to the Registers scope or one of its nested register groups. */
  void handleRegistersVariablesResponse(int respSeq, bool success, const QJsonArray& vars);
  /** @brief Evaluates all registered Watch expressions on @p rankId after its active frame is cached. */
  void evaluateRegisteredWatches(int rankId);
  /** @brief Attempts an LLDB synthetic-summary fallback when `<container>.size()` fails due to inlined symbols. */
  bool tryFallbackSizeEvaluate(int rankId, const QString& origExpr, const QString& errMsg);
  /** @brief Invalidates cached active frame IDs (for @p rankId, or all ranks when `< 0`). */
  void invalidateActiveFrames(int rankId = -1);
  /** @brief Invalidates cached frame handles and transitions `Paused` sessions back to `Running`. */
  void transitionToRunningState(int rankId = -1);

  /** @brief Reads `/proc/<pid>/stat` field 22 (`starttime`) for PID-reuse verification (0 if unavailable). */
  static quint64 readProcessStartTicks(pid_t pid);
  /** @brief Terminates and reaps a tracked launched debuggee PID safely (handling stopped `STAT=T`/`Tl` inferiors). */
  static void terminateAndReapLaunchedPid(pid_t pid, quint64 expectedStartTicks);

  struct PendingDapRequest {
    QString command;
    qint64 deadlineMs = 0;
    std::function<void(const QString&)> onTimeout;
  };

  QProcess* m_process = nullptr;                     ///< Underlying `lldb-dap` child process.
  gridlock::core::JsonRpcFramer m_framer;            ///< Bounded receive framer for partial DAP frames.
  std::atomic<int> m_sequenceNumber{1};              ///< Monotonic DAP `seq` counter.
  QHash<QString, QList<int>> m_breakpoints;           ///< Active breakpoints keyed by source file path.
  struct SymbolicBreakpointSpec {
    QString condition;
    bool enabled = true;
  };
  QHash<QString, SymbolicBreakpointSpec> m_symbolicBreakpoints; ///< Active function/symbolic breakpoints keyed by symbol name.
  QSet<uint64_t> m_instructionBreakpoints;            ///< Active instruction-address breakpoints.
  QHash<int, std::pair<QString, QList<int>>> m_setBreakpointsRequests; ///< Maps `setBreakpoints` seq -> `(file, requestedLines)`.
  QHash<int, int> m_stackTraceRequests;               ///< Maps `request_seq` to `rankId`.
  QHash<int, int> m_scopesRequests;                   ///< Maps `request_seq` to `rankId`.
  QHash<int, std::pair<int, int>> m_variablesRequests;    ///< Maps `request_seq` to `(rankId, varRef)`.
  QHash<int, std::pair<int, QString>> m_varChildRequests; ///< Maps `request_seq` to `(rankId, parentExpr)`.
  QHash<int, int> m_registersRequests;                ///< Maps `request_seq` to `rankId`.
  QHash<int, int> m_registerGroupRequests;            ///< Maps child register-group `variables` `request_seq` to `rankId`.
  struct PendingRegisterBatch {
    int pendingGroups = 0;
    QJsonArray accumulated;
  };
  QHash<int, PendingRegisterBatch> m_registerBatches; ///< Accumulates flattened registers per `rankId` across LLDB-DAP groups.
  QHash<int, int> m_memoryRequests;                   ///< Maps `request_seq` to `rankId`.
  struct PendingSetVariable {
    int rankId = 0;
    QString expression;
    QString newValue;
  };
  QHash<int, int> m_localsScopeRef;                   ///< Maps `rankId` to latest Locals scope `variablesReference`.
  QHash<int, PendingSetVariable> m_setVariableRequests; ///< Maps `request_seq` to pending `setVariable` mutation.
  QHash<int, int> m_activeFrameIds;                   ///< Maps `rankId` to active stack `frameId`.
  QHash<int, int> m_activeThreadIds;                  ///< Maps `rankId` to active 1-based DAP `threadId`.
  QHash<int, int> m_pendingFrameSelect;               ///< Maps `rankId` to pending frame level after thread switch.
  QHash<int, QVector<StackFrameEntry>> m_rankFrames;  ///< Cached 64-frame call stack per rank.
  QHash<int, QVector<ThreadEntry>> m_rankThreads;     ///< Cached thread descriptors per rank.
  QHash<int, gridlock::RankState> m_rankStates;       ///< Cached per-rank execution state snapshots.
  QHash<int, std::pair<int, QString>> m_evaluateRequests; ///< Maps `request_seq` to `(rankId, expr)`.
  QHash<int, std::pair<int, QString>> m_sizeFallbackRequests; ///< Maps `.size()` fallback `evaluate` seq to `(rankId, origExpr)`.
  QSet<QString> m_watchVariables; ///< Registered Watch dock expressions refreshed on stop.
  QHash<int, int> m_replRequests;                     ///< Maps `request_seq` to REPL target `rankId`.
  struct PendingStoppedEvent {
    int threadId = 1;
    QString reason;
  };
  struct PendingDataWatchpoint {
    WatchpointAccessMode mode = WatchpointAccessMode::Write;
    int rankFilter = -1;
  };
  QHash<int, PendingStoppedEvent> m_pendingStoppedEvents; ///< Queued stop metadata awaiting `stackTrace` before emitting `rankStopped`.
  QHash<QString, PendingDataWatchpoint> m_pendingDataWatchpoints; ///< Data watchpoints deferred until paused with an active frame/scope.
  QHash<int, std::pair<QString, QString>> m_dataBpInfoRequests; ///< Maps `request_seq` to `(expr, accessType)`.
  QHash<int, QStringList> m_setDataBpRequests; ///< Maps `setDataBreakpoints` `request_seq` to ordered `expr` list.
  QHash<QString, std::pair<QString, QString>> m_activeDataBreakpoints; ///< Maps `expr` to `(dataId, accessType)`.
  QHash<int, QString> m_dataBpIdToExpr; ///< Maps adapter-assigned data breakpoint `id` to `expr`.

  /**
   * @struct HeatmapRequest
   * @brief Tracks dimensions for an in-flight heatmap pointer evaluation request.
   */
  struct HeatmapRequest {
    int rankId = 0; ///< Target MPI rank index.
    int rows = 0;   ///< Matrix row count.
    int cols = 0;   ///< Matrix column count.
  };
  QHash<int, HeatmapRequest> m_heatmapRequests; ///< Maps `request_seq` to `HeatmapRequest`.

  qint64 m_pendingAttachPid = 0; ///< Target local OS PID queued for DAP `attach` after `initialize`.
  QString m_currentBinaryPath; ///< Filesystem path of the target binary being debugged.
  QHash<QString, QHash<int, QString>> m_breakpointConditions; ///< Optional conditional expressions per `(file, line)`.
  QHash<int, PendingDapRequest> m_pendingRequests; ///< Pending outbound DAP requests keyed by `seq`.
  QElapsedTimer m_requestClock;                   ///< Monotonic clock for per-request timeout deadlines.
  QTimer* m_requestTimeoutTimer = nullptr;        ///< Periodic sweep timer for expired outbound DAP requests.
  std::chrono::milliseconds m_requestTimeout = std::chrono::milliseconds(15000); ///< Default per-request DAP timeout (15,000 ms).
  int m_slurmJobId = -1;       ///< Active SLURM job ID parsed from target output, or `-1`.
  bool m_isAttachedSession = false; ///< True when the active session attached to external OS process(es).
  bool m_shuttingDown = false; ///< Suppresses async adapter callbacks while stopping or destroying.
  bool m_inDestructor = false; ///< True only inside `~DapCoordinator()`.
};
