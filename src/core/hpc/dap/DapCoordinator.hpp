/**
 * @file DapCoordinator.hpp
 * @brief Debug Adapter Protocol (DAP) coordinator for `lldb-dap` / `lldb-vscode` sessions.
 *
 * Implements `IBackendCoordinator` over `Content-Length` framed JSON messages,
 * supporting parallel thread-to-rank mapping, asynchronous stack/scope/variable
 * inspection, and zero-copy `NativeMemoryReader` fast paths for large heatmaps.
 */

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

/**
 * @enum SessionState
 * @brief Lifecycle state machine of a `DapCoordinator` debugging session.
 */
enum class SessionState {
  Disconnected,  ///< No DAP adapter process is running.
  Launching,     ///< `lldb-dap` process has been spawned and is initializing.
  Queued,        ///< Remote job is queued inside a SLURM batch allocation.
  Running,       ///< Target program is actively executing under the adapter.
  Paused,        ///< One or more target threads/ranks have hit a stop event.
  Terminating    ///< Session teardown (`disconnect` / `scancel`) is in progress.
};

/**
 * @class DapCoordinator
 * @brief Concrete `IBackendCoordinator` driving an `lldb-dap` child process.
 */
class DapCoordinator : public IBackendCoordinator {
  Q_OBJECT

 public:
  /**
   * @brief Constructs the DAP coordinator and wires `QProcess` lifecycle signals.
   */
  explicit DapCoordinator(QObject* parent = nullptr);

  /**
   * @brief Disconnects signals and terminates the DAP adapter process.
   */
  ~DapCoordinator() override;

  /** @brief Resolves and verifies the configured or explicit `lldb-dap` executable before spawning. */
  static QString resolveAdapterExecutable(const QString& explicitProgram = QString(),
                                          QString* outError = nullptr);

  /** @brief Spawns the DAP adapter binary at @p program after verifying it is executable. */
  void startAdapter(const QString& program);

  /** @brief Terminates or kills the running DAP adapter process. */
  void stopAdapter();

  /** @brief Sends the initial DAP `initialize` handshake request. */
  void initializeAdapter();

  /**
   * @brief Sends a DAP request for @p command with @p arguments and optional timeout callback, returning its seq.
   */
  int sendRequest(const QString& command,
                  const QJsonObject& arguments = QJsonObject(),
                  std::function<void(const QString&)> onTimeout = {});

  /** @brief Configures per-request DAP timeout expiration (default 15,000 ms; <= 0 disables). */
  void setRequestTimeout(std::chrono::milliseconds timeout);
  /** @brief Returns the configured per-request DAP timeout duration. */
  std::chrono::milliseconds requestTimeout() const { return m_requestTimeout; }
  /** @brief Returns the number of currently tracked in-flight outbound DAP requests. */
  int pendingRequestCount() const { return m_pendingRequests.size(); }
  /** @brief Sweeps expired outbound DAP requests, invoking timeout callbacks and emitting errors. */
  int sweepExpiredRequests();

  /** @brief Appends raw stdout bytes from the adapter and parses complete `Content-Length` frames. */
  void processRawData(const QByteArray& data);

  /** @brief Returns the number of currently buffered incomplete DAP frame bytes. */
  qsizetype bufferedBytes() const { return m_framer.bufferedBytes(); }

  /** @brief Returns `true` when opt-in `GRIDLOCK_DAP_TRACE` verbose TX/RX wire tracing is enabled. */
  static bool isTraceLoggingEnabled();

  /** @brief Cancels any active SLURM job, sends `disconnect`, and stops the adapter. */
  void terminateSession() override;

  /** @brief Disconnects adapter signals and terminates the DAP session (`silentShutdown` suppresses UI reset signals). */
  void stopSession(bool silentShutdown = false);

  /** @brief Dispatches a non-blocking detached `scancel <jobId>` without stalling the GUI thread. */
  static bool cancelSlurmJobDetached(int jobId, const QString& scancelExecutable = QStringLiteral("scancel"));

  /** @brief Toggles a source-line breakpoint in @p file at @p line and syncs via `setBreakpoints`. */
  void toggleBreakpoint(const QString& file, int line);

  /** @brief Requests the top stack frame (`stackTrace`) for @p rankId. */
  void requestStackTrace(int rankId);

  /** @brief Requests variable scopes (`scopes`) for @p frameId on @p rankId. */
  void requestScopes(int frameId, int rankId);

  /** @brief Requests child variables (`variables`) for @p variablesReference on @p rankId. */
  void requestVariables(int rankId, int variablesReference);

  void requestFrameLocals(int rankId) override {
    const int activeFrame = activeFrameId(rankId);
    if (activeFrame >= 0) {
      requestScopes(activeFrame, rankId);
    } else {
      requestStackTrace(rankId);
    }
  }
  void requestVariablesForReference(int rankId,
                                    int variablesReference) override {
    requestVariables(rankId, variablesReference);
  }

  /** @brief Routes child inspection for @p parentExpression through DAP `variables` via its varRef. */
  void requestVariableChildren(int rank, const QString& parentExpression) override;

  /** @brief Evaluates @p expression in the active stack frame of @p rankId. */
  void evaluateExpression(int rankId, const QString& expression) override;

  static constexpr int kMaxDapMemoryReadBytes = 32 * 1024 * 1024;

  /** @brief Reads @p count bytes at @p memoryReference on @p rankId (using `NativeMemoryReader` when > 1 KB). */
  void readMemory(int rankId, const QString& memoryReference, int count) override;

  /** @brief Evaluates pointer @p expression and reads a `rows x cols` double matrix for heatmap rendering. */
  void requestHeatmapRender(int rankId,
                            const QString& expression,
                            int rows,
                            int cols);

  /** @brief Returns the cached top stack frame ID for @p rankId, or `-1` if unknown. */
  int activeFrameId(int rankId) const {
    return m_activeFrameIds.value(rankId, -1);
  }

  /** @brief Sends a DAP `next` (step-over) request for @p threadId. */
  void stepOver(int threadId) override;

  /** @brief Sends a DAP `stepIn` request for @p threadId. */
  void stepInto(int threadId) override;

  /** @brief Sends a DAP `stepOut` request for @p threadId (`<= 0` broadcasts across active threads). */
  void stepOut(int threadId) override {
    if (threadId > 0) {
      if (sendRequest(QStringLiteral("stepOut"), QJsonObject{{QStringLiteral("threadId"), threadId}}) > 0) {
        transitionToRunningState(threadId - 1);
      }
      return;
    }
    bool sentAny = false;
    for (int tid = 1; tid <= (std::max)(1, m_processCount); ++tid) {
      if (sendRequest(QStringLiteral("stepOut"), QJsonObject{{QStringLiteral("threadId"), tid}}) > 0) sentAny = true;
    }
    if (sentAny) transitionToRunningState(-1);
  }

  /** @brief Sends a machine-instruction granularity `stepIn` request for @p threadId. */
  void stepInstruction(int threadId) override;

  /** @brief Steps over one machine instruction via DAP `next` with `"instruction"` granularity (`rank < 0` broadcasts across active ranks). */
  void nextInstruction(int rank = -1) override {
    if (rank >= 0) {
      if (sendRequest(QStringLiteral("next"), QJsonObject{{QStringLiteral("threadId"), rank + 1}, {QStringLiteral("granularity"), QStringLiteral("instruction")}}) > 0) {
        transitionToRunningState(rank);
      }
      return;
    }
    bool sentAny = false;
    for (int tid = 1; tid <= (std::max)(1, m_processCount); ++tid) {
      if (sendRequest(QStringLiteral("next"), QJsonObject{{QStringLiteral("threadId"), tid}, {QStringLiteral("granularity"), QStringLiteral("instruction")}}) > 0) {
        sentAny = true;
      }
    }
    if (sentAny) transitionToRunningState(-1);
  }

  /** @brief Executes until `filePath:line` via LLDB-DAP REPL `thread until` fallback. */
  void runToCursor(const QString& filePath, int line, int rank = -1) override {
    if (isAdapterRunning() && !filePath.trimmed().isEmpty() && line > 0) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("thread until %1").arg(line));
  }

  /** @brief Executes until instruction @p address via LLDB-DAP REPL `thread until -a` fallback. */
  void runToAddress(uint64_t address, int rank = -1) override {
    if (isAdapterRunning() && address != 0ULL) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("thread until -a 0x%1").arg(address, 0, 16));
  }

  /** @brief Relocates PC to `filePath:line` via LLDB-DAP REPL `thread jump` fallback. */
  void jumpToLocation(const QString& filePath, int line, int rank = -1) override {
    if (isAdapterRunning() && !filePath.trimmed().isEmpty() && line > 0) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("thread jump --file \"%1\" --line %2").arg(filePath.trimmed()).arg(line));
  }

  /** @brief Relocates PC to @p address via LLDB-DAP REPL `register write pc` fallback. */
  void jumpToAddress(uint64_t address, int rank = -1) override {
    if (isAdapterRunning() && address != 0ULL) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("register write pc 0x%1").arg(address, 0, 16));
  }

  /** @brief Forces an immediate return via LLDB-DAP REPL `thread return` fallback. */
  void forceEarlyReturn(const QString& returnExpr = QString(), int rank = -1) override {
    if (!isAdapterRunning()) return;
    const QString expr = returnExpr.trimmed();
    sendDebuggerCommand((std::max)(0, rank), expr.isEmpty() ? QStringLiteral("thread return") : QStringLiteral("thread return %1").arg(expr));
  }

  /** @brief Sends a DAP `continue` request for @p threadId (`<= 0` honors `gl_scoped_continue_rank` or resumes all). */
  void continueExecution(int threadId) override;

  /** @brief Sends a DAP `pause` request for @p threadId (`<= 0` pauses all active ranks/threads). */
  void pauseExecution(int threadId) override;

  /** @brief Sends DAP `pause` across all active ranks/threads. */
  void haltAll() override {
    for (int tid = 1; tid <= (std::max)(1, m_processCount); ++tid)
      sendRequest(QStringLiteral("pause"), QJsonObject{{QStringLiteral("threadId"), tid}});
  }

  /** @brief Pauses 0-based MPI rank @p rankId (`< 0` pauses all ranks). */
  void pauseRank(int rankId) override { if (rankId < 0) haltAll(); else pauseExecution(rankId + 1); }

  /** @brief Sends a DAP `reverseContinue` request for 0-based MPI @p rank. */
  void reverseContinue(int rank) override {
    const int targetRank = (std::max)(0, rank);
    if (sendRequest(QStringLiteral("reverseContinue"), QJsonObject{{QStringLiteral("threadId"), targetRank + 1}}) > 0) {
      transitionToRunningState(targetRank);
    }
  }
  /** @brief Sends a statement-granularity DAP `stepBack` request for 0-based MPI @p rank. */
  void reverseStepOver(int rank) override {
    const int targetRank = (std::max)(0, rank);
    if (sendRequest(QStringLiteral("stepBack"), QJsonObject{{QStringLiteral("threadId"), targetRank + 1}, {QStringLiteral("granularity"), QStringLiteral("statement")}}) > 0) {
      transitionToRunningState(targetRank);
    }
  }
  /** @brief Sends a statement-granularity DAP `stepBack` request for 0-based MPI @p rank. */
  void reverseStepInto(int rank) override { reverseStepOver(rank); }
  /** @brief Sends an instruction-granularity DAP `stepBack` request for 0-based MPI @p rank. */
  void reverseStepInstruction(int rank) override {
    const int targetRank = (std::max)(0, rank);
    if (sendRequest(QStringLiteral("stepBack"), QJsonObject{{QStringLiteral("threadId"), targetRank + 1}, {QStringLiteral("granularity"), QStringLiteral("instruction")}}) > 0) {
      transitionToRunningState(targetRank);
    }
  }

  /** @brief Locates `lldb-dap` / `lldb-vscode` in `PATH` and launches a session for @p binaryPath. */
  void launchParallelSession(const QString& binaryPath, int ranks) override;

  /** @brief Launches a DAP session with explicit MPI launcher arguments @p mpiArgs. */
  void launchParallelSession(const QString& binaryPath,
                             int ranks,
                             const QString& mpiArgs) override;

  /** @brief Sets a source-line breakpoint (with optional @p condition) and syncs via `setBreakpoints`. */
  void setBreakpoint(const QString& file,
                     int line,
                     const QString& condition = QString(),
                     int rankFilter = -1) override;
  void removeBreakpoint(const QString& file, int line) override;

  /** @brief Updates breakpoint ignore count / logpoint metadata and re-syncs active DAP breakpoints. */
  void configureBreakpointOptions(const QString& file, int line, int ignoreCount, const QString& logMessage) override {
    IBackendCoordinator::configureBreakpointOptions(file, line, ignoreCount, logMessage);
    if (file.trimmed().isEmpty() || line <= 0) return;
    if (m_state == SessionState::Running || m_state == SessionState::Paused || m_state == SessionState::Queued) {
      sendFileBreakpoints(file);
    }
  }

  /** @brief Non-destructively toggles breakpoint enablement in DAP metadata and re-syncs active breakpoints. */
  void setBreakpointEnabled(const QString& filePath, int line, bool enabled) override {
    IBackendCoordinator::setBreakpointEnabled(filePath, line, enabled);
    if (!isAdapterRunning() || filePath.trimmed().isEmpty() || line <= 0) return;
    sendFileBreakpoints(filePath);
  }

  /** @brief Inserts a temporary breakpoint fallback in DAP mode. */
  void insertTemporaryBreakpoint(const QString& filePath, int line, const QString& condition = QString(), int targetRank = -1) override {
    IBackendCoordinator::insertTemporaryBreakpoint(filePath, line, condition, targetRank);
    setBreakpoint(filePath, line, condition, targetRank);
  }

  /** @brief Inserts a regex symbol breakpoint via LLDB-DAP REPL `breakpoint set -r` fallback. */
  void insertRegexBreakpoint(const QString& regexPattern) override {
    const QString pat = regexPattern.trimmed();
    if (!isAdapterRunning() || pat.isEmpty() || pat.contains(QLatin1Char('\n')) || pat.contains(QLatin1Char('\r'))) return;
    QString esc = pat; esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
    sendDebuggerCommand(0, QStringLiteral("breakpoint set -r \"%1\"").arg(esc));
  }

  /** @brief Stores hit command list metadata for DAP sessions. */
  void setBreakpointCommands(const QString& filePath, int line, const QStringList& commands) override {
    IBackendCoordinator::setBreakpointCommands(filePath, line, commands);
  }

  /** @brief Clears all active breakpoints across tracked source files. */
  void clearBreakpoints() override;

  /** @brief Modifies a live variable or lvalue @p expression to @p newValue on @p rank via DAP `setVariable` / `setExpression`. */
  void writeVariableValue(int rank, const QString& expression, const QString& newValue) override;

  /** @brief Modifies CPU register @p regName to @p newValue on @p rank via LLDB-DAP `register write`. */
  void writeRegisterValue(int rank, const QString& regName, const QString& newValue) override;

  /** @brief Returns `"lldb-dap"` as the active debugger engine identifier. */
  QString activeEngineName() const override {
    return QStringLiteral("lldb-dap");
  }

  /** @brief Pre-validates `lldb-dap`/`lldb-vscode` (and MPI launcher when `ranks > 1`) before UI launch. */
  bool validateLaunchEnvironment(int ranks, QString* outError = nullptr) const override;

  /** @brief Writes raw bytes to live inferior memory at @p address via DAP `writeMemory`. */
  void writeMemory(int rankId, uint64_t address, const QByteArray& data) override {
    Q_UNUSED(rankId);
    if (isAdapterRunning() && !data.isEmpty()) {
      sendRequest(QStringLiteral("writeMemory"),
                  QJsonObject{{QStringLiteral("memoryReference"), QStringLiteral("0x%1").arg(address, 0, 16)},
                              {QStringLiteral("data"), QString::fromLatin1(data.toBase64())}});
    }
  }

  /** @brief Returns the OS PID mapped to @p rank, or `0` if unmapped. */
  qint64 pidForRank(int rank) const override {
    return static_cast<qint64>(m_rankToPid.value(rank, 0));
  }

  /** @brief Attaches an `lldb-dap` session to a running local OS process @p pid. */
  bool attachToProcess(qint64 pid) override;

  /** @brief Attaches an `lldb-dap` session to one or more running `ProcessEntry` targets. */
  bool attachToProcesses(const QList<gridlock::ProcessEntry>& targets);

  /** @brief Returns the path to the target binary for the active session. */
  QString currentBinaryPath() const override { return m_currentBinaryPath; }

  /** @brief Returns the number of MPI ranks configured for the session. */
  int processCount() const override { return m_processCount; }

  /** @brief Queries DAP `threads` and 64-frame `stackTrace` for @p rank. */
  void requestStackAndThreads(int rank) override;

  /** @brief Switches active DAP thread/frame on @p rank and refreshes `scopes` -> `variables` + `Registers`. */
  void selectStackFrame(int rank, int threadId, int frameLevel) override;

  /** @brief Scrubs @p command via `MiSanitizer` and evaluates it in DAP `"repl"` context. */
  void sendDebuggerCommand(int rank, const QString& command) override;

  /** @brief Queries `dataBreakpointInfo` and arms a DAP hardware data breakpoint on @p expression. */
  void setDataWatchpoint(const QString& expression,
                         WatchpointAccessMode mode,
                         int rankFilter = -1) override;

  /** @brief Removes an active DAP hardware data breakpoint matching @p expression. */
  void removeDataWatchpoint(const QString& expression) override;

  /** @brief Safe no-op signal disposition handler for `lldb-dap` sessions. */
  void setSignalDisposition(const QString& signalName, SignalDispositionFlags flags) override;
  /** @brief Safe no-op signal disposition table query for `lldb-dap` sessions. */
  void requestSignalDispositions() override;
  /** @brief Safe no-op catchpoint insertion handler for `lldb-dap` sessions. */
  void insertCatchpoint(const CatchpointSpec& spec) override;
  /** @brief Safe no-op catchpoint removal handler for `lldb-dap` sessions. */
  void removeCatchpoint(int gdbId) override;

  /**
   * @brief Dispatches an asynchronous `NativeMemoryReader::readDoubles` read guarded by `QPointer<DapCoordinator>`
   *        and `Qt::QueuedConnection` so destroying the coordinator mid-read never dereferences freed `this`.
   */
  void dispatchAsyncHeatmapRead(pid_t pid, uintptr_t baseAddress, int rows, int cols);

 signals:
  /** @brief Emitted when @p rankId stops due to @p reason (e.g., `"breakpoint"`, `"step"`). */
  void executionStopped(int rankId, const QString& reason);

  /** @brief Emitted for every parsed JSON message received from the adapter. */
  void messageReceived(const QJsonObject& message);

  /** @brief Emitted when `scopes` arrive for @p rankId. */
  void scopesUpdated(int rankId, const QJsonArray& scopes);

  /** @brief Emitted when `variables` arrive for @p parentVarRef on @p rankId. */
  void localsUpdated(int rankId, int parentVarRef, const QJsonArray& variables);

  /** @brief Emitted when a 2D `double` matrix has been transferred for the heatmap widget. */
  void heatmapDataReady(const std::vector<double>& data, int rows, int cols);

  /** @brief Emitted once the child adapter process has started. */
  void adapterStarted();

  /** @brief Emitted when the child adapter process exits. */
  void adapterExited(int exitCode, QProcess::ExitStatus exitStatus);

  /** @brief Emitted when `QProcess` encounters a launch or transport error. */
  void errorOccurred(const QString& errorString);

  /** @brief Emitted when a pending outbound DAP request expires without an adapter response. */
  void requestTimedOut(int seq, const QString& command, const QString& errorMessage);

  /** @brief Emitted whenever `m_state` transitions to @p newState. */
  void stateChanged(SessionState newState);

 private slots:
  /** @brief Reads available bytes from `m_process` stdout and forwards to `processRawData()`. */
  void readyReadStandardOutput();
  /** @brief Handles `QProcess::errorOccurred` from the adapter process. */
  void handleProcessError(QProcess::ProcessError error);
  /** @brief Handles `QProcess::finished` from the adapter process. */
  void handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

 protected slots:
  /** @brief Dispatches a parsed DAP `response` or `event` JSON object on the main thread. */
  void handleMessage(const QJsonObject& message);

 protected:
  /** @brief Frames @p message with `Content-Length` and writes it to the adapter. */
  virtual void sendRawMessage(const QJsonObject& message);
  /** @brief Returns `true` if the adapter process is currently running. */
  virtual bool isAdapterRunning() const;
  /** @brief Writes raw framed bytes to the adapter's stdin pipe. */
  virtual void writeToAdapter(const QByteArray& data);

  SessionState m_state = SessionState::Disconnected; ///< Current session lifecycle state.
  int m_processCount = 0;                            ///< Number of MPI ranks in the session.
  QHash<int, pid_t> m_rankToPid;                      ///< Maps zero-based rank ID to OS `pid_t`.

 private:
  /** @brief Connects `m_process` stdout, error, finished, and started signals to this coordinator. */
  void bindProcessSignals();
  /** @brief Clears all pending outbound request tracking maps and stops the timeout sweep timer. */
  void clearPendingRequests();
  /** @brief Resets all per-session runtime state (Slurm job ID, PIDs, frames, watchpoints, pending requests). */
  void resetSessionState();
  /** @brief Transmits the consolidated `setDataBreakpoints` array to the active DAP adapter. */
  void syncDataBreakpoints();
  /** @brief Serializes and transmits all enabled breakpoints for @p filePath with condition, hitCondition, and logMessage. */
  void sendFileBreakpoints(const QString& filePath);
  /** @brief Invalidates cached active frame IDs (for @p rankId, or all ranks when `< 0`). */
  void invalidateActiveFrames(int rankId = -1);
  /** @brief Invalidates cached frame handles and transitions `Paused` sessions back to `Running`. */
  void transitionToRunningState(int rankId = -1);

  struct PendingDapRequest {
    QString command;
    qint64 deadlineMs = 0;
    std::function<void(const QString&)> onTimeout;
  };

  QProcess* m_process = nullptr;                     ///< Underlying `lldb-dap` child process.
  gridlock::core::JsonRpcFramer m_framer;            ///< Bounded receive framer for partial DAP frames.
  std::atomic<int> m_sequenceNumber{1};              ///< Monotonic DAP `seq` counter.
  QHash<QString, QList<int>> m_breakpoints;           ///< Active breakpoints keyed by source file path.
  QHash<int, int> m_stackTraceRequests;               ///< Maps `request_seq` to `rankId`.
  QHash<int, int> m_scopesRequests;                   ///< Maps `request_seq` to `rankId`.
  QHash<int, std::pair<int, int>> m_variablesRequests;    ///< Maps `request_seq` to `(rankId, varRef)`.
  QHash<int, std::pair<int, QString>> m_varChildRequests; ///< Maps `request_seq` to `(rankId, parentExpr)`.
  QHash<int, int> m_registersRequests;                ///< Maps `request_seq` to `rankId`.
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
  QHash<int, std::pair<int, QString>> m_evaluateRequests; ///< Maps `request_seq` to `(rankId, expr)`.
  QHash<int, int> m_replRequests;                     ///< Maps `request_seq` to REPL target `rankId`.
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

  int m_slurmJobId = -1;       ///< Active SLURM job ID parsed from target output, or `-1`.
  qint64 m_pendingAttachPid = 0; ///< Target local OS PID queued for DAP `attach` after `initialize`.
  bool m_isAttachedSession = false; ///< True when the active session attached to external OS process(es).
  QString m_currentBinaryPath; ///< Filesystem path of the target binary being debugged.
  QHash<QString, QHash<int, QString>> m_breakpointConditions; ///< Optional conditional expressions per `(file, line)`.
  QHash<int, PendingDapRequest> m_pendingRequests; ///< Pending outbound DAP requests keyed by `seq`.
  QElapsedTimer m_requestClock;                   ///< Monotonic clock for per-request timeout deadlines.
  QTimer* m_requestTimeoutTimer = nullptr;        ///< Periodic sweep timer for expired outbound DAP requests.
  std::chrono::milliseconds m_requestTimeout = std::chrono::milliseconds(15000); ///< Default per-request DAP timeout (15,000 ms).
  bool m_shuttingDown = false; ///< Suppresses async adapter callbacks while stopping or destroying.
};
