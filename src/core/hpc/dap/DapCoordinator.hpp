// Debug Adapter Protocol (DAP) coordinator for `lldb-dap` / `lldb-vscode`
// sessions.
//
// Implements `IBackendCoordinator` over `Content-Length`-framed JSON-RPC
// (`JsonRpcFramer`), mapping MPI rank `r` to DAP `threadId = r + 1`, tracking
// per-request deadlines via `sweepExpiredRequests()`, and accelerating reads
// larger than 1 KiB with Linux `process_vm_readv` (`NativeMemoryReader`).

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

// Lifecycle state machine of a `DapCoordinator` debugging session.
enum class SessionState {
  // No DAP adapter process is running.
  Disconnected,
  // `lldb-dap` has been spawned and is completing the `initialize` handshake.
  Launching,
  // Remote job is queued inside a Slurm batch allocation.
  Queued,
  // Target program is actively executing under the adapter.
  Running,
  // One or more target threads or ranks have halted on a `stopped` event.
  Paused,
  // Session teardown (`disconnect` / `scancel`) is underway.
  Terminating
};

// Concrete `IBackendCoordinator` driving an `lldb-dap` / `lldb-vscode` child
// process over framed JSON-RPC.
//
// Outbound requests carry monotonic atomic sequence numbers (`m_sequenceNumber`)
// and per-request expiration deadlines swept periodically so hung adapters fail
// cleanly instead of wedging UI drawers. Operations without native DAP request
// equivalents (`runToCursor`, `jumpToLocation`, `forceEarlyReturn`, regex
// breakpoints) fall back through sanitized LLDB `"repl"` evaluations, while
// GDB-only features (POSIX signal matrices, syscall/fork catchpoints, CoW
// checkpoints) are intentionally no-ops gated by `BackendCapabilities`.
class DapCoordinator : public IBackendCoordinator {
  Q_OBJECT

 public:
  // Constructs the DAP coordinator and wires `QProcess` and timeout timers.
  explicit DapCoordinator(QObject* parent = nullptr);

  // Disconnects adapter signals and terminates any running `lldb-dap` child.
  ~DapCoordinator() override;

  // Resolves and verifies the configured or explicit `lldb-dap` binary before
  // spawning, writing diagnostic details to `outError` on failure.
  static QString resolveAdapterExecutable(const QString& explicitProgram = QString(),
                                          QString* outError = nullptr);

  // Spawns the DAP adapter executable at `program`.
  void startAdapter(const QString& program);

  // Terminates or kills the running DAP adapter process.
  void stopAdapter();

  // Sends the initial DAP `initialize` handshake request.
  void initializeAdapter();

  // Sends a framed DAP `command` with `arguments` and optional `onTimeout`
  // callback, returning the assigned positive `seq` (`0` if adapter is closed).
  int sendRequest(const QString& command,
                  const QJsonObject& arguments = QJsonObject(),
                  std::function<void(const QString&)> onTimeout = {});

  // Configures per-request timeout expiration (`15,000 ms` default; `<= 0`
  // disables timeout sweeping).
  void setRequestTimeout(std::chrono::milliseconds timeout);
  // Returns the configured per-request timeout duration.
  std::chrono::milliseconds requestTimeout() const { return m_requestTimeout; }
  // Returns the count of currently tracked in-flight outbound DAP requests.
  int pendingRequestCount() const { return m_pendingRequests.size(); }
  // Sweeps expired outbound DAP requests, invoking their timeout callbacks and
  // emitting `requestTimedOut()`, and returns the number expired.
  int sweepExpiredRequests();

  // Feeds raw adapter stdout bytes through `JsonRpcFramer` and dispatches each
  // complete JSON message.
  void processRawData(const QByteArray& data);

  // Returns the count of incomplete framed bytes currently buffered.
  qsizetype bufferedBytes() const { return m_framer.bufferedBytes(); }

  // Returns true when opt-in `GRIDLOCK_DAP_TRACE` wire tracing is enabled.
  static bool isTraceLoggingEnabled();

  // Cancels any active Slurm job, sends `disconnect`, and stops the adapter.
  void terminateSession() override;

  // Stops the adapter session, suppressing UI reset emissions when
  // `silentShutdown` is true.
  void stopSession(bool silentShutdown = false);

  // Dispatches a detached non-blocking `scancel <jobId>` subprocess without
  // stalling the GUI thread.
  static bool cancelSlurmJobDetached(int jobId, const QString& scancelExecutable = QStringLiteral("scancel"));

  // Toggles a source breakpoint at `file:line` and syncs via `setBreakpoints`.
  void toggleBreakpoint(const QString& file, int line);
  // Requests the call stack (`stackTrace`) for `rankId`.
  void requestStackTrace(int rankId);
  // Requests variable scopes (`scopes`) for `frameId` on `rankId`.
  void requestScopes(int frameId, int rankId);
  // Requests child variables (`variables`) for `variablesReference` on `rankId`.
  void requestVariables(int rankId, int variablesReference);

  // Queries local variables by requesting scopes for the cached active frame or
  // fetching a fresh stack trace if none is cached.
  void requestFrameLocals(int rankId) override {
    const int activeFrame = activeFrameId(rankId);
    if (activeFrame >= 0) {
      requestScopes(activeFrame, rankId);
    } else {
      requestStackTrace(rankId);
    }
  }
  // Forwards DAP `variablesReference` child expansion to `requestVariables()`.
  void requestVariablesForReference(int rankId,
                                    int variablesReference) override {
    requestVariables(rankId, variablesReference);
  }

  // Expands composite `parentExpression` children on `rank` via its DAP
  // `variablesReference`.
  void requestVariableChildren(int rank, const QString& parentExpression) override;
  // Evaluates `expression` in the active frame of `rankId`.
  void evaluateExpression(int rankId, const QString& expression) override;

  // Maximum permitted single memory read size (`32 MiB`).
  static constexpr int kMaxDapMemoryReadBytes = 32 * 1024 * 1024;

  // Reads `count` bytes from `memoryReference` on `rankId`, taking the
  // `NativeMemoryReader` (`process_vm_readv`) fast path when `count > 1024` and
  // a local PID is mapped.
  void readMemory(int rankId, const QString& memoryReference, int count) override;

  // Evaluates pointer `expression` and reads a `rows x cols` double matrix for
  // heatmap rendering.
  void requestHeatmapRender(int rankId,
                            const QString& expression,
                            int rows,
                            int cols);

  // Returns the cached active DAP `frameId` for `rankId`, or `-1` if unknown.
  int activeFrameId(int rankId) const {
    return m_activeFrameIds.value(rankId, -1);
  }

  // Sends DAP `next` (step over) for 1-based `threadId`.
  void stepOver(int threadId) override;
  // Sends DAP `stepIn` for 1-based `threadId`.
  void stepInto(int threadId) override;
  // Sends DAP `stepOut` for 1-based `threadId` (`<= 0` broadcasts across ranks).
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
  // Sends instruction-granularity DAP `stepIn` for `threadId`.
  void stepInstruction(int threadId) override;
  // Sends instruction-granularity DAP `next` for `rank` (`< 0` broadcasts).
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
  // Executes until `filePath:line` via LLDB REPL `thread until`.
  void runToCursor(const QString& filePath, int line, int rank = -1) override {
    if (isAdapterRunning() && !filePath.trimmed().isEmpty() && line > 0) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("thread until %1").arg(line));
  }
  // Executes until virtual `address` via LLDB REPL `thread until -a`.
  void runToAddress(uint64_t address, int rank = -1) override {
    if (isAdapterRunning() && address != 0ULL) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("thread until -a 0x%1").arg(address, 0, 16));
  }
  // Relocates PC to `filePath:line` via LLDB REPL `thread jump`.
  void jumpToLocation(const QString& filePath, int line, int rank = -1) override {
    if (isAdapterRunning() && !filePath.trimmed().isEmpty() && line > 0) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("thread jump --file \"%1\" --line %2").arg(filePath.trimmed()).arg(line));
  }
  // Relocates PC to `address` via LLDB REPL `register write pc`.
  void jumpToAddress(uint64_t address, int rank = -1) override {
    if (isAdapterRunning() && address != 0ULL) sendDebuggerCommand((std::max)(0, rank), QStringLiteral("register write pc 0x%1").arg(address, 0, 16));
  }
  // Forces early return via LLDB REPL `thread return`.
  void forceEarlyReturn(const QString& returnExpr = QString(), int rank = -1) override {
    if (!isAdapterRunning()) return;
    const QString expr = returnExpr.trimmed();
    sendDebuggerCommand((std::max)(0, rank), expr.isEmpty() ? QStringLiteral("thread return") : QStringLiteral("thread return %1").arg(expr));
  }

  // Sends DAP `continue` for `threadId` (`<= 0` honors
  // `gl_scoped_continue_rank` or resumes all threads).
  void continueExecution(int threadId) override;
  // Sends DAP `pause` for `threadId` (`<= 0` pauses all threads).
  void pauseExecution(int threadId) override;
  // Sends DAP `pause` across all active ranks/threads.
  void haltAll() override {
    for (int tid = 1; tid <= (std::max)(1, m_processCount); ++tid)
      sendRequest(QStringLiteral("pause"), QJsonObject{{QStringLiteral("threadId"), tid}});
  }
  // Pauses zero-based `rankId` (`< 0` halts all ranks).
  void pauseRank(int rankId) override { if (rankId < 0) haltAll(); else pauseExecution(rankId + 1); }

  // Sends DAP `reverseContinue` for zero-based `rank`.
  void reverseContinue(int rank) override {
    const int targetRank = (std::max)(0, rank);
    if (sendRequest(QStringLiteral("reverseContinue"), QJsonObject{{QStringLiteral("threadId"), targetRank + 1}}) > 0) {
      transitionToRunningState(targetRank);
    }
  }
  // Sends statement-granularity DAP `stepBack` for zero-based `rank`.
  void reverseStepOver(int rank) override {
    const int targetRank = (std::max)(0, rank);
    if (sendRequest(QStringLiteral("stepBack"), QJsonObject{{QStringLiteral("threadId"), targetRank + 1}, {QStringLiteral("granularity"), QStringLiteral("statement")}}) > 0) {
      transitionToRunningState(targetRank);
    }
  }
  // Forwards reverse step-into to `reverseStepOver(rank)`.
  void reverseStepInto(int rank) override { reverseStepOver(rank); }
  // Sends instruction-granularity DAP `stepBack` for zero-based `rank`.
  void reverseStepInstruction(int rank) override {
    const int targetRank = (std::max)(0, rank);
    if (sendRequest(QStringLiteral("stepBack"), QJsonObject{{QStringLiteral("threadId"), targetRank + 1}, {QStringLiteral("granularity"), QStringLiteral("instruction")}}) > 0) {
      transitionToRunningState(targetRank);
    }
  }

  // Launches an `lldb-dap` session for `binaryPath` across `ranks`.
  void launchParallelSession(const QString& binaryPath, int ranks) override;
  // Launches an `lldb-dap` session with explicit `mpiArgs`.
  void launchParallelSession(const QString& binaryPath,
                             int ranks,
                             const QString& mpiArgs) override;

  // Sets a source breakpoint at `file:line` and syncs via `setBreakpoints`.
  void setBreakpoint(const QString& file,
                     int line,
                     const QString& condition = QString(),
                     int rankFilter = -1) override;
  // Removes the source breakpoint at `file:line` and resyncs `setBreakpoints`.
  void removeBreakpoint(const QString& file, int line) override;
  // Updates ignore count and logpoint metadata and resyncs active breakpoints.
  void configureBreakpointOptions(const QString& file, int line, int ignoreCount, const QString& logMessage) override {
    IBackendCoordinator::configureBreakpointOptions(file, line, ignoreCount, logMessage);
    if (file.trimmed().isEmpty() || line <= 0) return;
    if (m_state == SessionState::Running || m_state == SessionState::Paused || m_state == SessionState::Queued) {
      sendFileBreakpoints(file);
    }
  }
  // Toggles breakpoint enablement and resyncs `setBreakpoints` for `filePath`.
  void setBreakpointEnabled(const QString& filePath, int line, bool enabled) override {
    IBackendCoordinator::setBreakpointEnabled(filePath, line, enabled);
    if (!isAdapterRunning() || filePath.trimmed().isEmpty() || line <= 0) return;
    sendFileBreakpoints(filePath);
  }
  // Inserts a temporary breakpoint fallback in DAP mode.
  void insertTemporaryBreakpoint(const QString& filePath, int line, const QString& condition = QString(), int targetRank = -1) override {
    IBackendCoordinator::insertTemporaryBreakpoint(filePath, line, condition, targetRank);
    setBreakpoint(filePath, line, condition, targetRank);
  }
  // Installs a regex symbol breakpoint via LLDB REPL `breakpoint set -r`.
  void insertRegexBreakpoint(const QString& regexPattern) override {
    const QString pat = regexPattern.trimmed();
    if (!isAdapterRunning() || pat.isEmpty() || pat.contains(QLatin1Char('\n')) || pat.contains(QLatin1Char('\r'))) return;
    QString esc = pat; esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
    sendDebuggerCommand(0, QStringLiteral("breakpoint set -r \"%1\"").arg(esc));
  }
  // Persists hit command list metadata for DAP sessions.
  void setBreakpointCommands(const QString& filePath, int line, const QStringList& commands) override {
    IBackendCoordinator::setBreakpointCommands(filePath, line, commands);
  }
  // Clears all tracked breakpoints across source files.
  void clearBreakpoints() override;

  // Modifies lvalue `expression` to `newValue` via DAP `setVariable` /
  // `setExpression`.
  void writeVariableValue(int rank, const QString& expression, const QString& newValue) override;
  // Modifies register `regName` via LLDB REPL `register write`.
  void writeRegisterValue(int rank, const QString& regName, const QString& newValue) override;
  // Returns `"lldb-dap"`.
  QString activeEngineName() const override {
    return QStringLiteral("lldb-dap");
  }
  // Pre-validates `lldb-dap`/`lldb-vscode` (and MPI launcher when `ranks > 1`).
  bool validateLaunchEnvironment(int ranks, QString* outError = nullptr) const override;
  // Writes raw `data` bytes to `address` via base64-encoded DAP `writeMemory`.
  void writeMemory(int rankId, uint64_t address, const QByteArray& data) override {
    Q_UNUSED(rankId);
    if (isAdapterRunning() && !data.isEmpty()) {
      sendRequest(QStringLiteral("writeMemory"),
                  QJsonObject{{QStringLiteral("memoryReference"), QStringLiteral("0x%1").arg(address, 0, 16)},
                              {QStringLiteral("data"), QString::fromLatin1(data.toBase64())}});
    }
  }
  // Returns the OS PID mapped to `rank`, or `0` if unmapped.
  qint64 pidForRank(int rank) const override {
    return static_cast<qint64>(m_rankToPid.value(rank, 0));
  }
  // Attaches an `lldb-dap` session to running local OS process `pid`.
  bool attachToProcess(qint64 pid) override;
  // Attaches an `lldb-dap` session to discovered `ProcessEntry` targets.
  bool attachToProcesses(const QList<gridlock::ProcessEntry>& targets);
  // Returns the target binary path for the active session.
  QString currentBinaryPath() const override { return m_currentBinaryPath; }
  // Returns the configured MPI rank count.
  int processCount() const override { return m_processCount; }
  // Queries DAP `threads` and 64-frame `stackTrace` for `rank`.
  void requestStackAndThreads(int rank) override;
  // Switches active DAP thread and frame on `rank`, refreshing scopes,
  // variables, and registers.
  void selectStackFrame(int rank, int threadId, int frameLevel) override;
  // Sanitizes `command` via `MiSanitizer` and evaluates it in DAP `"repl"`
  // context.
  void sendDebuggerCommand(int rank, const QString& command) override;
  // Queries `dataBreakpointInfo` and arms a DAP hardware data breakpoint.
  void setDataWatchpoint(const QString& expression,
                         WatchpointAccessMode mode,
                         int rankFilter = -1) override;
  // Removes an active DAP hardware data breakpoint matching `expression`.
  void removeDataWatchpoint(const QString& expression) override;
  // Unsupported no-op under `lldb-dap` (advertised via `BackendCapabilities`).
  void setSignalDisposition(const QString& signalName, SignalDispositionFlags flags) override;
  // Unsupported no-op under `lldb-dap`.
  void requestSignalDispositions() override;
  // Unsupported no-op under `lldb-dap`.
  void insertCatchpoint(const CatchpointSpec& spec) override;
  // Unsupported no-op under `lldb-dap`.
  void removeCatchpoint(int gdbId) override;

  // Dispatches an asynchronous `NativeMemoryReader::readDoubles()` read on a
  // worker thread guarded by `QPointer<DapCoordinator>` and
  // `Qt::QueuedConnection` so destroying the coordinator mid-read is safe.
  void dispatchAsyncHeatmapRead(pid_t pid, uintptr_t baseAddress, int rows, int cols);

 signals:
  // Emitted when `rankId` halts due to `reason` (`"breakpoint"`, `"step"`,
  // etc.).
  void executionStopped(int rankId, const QString& reason);
  // Emitted for every parsed DAP JSON message received from the adapter.
  void messageReceived(const QJsonObject& message);
  // Emitted when `scopes` arrive for `rankId`.
  void scopesUpdated(int rankId, const QJsonArray& scopes);
  // Emitted when `variables` arrive for `parentVarRef` on `rankId`.
  void localsUpdated(int rankId, int parentVarRef, const QJsonArray& variables);
  // Emitted when an async heatmap `double` matrix read completes.
  void heatmapDataReady(const std::vector<double>& data, int rows, int cols);
  // Emitted once the child adapter process enters `Running` state.
  void adapterStarted();
  // Emitted when the child adapter process exits.
  void adapterExited(int exitCode, QProcess::ExitStatus exitStatus);
  // Emitted on `QProcess` launch, framing, or transport error.
  void errorOccurred(const QString& errorString);
  // Emitted when a pending outbound DAP request expires without a response.
  void requestTimedOut(int seq, const QString& command, const QString& errorMessage);
  // Emitted whenever `m_state` transitions to `newState`.
  void stateChanged(SessionState newState);

 private slots:
  void readyReadStandardOutput();
  void handleProcessError(QProcess::ProcessError error);
  void handleProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);

 protected slots:
  // Dispatches a parsed DAP `response` or `event` JSON object on the GUI thread.
  void handleMessage(const QJsonObject& message);

 protected:
  // Frames `message` with `Content-Length` and writes it to the adapter.
  virtual void sendRawMessage(const QJsonObject& message);
  // Returns true when the child adapter process is currently running.
  virtual bool isAdapterRunning() const;
  // Writes raw framed bytes to the adapter's stdin pipe.
  virtual void writeToAdapter(const QByteArray& data);

  // Current session lifecycle state.
  SessionState m_state = SessionState::Disconnected;
  // Number of MPI ranks configured for this session.
  int m_processCount = 0;
  // Maps zero-based rank ID to OS `pid_t`.
  QHash<int, pid_t> m_rankToPid;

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
