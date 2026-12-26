/// @file GdbRankCoordinator.hpp
/// @brief Multi-rank GDB/MI3 session coordinator managing `mpiexec`/Slurm launchers and
/// per-rank `gdb --interpreter=mi3` worker pipes.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>

#include "../../../RankState.hpp"
#include "GdbMiParser.hpp"
#include "GdbMiTranscriptRecorder.hpp"
#include "../IBackendCoordinator.hpp"
#include "../system/ProcessScanner.hpp"

namespace gridlock {

/// @brief Orchestrates parallel MPI, local-attach, and `gdbserver` remote debugging
/// sessions over per-rank GDB/MI3 channels.
///
/// @par State & Protocol Invariants
/// Owns one `RankProcess` entry per rank (either a direct `QProcess` for local
/// attach/remote sessions or named FIFOs + `QSocketNotifier` wrapped by
/// `mpiexec` for multi-rank MPI launches). Guards all asynchronous callbacks with
/// monotonic `m_sessionGeneration` (`isRankValidForGen`) so late signals from
/// torn-down sessions cannot mutate a restarted session. When a subset of ranks
/// enters `MPI_Finalize()` while peers stop at a breakpoint,
/// `scheduleSiblingFinalizeProbe()` inspects still-running siblings after a
/// short settle window and transitions them to `RankExecutionState::Finalizing`
/// anchored at their nearest user frame.
class GdbRankCoordinator : public IBackendCoordinator {
  Q_OBJECT

 public:
  /// @brief Constructs an idle GDB/MI3 coordinator owned by `parent`.
  explicit GdbRankCoordinator(QObject* parent = nullptr);
  /// @brief Terminates all child GDB workers, closes FIFO descriptors, and cleans up temporary FIFO directories.
  ~GdbRankCoordinator() override;

  /// @brief Alias forwarding to `launchParallelSession(executable, rankCount)`.
  void startDebugSession(int rankCount, const QString& executable);
  /// @brief Launches `executable` across `rankCount` ranks under the configured MPI launcher (or direct `gdb` when `rankCount <= 1`).
  void launchParallelSession(const QString& executable, int rankCount) override;
  /// @brief Launches `executable` across `rankCount` ranks with explicit `mpiArgs`.
  void launchParallelSession(const QString& executable, int rankCount, const QString& mpiArgs) override;
  /// @brief Optional pre-launch callback invoked before spawning MPI/local GDB processes.
  using LaunchHookCallback = std::function<void(const QString& targetPath,
                                                const QString& workingDir,
                                                int32_t rankCount,
                                                uint32_t launchFlags,
                                                QProcessEnvironment& env,
                                                QStringList& wrapperArgs,
                                                QStringList& targetArgs)>;
  /// @brief Installs a pre-launch hook callback used by Plugin ABI v2.1 `register_launch_hook`.
  void setLaunchHookCallback(LaunchHookCallback cb) { m_launchHookCallback = std::move(cb); }
  /// @brief Returns the target inferior OS PID for `rank`, or `0` if unavailable.
  qint64 pidForRank(int rank) const override;
  /// @brief Returns the `gdb` worker OS PID for `rank` (reading `r<N>.pid` for FIFO launches), or `0` if unavailable.
  qint64 gdbWorkerPidForRank(int rank) const;
  /// @brief Returns true if `rank` is alive and eligible for collective coordination (not crashed, exited, or errored).
  bool isRankActiveForCoordination(int rank) const noexcept;
  /// @brief Attaches a single local GDB/MI3 session to running process `pid`.
  bool attachToProcess(qint64 pid) override;
  /// @brief Attaches parallel GDB/MI3 sessions to multiple local OS `pids`.
  bool attachToPids(const QList<qint64>& pids);
  /// @brief Attaches parallel GDB/MI3 sessions to discovered `ProcessEntry` targets.
  bool attachToProcesses(const QList<ProcessEntry>& targets);
  /// @brief Connects parallel GDB/MI3 sessions to remote `gdbserver` `targets`.
  bool attachToRemoteTargets(const QList<RemoteTargetSpec>& targets);
  /// @brief Loads a post-mortem core dump via GDB/MI3 `-target-select core`.
  bool loadCoreDump(const QString& coreFilePath,
                    const QString& executablePath = QString(),
                    QString* outError = nullptr) override;
  /// @brief Configures GDB thread scheduler-locking (`off`, `on`, `step`, `replay`) across ranks.
  bool setSchedulerLockingMode(const QString& mode, QString* outError = nullptr) override;
  /// @brief Returns the currently configured scheduler-locking mode.
  QString schedulerLockingMode() const { return m_schedulerLockingMode; }
  /// @brief Returns `"gdb"`.
  QString activeEngineName() const override { return QStringLiteral("gdb"); }
  /// @brief Pre-validates `gdb` and MPI launcher availability prior to spawning ranks.
  bool validateLaunchEnvironment(int ranks, QString* outError = nullptr) const override;
  /// @brief Computes a sanitized `LD_LIBRARY_PATH` prepending the MPI library directory sibling to `mpiBinPath` so `libmpi.so` resolves reliably.
  static QString resolveMpiLdLibraryPath(
      const QProcessEnvironment& env,
      const QString& mpiBinPath,
      const QStringList& systemOpenMpiLibCandidates = {
          QStringLiteral("/usr/lib64/openmpi/lib"),
          QStringLiteral("/usr/lib/openmpi/lib")});

  /// @brief Builds base GDB CLI arguments ending with `--interpreter=mi3`, always disabling auto-load
  ///        (and disabling `local-gdbinit` when `loadUserGdbInit` is true, or passing `--nx` when false).
  static QStringList buildGdbBaseArgs(bool loadUserGdbInit = false);

  /// @brief Merges newline-delimited HPC and launch-config environment overrides (`projectEnvRaw` takes precedence over `hpcEnvRaw`).
  static QHash<QString, QString> mergeUserLaunchEnvironment(const QString& hpcEnvRaw,
                                                            const QString& projectEnvRaw);

  /// @brief Trust-aware launch environment resolver: ignores workspace `projectEnvRaw` when `workspaceTrusted` is false.
  static QHash<QString, QString> resolveEffectiveLaunchEnvironment(const QString& hpcEnvRaw,
                                                                   const QString& projectEnvRaw,
                                                                   bool workspaceTrusted,
                                                                   bool* outBlockedUntrusted = nullptr);

  /// @brief Trust-aware MPI extra-args resolver: drops workspace `customMpiArgs` when `workspaceTrusted` is false.
  static QString resolveEffectiveMpiArgs(const QString& customMpiArgs,
                                         bool workspaceTrusted,
                                         bool* outBlockedUntrusted = nullptr);

  /// @brief Formats sorted `-gdb-set environment KEY=VALUE` MI commands for `envMap`, skipping unsafe control-character entries.
  static QStringList buildGdbSetEnvironmentCommands(const QHash<QString, QString>& envMap);

  /// @brief Returns the bounded GDB/MI session transcript recorder.
  core::GdbMiTranscriptRecorder& miTranscriptRecorder() noexcept { return m_miTranscript; }
  /// @brief Returns the transcript recorder (const overload).
  const core::GdbMiTranscriptRecorder& miTranscriptRecorder() const noexcept { return m_miTranscript; }
  /// @brief Exports the session's path- and credential-sanitized GDB/MI transcript.
  QString exportSanitizedMiTrace() const { return m_miTranscript.exportSanitizedTranscript(); }
  /// @brief Writes the sanitized GDB/MI transcript to `filePath`.
  bool exportSanitizedMiTraceToFile(const QString& filePath, QString* outError = nullptr) const {
    return m_miTranscript.exportToFile(filePath, outError);
  }

  /// @brief Writes raw `data` bytes to `address` in `rankId` via `-data-write-memory-bytes`.
  void writeMemory(int rankId, uint64_t address, const QByteArray& data) override {
    if (!data.isEmpty())
      queueOrWriteCmd(rankId, QStringLiteral("-data-write-memory-bytes 0x%1 \"%2\"\n").arg(address, 0, 16).arg(QString::fromLatin1(data.toHex())));
  }

  /// @brief Allocates a monotonic MI token in the plugin reservation range (`>= 500000`).
  int allocatePluginMiToken() noexcept { return m_nextPluginMiToken++; }
  /// @brief Dispatches a tokenized plugin expression evaluation on `rank`.
  int requestPluginExpressionEval(int rank, const QString& expr, int* outToken = nullptr);
  /// @brief Cancels a pending plugin expression evaluation token.
  void cancelPluginEvalRequest(int token) { m_pendingPluginEvals.remove(token); }
  /// @brief Dispatches a tokenized plugin `whatis`/`-var-create` type query on `rank`.
  int requestPluginTypeQuery(int rank, const QString& expr, int* outToken = nullptr);
  /// @brief Cancels a pending plugin type query token.
  void cancelPluginTypeQuery(int token) { m_pendingPluginTypeVars.remove(token); }
  /// @brief Dispatches a tokenized `-data-read-memory-bytes` request for a stopped rank.
  void sendPluginMemoryRead(int rankId, int token, uint64_t address, size_t length);
  /// @brief Dispatches a tokenized `-data-write-memory-bytes` request for a stopped rank.
  void sendPluginMemoryWrite(int rankId, int token, uint64_t address, const QByteArray& data);
  /// @brief Cancels pending plugin memory read/write tracking for `(rankId, token)`.
  void cancelPluginMemoryRequest(int rankId, int token);
  /// @brief Returns true when `rankId` is a headless mock rank created by `initializeMockSession()`.
  bool isMockRank(int rankId) const;

  /// @brief Installs a source breakpoint across matching ranks (queueing if running).
  void setBreakpoint(const QString& file, int line, const QString& condition = QString(), int rankFilter = -1) override;
  /// @brief Removes a source breakpoint across all ranks.
  void removeBreakpoint(const QString& file, int line) override { broadcastBreakpoint(file, line, false); }
  /// @brief Configures ignore count and logpoint message on `file:line`.
  void configureBreakpointOptions(const QString& file, int line, int ignoreCount, const QString& logMessage) override;

  /// @brief Formats a sanitized `-break-commands <bkptId> ...` MI command, skipping control characters and escaping embedded quotes and backslashes.
  static QString formatBreakCommandsMi(int bkptId, const QStringList& commands) {
    QString cmd = QStringLiteral("-break-commands %1").arg(bkptId);
    for (const QString& raw : commands) {
      const QString t = raw.trimmed();
      if (t.isEmpty() || t.contains(QLatin1Char('\n')) || t.contains(QLatin1Char('\r')) || t.contains(QChar('\0'))) continue;
      QString esc = t;
      esc.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
      cmd += QStringLiteral(" \"%1\"").arg(esc);
    }
    return cmd + QLatin1Char('\n');
  }

  /// @brief Non-destructively enables or disables breakpoints at `filePath:line`.
  void setBreakpointEnabled(const QString& filePath, int line, bool enabled) override;
  /// @brief Inserts a one-shot temporary breakpoint (`-break-insert -t`) at `filePath:line`.
  void insertTemporaryBreakpoint(const QString& filePath, int line, const QString& condition = QString(), int targetRank = -1) override;
  /// @brief Installs function-symbol regex breakpoints via `rbreak`.
  void insertRegexBreakpoint(const QString& regexPattern) override;
  /// @brief Installs a pending symbolic breakpoint (`-break-insert -f`) across ranks.
  void setSymbolicBreakpoint(const QString& symbol, const QString& condition = QString(), int rankFilter = -1, bool pending = true) override;
  /// @brief Removes a symbolic breakpoint across ranks.
  void removeSymbolicBreakpoint(const QString& symbol) override;
  /// @brief Enables or disables a symbolic breakpoint across ranks.
  void setSymbolicBreakpointEnabled(const QString& symbol, bool enabled) override;
  /// @brief Returns true when @p symbol is already tracked in pending or resolved rank tables.
  [[nodiscard]] bool hasSymbolicBreakpoint(const QString& symbol) const override;
  /// @brief Attaches or clears `-break-commands` hit scripts for `filePath:line`.
  void setBreakpointCommands(const QString& filePath, int line, const QStringList& commands) override;
  /// @brief Returns breakpoints materialized by `rbreak` regex expansion.
  QVector<BreakpointSpec> regexCreatedBreakpoints() const { return m_regexCreatedBreakpoints; }
  /// @brief Installs or removes an exact instruction-address breakpoint (`-break-insert *0x...`).
  void setAddressBreakpoint(uint64_t address, bool enabled, int rankFilter = -1) override;
  /// @brief Parses a GDB/MI `^done,bkpt` / `=breakpoint-created` / `=breakpoint-modified` record into `out`.
  [[nodiscard]] static bool parseBreakpointMiRecord(const QString& line, ResolvedBreakpointInfo* out);
  /// @brief Deletes all breakpoints across every active rank.
  void clearBreakpoints() override;

  /// @brief Toggles GDB Process Record (`record full` / `record stop`) on `rank`.
  void setReverseRecordingEnabled(int rank, bool enabled) override;
  /// @brief Returns true if Process Record is active on `rank`.
  bool isReverseRecordingEnabled(int rank) const override;
  /// @brief Executes `-exec-continue --reverse` on `rank`.
  void reverseContinue(int rank) override;
  /// @brief Executes `-exec-next --reverse` on `rank`.
  void reverseStepOver(int rank) override;
  /// @brief Executes `-exec-step --reverse` on `rank`.
  void reverseStepInto(int rank) override;
  /// @brief Executes `-exec-step-instruction --reverse` on `rank`.
  void reverseStepInstruction(int rank) override;

  /// @brief Returns the path to the currently debugged binary.
  QString currentBinaryPath() const override { return m_currentBinaryPath; }
  /// @brief Returns the formatted command summary of the most recent launch.
  QString lastLaunchCommandSummary() const override { return m_lastLaunchCommandSummary; }
  /// @brief Returns the active `/dev/shm` prefix created for PMPI telemetry injection.
  QString activePmpiShmPrefix() const { return m_pmpiShmPrefix; }
  QString activePthreadTraceFile() const { return m_pthreadTraceFile; }
  /// @brief Inserts a raw location breakpoint across all active ranks.
  void insertBreakpoint(const QString& location);
  /// @brief Sets or removes `file:line` across every rank (with optional `condition`).
  void broadcastBreakpoint(const QString& file, int line, bool isSet, const QString& condition = QString());
  /// @brief Sends raw MI command `cmd` to every active rank.
  void broadcastCommand(const QString& cmd);
  /// @brief Tears down all rank processes, FIFOs, and MPI launcher subprocesses.
  void terminateAllSessions();
  /// @brief Requests `-data-disassemble` around `$pc` when a rank pauses sourceless.
  void requestDisassemblyFallback(int rankId);
  /// @brief Flushes cached `m_pendingBreakpoints` onto newly connected `rankId`.
  void flushCachedBreakpoints(int rankId);
  /// @brief Pushes configured DWARF `substitute-path` rules to all active ranks.
  void syncSourceSubstitutionsToAllRanks();
  /// @brief Writes `cmd` immediately to `rankId`'s GDB stdin pipe or FIFO and logs it in `m_miTranscript`.
  void writeCmd(int rankId, const QString& cmd);
  /// @brief Feeds raw MI text `output` for `rankId` into the line-buffered parser (also used directly by headless unit tests).
  void processGdbOutput(int rankId, const QString& output);
  /// @brief Populates `rankCount` in-memory mock ranks without spawning `gdb` for deterministic unit testing.
  void initializeMockSession(int rankCount, bool simulateInitialSync = false);
  /// @brief Maximum permitted single `-data-read-memory-bytes` read (`32 MiB`).
  static constexpr int kMaxMiMemoryReadBytes = 32 * 1024 * 1024;
  /// @brief Validates a POSIX signal name before interpolating into `handle <SIG>`.
  static bool isValidSignalName(const QString& signalName);
  /// @brief Builds a sanitized GDB/MI or console catchpoint command from `spec`, rejecting unsafe control characters and reporting failures via `errorOut`.
  static QString buildSanitizedCatchpointCommand(const CatchpointSpec& spec, QString* errorOut = nullptr);

  /// @brief Reads `length` target bytes from `address` on `rankId`.
  void readMemory(int rankId, const QString& address, int length) override;
  /// @brief Evaluates `expression` on `rankId` via `-data-evaluate-expression`.
  void evaluateExpression(int rankId, const QString& expression) override;
  /// @brief Returns the number of configured `RankProcess` slots.
  int processCount() const override { return static_cast<int>(m_processes.size()); }
  /// @brief Queries call-stack frames (`0..63`) and `-thread-info` for `rank`.
  void requestStackAndThreads(int rank) override;
  /// @brief Sends a non-blocking stack-frame probe to still-running sibling ranks when `stoppedRankId` halts so ranks parked in `MPI_Finalize()` are detected.
  void probeRunningSiblingRanks(int stoppedRankId);
  /// @brief Schedules a ~50 ms settle-window `probeRunningSiblingRanks()` timer after a breakpoint stop.
  void scheduleSiblingFinalizeProbe(int stoppedRankId);
  /// @brief Selects `threadId` and `frameLevel` on `rank` and refreshes locals/registers.
  void selectStackFrame(int rank, int threadId, int frameLevel) override;
  /// @brief Lazily expands composite `parentExpression` children on `rank`.
  void requestVariableChildren(int rank, const QString& parentExpression) override;
  /// @brief Queries top-level local variables via `-stack-list-variables --all-values`.
  void requestFrameLocals(int rankId) override {
    sendCommand(rankId, QStringLiteral("-stack-list-variables --all-values"));
  }
  /// @brief Creates a GDB variable object on `rankId`.
  void createVariableObject(int rankId, const QString& varobjName, const QString& expression) override;
  /// @brief Lists children of `varobjName` on `rankId`.
  void listVariableObjectChildren(int rankId, const QString& varobjName) override;
  /// @brief Deletes `varobjName` on `rankId`.
  void deleteVariableObject(int rankId, const QString& varobjName) override;
  /// @brief Evaluates `&<symbolName>` tagged with MI `token` on `rankId`.
  void evaluateTokenizedAddress(int rankId, int token, const QString& symbolName) override;
  /// @brief Assigns `newValue` to `expression` on `rank`.
  void writeVariableValue(int rank, const QString& expression, const QString& newValue) override;
  /// @brief Assigns `newValue` to register `regName` on `rank`.
  void writeRegisterValue(int rank, const QString& regName, const QString& newValue) override;
  /// @brief Sends a sanitized interactive console or MI command to `rank` (`< 0` = all).
  void sendDebuggerCommand(int rank, const QString& command) override;
  /// @brief Arms a hardware data watchpoint on `expression` across `rankFilter`.
  void setDataWatchpoint(const QString& expression, WatchpointAccessMode mode, int rankFilter = -1) override;
  /// @brief Removes active hardware watchpoints matching `expression`.
  void removeDataWatchpoint(const QString& expression) override;
  /// @brief Updates `handle <signalName>` disposition flags across all ranks.
  void setSignalDisposition(const QString& signalName, SignalDispositionFlags flags) override;
  /// @brief Queries `info handle` signal dispositions on the active rank.
  void requestSignalDispositions() override;
  /// @brief Installs catchpoint `spec` across all active ranks.
  void insertCatchpoint(const CatchpointSpec& spec) override;
  /// @brief Removes catchpoint `gdbId` across all ranks where it was bound.
  void removeCatchpoint(int gdbId) override;
  /// @brief Queries GDB `complete <prefix>` tab completions.
  void requestConsoleCompletions(const QString& prefix) override;
  /// @brief Returns all currently tracked catchpoint specifications.
  QVector<CatchpointSpec> activeCatchpoints() const;
  /// @brief Returns the per-rank GDB breakpoint number bound to `catchpointId` on `rankId`, or `-1` if unbound.
  int catchpointGdbIdForRank(int catchpointId, int rankId) const;

  /// @brief Creates a Linux `fork` CoW checkpoint (`checkpoint`) on `rank` with optional `note`.
  void createCheckpoint(int rank, const QString& note = QString()) override {
    const int r = (std::max)(0, rank);
    if (r >= static_cast<int>(m_processes.size()) || !m_processes[r]) return;
    m_pendingCheckpointNote[r] = note.trimmed(); m_pendingCheckpointCreate[r] = true; m_checkpointCreateBuffer[r].clear();
    queueOrWriteCmd(r, QStringLiteral("212-interpreter-exec console \"checkpoint\"\n"));
  }
  /// @brief Restores CoW `checkpointId` on `rank` (`restart <id>`) and refreshes stack, threads, locals, and registers.
  void restoreCheckpoint(int rank, int checkpointId) override {
    const int r = (std::max)(0, rank);
    if (checkpointId < 0 || r >= static_cast<int>(m_processes.size()) || !m_processes[r]) return;
    queueOrWriteCmd(r, QStringLiteral("-interpreter-exec console \"restart %1\"\n").arg(checkpointId));
    if (m_processes[r]->state.isStopped()) {
      requestStackAndThreads(r);
    } else {
      queueOrWriteCmd(r, QStringLiteral("202-stack-list-frames 0 63\n"));
      queueOrWriteCmd(r, QStringLiteral("203-thread-info\n"));
    }
    queueOrWriteCmd(r, QStringLiteral("201-stack-list-variables --all-values\n"));
    queueOrWriteCmd(r, QStringLiteral("-data-list-register-values x\n"));
  }
  /// @brief Deletes CoW `checkpointId` on `rank` and emits updated `checkpointsReady`.
  void deleteCheckpoint(int rank, int checkpointId) override {
    const int r = (std::max)(0, rank);
    if (checkpointId <= 0 || r >= static_cast<int>(m_processes.size()) || !m_processes[r]) return;
    auto& list = m_rankCheckpoints[r];
    for (int i = list.size() - 1; i >= 0; --i) if (list[i].id == checkpointId) list.removeAt(i);
    const QVector<ProcessCheckpoint> updated = list;
    const uint64_t sessionGen = m_sessionGeneration;
    queueOrWriteCmd(r, QStringLiteral("-interpreter-exec console \"delete checkpoint %1\"\n").arg(checkpointId));
    if (!isRankValidForGen(r, sessionGen)) return;
    emit checkpointsReady(r, updated);
  }
  /// @brief Queries `info checkpoints` on `rank` and emits `checkpointsReady`.
  void requestCheckpoints(int rank) override {
    const int r = (std::max)(0, rank);
    if (r >= static_cast<int>(m_processes.size()) || !m_processes[r]) { emit checkpointsReady(r, m_rankCheckpoints.value(r)); return; }
    m_pendingInfoCheckpoints[r] = true; m_infoCheckpointsBuffer[r].clear();
    queueOrWriteCmd(r, QStringLiteral("213-interpreter-exec console \"info checkpoints\"\n"));
  }
  /// @brief Returns the cached `ProcessCheckpoint` list for `rank`.
  QVector<ProcessCheckpoint> checkpointsForRank(int rank) const { return m_rankCheckpoints.value((std::max)(0, rank)); }

  /// @brief Returns a snapshot of `RankState` for `rankId` (`Offline` when out of range).
  RankState getRankState(int rankId) const {
    if (rankId >= 0 && rankId < static_cast<int>(m_processes.size()) && m_processes[rankId]) return m_processes[rankId]->state;
    RankState st{}; st.currentState = RankExecutionState::Offline; return st;
  }

  /// @brief Returns the active GPU/SIMD lane ID for `rank` (`-1` when scalar CPU).
  int activeLaneForRank(int rank) const { return m_activeLaneIds.value(rank, -1); }
  /// @brief Returns the last GDB-reported architecture token for `rank`.
  QString activeArchitectureForRank(int rank) const { return m_rankArch.value(rank); }
  /// @brief Returns the resolved active frame `SourceLanguage` for `rank`.
  SourceLanguage activeLanguageForRank(int rank) const override {
    return m_rankLanguage.value(rank, SourceLanguage::Unknown);
  }
  /// @brief Updates `rankId`'s resolved `SourceLanguage` and emits `frameLanguageChanged()` on change.
  void updateRankLanguage(int rankId, SourceLanguage lang) {
    if (m_rankLanguage.value(rankId, SourceLanguage::Unknown) == lang) return;
    m_rankLanguage[rankId] = lang;
    emit frameLanguageChanged(rankId, lang);
  }

 signals:
  /// @brief Emitted whenever `rankId`'s `RankState` changes.
  void rankStateChanged(int rankId, const RankState& state);
  /// @brief Emitted when `-stack-list-variables --all-values` updates locals for `rankId`.
  void localsUpdated(int rankId, const QJsonArray& locals);
  /// @brief Emitted for every parsed GDB/MI output line on `rankId`.
  void gdbOutputReceived(int rankId, const QString& output);
  /// @brief Emitted whenever an MI command is written to `rankId` (used by tests and diagnostics).
  void commandSentToGdb(int rankId, const QString& cmd);
  /// @brief Emitted when an editor hover expression finishes evaluating.
  void hoverEvaluationComplete(const QString& varName, const QString& result, QPoint globalPos);
  /// @brief Emitted when GDB returns an evaluation error for a hover token so LSP hover may fall back.
  void hoverEvaluationUnavailable(const QString& varName, const QString& errorMsg, QPoint globalPos);
  /// @brief Emitted when `-data-read-memory-bytes` returns raw hex contents.
  void memoryDataReady(int rankId, qint64 beginAddress, const QString& hexContents);
  /// @brief Emitted when a tokenized plugin memory read finishes.
  void pluginMemoryChunkReady(int rank, int token, const QByteArray& bytes, const QString& error);
  /// @brief Emitted when a tokenized plugin memory write finishes.
  void pluginMemoryWriteDone(int rank, int token, const QString& error);
  /// @brief Emitted when a tokenized plugin expression evaluation finishes.
  void pluginExpressionReady(int rank, int token, bool ok, const QString& resultOrError);
  /// @brief Emitted when a tokenized plugin type query finishes.
  void pluginTypeReady(int rank, int token, bool ok, const QString& typeOrError);
  /// @brief Emitted when a rank's GDB worker exits unexpectedly or crashes.
  void rankProcessCrashed(int rankId, const QString& reason);

 public slots:
  /// @brief Steps over one source line across all stopped ranks.
  virtual void stepAll();
  /// @brief Continues execution across all stopped ranks.
  virtual void continueAll();
  /// @brief Starts execution (`-exec-run`) across all idle ranks.
  virtual void runAll();
  /// @brief Interrupts all running ranks.
  void haltAll() override;
  /// @brief Interrupts a single running rank `rankId` via `SIGINT` or `-exec-interrupt`.
  virtual void pauseFocusedRank(int rankId);
  /// @brief Terminates the active session.
  void terminateSession() override;
  /// @brief Stops all ranks and launchers, suppressing error signals when `silentShutdown` is true.
  void stopAll(bool silentShutdown = false);
  /// @brief Steps over one line on 1-based `threadId` (`<= 0` calls `stepAll()`).
  void stepOver(int threadId) override {
    if (threadId <= 0 || m_processes.empty()) stepAll();
    else dispatchStoppedExecCmd(threadId - 1, QStringLiteral("-exec-next\n"));
  }
  /// @brief Steps into the call on 1-based `threadId`.
  void stepInto(int threadId) override;
  /// @brief Steps out of the active frame on 1-based `threadId`.
  void stepOut(int threadId) override;
  /// @brief Steps one machine instruction on 1-based `threadId`.
  void stepInstruction(int threadId) override;
  /// @brief Steps over one machine instruction on zero-based `rank` (`< 0` = all).
  void nextInstruction(int rank = -1) override;
  /// @brief Runs until `filePath:line` on `rank`.
  void runToCursor(const QString& filePath, int line, int rank = -1) override;
  /// @brief Runs until virtual `address` on `rank`.
  void runToAddress(uint64_t address, int rank = -1) override;
  /// @brief Jumps the PC to `filePath:line` on `rank`.
  void jumpToLocation(const QString& filePath, int line, int rank = -1) override;
  /// @brief Jumps the PC to virtual `address` on `rank`.
  void jumpToAddress(uint64_t address, int rank = -1) override;
  /// @brief Forces early return with optional `returnExpr` on `rank`.
  void forceEarlyReturn(const QString& returnExpr = QString(), int rank = -1) override;
  /// @brief Continues 1-based `threadId` (`<= 0` continues all stopped ranks).
  void continueExecution(int threadId) override;
  /// @brief Interrupts 1-based `threadId` (`<= 0` halts all ranks).
  void pauseExecution(int threadId) override { if (threadId <= 0) haltAll(); else pauseFocusedRank(threadId - 1); }
  /// @brief Interrupts zero-based `rankId` (`< 0` halts all ranks).
  void pauseRank(int rankId) override { if (rankId < 0) haltAll(); else pauseFocusedRank(rankId); }
  /// @brief Registers `varName` as a watched expression across all ranks.
  void registerWatchVariable(const QString& varName) override;
  /// @brief Unregisters `varName` and deletes its per-rank GDB variable objects (deferring `-var-delete` on currently running ranks until their next stop).
  void unregisterWatchVariable(const QString& varName) override {
    const QString clean = varName.trimmed();
    if (clean.isEmpty()) return;
    m_watchVariables.erase(std::remove(m_watchVariables.begin(), m_watchVariables.end(), clean), m_watchVariables.end());
    for (auto tokIt = m_pendingWatchCreateTokenToName.begin(); tokIt != m_pendingWatchCreateTokenToName.end();) {
      if (tokIt.value() == clean) tokIt = m_pendingWatchCreateTokenToName.erase(tokIt);
      else ++tokIt;
    }
    QList<QPair<int, QString>> deletes;
    for (auto it = m_varNameMap.begin(); it != m_varNameMap.end(); ++it) {
      if (it.value().contains(clean)) {
        const int rankId = it.key();
        const QString vo = it.value().take(clean);
        if (m_varNameRevMap.contains(rankId)) m_varNameRevMap[rankId].remove(vo);
        if (!vo.isEmpty()) deletes.append({rankId, vo});
      }
    }
    const uint64_t sessionGen = m_sessionGeneration;
    for (const auto& [rankId, vo] : deletes) {
      if (!isRankValidForGen(rankId, sessionGen)) continue;
      const QString cmd = QStringLiteral("-var-delete \"%1\"\n").arg(vo);
      if (m_processes[rankId]->state.isRunning()) {
        m_processes[rankId]->deferredVarDeletes.append(cmd);
      } else {
        writeCmd(rankId, cmd);
      }
    }
  }
  /// @brief Returns the ordered list of active cross-rank watch expressions.
  const std::vector<QString>& registeredWatchVariables() const { return m_watchVariables; }
  /// @brief Sends a single MI command `cmd` (appending `\n` if needed) to `rankId`.
  void sendCommand(int rankId, const QString& cmd);
  /// @brief Drains ready stdout bytes from `rankId`'s `QProcess` or FIFO descriptor.
  void handleGdbOutput(int rankId);
  /// @brief Evaluates `varName` for an editor hover tooltip anchored at `globalPos`.
  void evaluateHoverVariable(int rankId, const QString& varName, QPoint globalPos);

 private:
  void queueOrWriteCmd(int rankId, const QString& cmd);
  void dispatchStoppedExecCmd(int rank, const QString& cmd);
  bool handleMiStackOrThreadRecord(int rankId, const QString& line);
  void handleWatchpointStopRecord(int rankId, const QString& line);
  void cancelInFlightVarChildQueries(int rankId);
  void attachRankProcessCrashHandlers(int rankId, uint64_t sessionGen);
  void failAllPendingCommandsForRank(int rankId, const QString& reason);
  void onRankProcessCrashed(int rankId, const QString& reason);
  void pollFifoWorkerHealth();
  bool isRankValidForGen(int rankId, uint64_t gen) const noexcept {
    return !m_shuttingDown && m_sessionGeneration == gen &&
           rankId >= 0 && rankId < static_cast<int>(m_processes.size()) &&
           m_processes[rankId] != nullptr;
  }

  struct PendingBreakpoint {
    QString file; QString condition; QString logMessage; QStringList commands;
    QSet<int> remainingRanks; QString symbol;
    int line = 0; int rankFilter = -1; int ignoreCount = 0;
    bool enabled = true; bool temporary = false; bool pending = true;
  };
  struct RankProcess {
    int id = 0; std::unique_ptr<QProcess> process; int fifoInFd = -1, fifoOutFd = -1;
    QSocketNotifier* fifoNotifier = nullptr; pid_t inferiorPid = 0; pid_t workerPid = 0; RankState state; QString buffer;
    QString lastHoverVarName; QPoint lastHoverPos; QString lastEvalExpression; QStringList pendingAfterStopCmds;
    QStringList deferredVarDeletes;
    bool autoContinueAfterPending = false, pendingAttach = false, isAttached = false, isRemoteAttach = false, crashed = false;
    bool probingSiblingFinalize = false, resumedInFinalize = false;
    int pendingInterruptSignals = 0, remoteAttachRetries = 0;
    QString remoteTargetSelectCmd, pendingLogpointMessage; QHash<QString, QString> pendingLogpointArgs;
  };
  struct PendingWatchpoint {
    QString expression; WatchpointAccessMode mode = WatchpointAccessMode::Write; int rankFilter = -1;
  };
  struct PendingVarChildQuery {
    QString parentExpression, rootVarObj; QVariantList resolved; int rankId = 0; int inFlightLists = 0;
  };
  struct PendingCatchpointInstall {
    int token = 0; int handleId = 0; bool resolvedFromCreated = false; bool cancelled = false;
  };
  struct TrackedCatchpoint {
    int handleId = 0; CatchpointSpec spec; QHash<int, int> rankGdbIds;
  };

  void bindCatchpointGdbId(int rankId, int handleId, int gdbBkptId);
  bool handleCatchpointMiTokenRecord(int rankId, int lineTok, const QString& line);

  bool handleBreakpointMiRecord(int rankId, const QString& line) {
    const uint64_t sessionGen = m_sessionGeneration;
    if (!isRankValidForGen(rankId, sessionGen)) return false;
    RankProcess* rp = m_processes[rankId].get();
    if (line.startsWith("^done,bkpt={") || line.startsWith("=breakpoint-created,bkpt={") || line.startsWith("=breakpoint-modified,bkpt={")) {
      static const QRegularExpression idRe("number=\"(\\d+)\""),
          fnRe("func=\"([^\"]+)\""), pendRe("(?:pending|original-location)=\"((?:\\\\.|[^\"])*)\"");
      if (const auto idM = idRe.match(line); idM.hasMatch()) {
        const int bkptId = idM.captured(1).toInt();
        const bool isCatchpoint = line.contains(QStringLiteral("type=\"catchpoint\""));
        if (isCatchpoint && (line.startsWith("=breakpoint-created,bkpt={") || line.startsWith("^done,bkpt={"))) {
          if (m_pendingCatchpointInstalls.contains(rankId) && !m_pendingCatchpointInstalls[rankId].isEmpty()) {
            auto& queue = m_pendingCatchpointInstalls[rankId];
            if (line.startsWith("=breakpoint-created,bkpt={")) {
              for (auto& pending : queue) {
                if (!pending.resolvedFromCreated) {
                  pending.resolvedFromCreated = true;
                  if (pending.cancelled) {
                    if (bkptId > 0) queueOrWriteCmd(rankId, QStringLiteral("-break-delete %1\n").arg(bkptId));
                  } else {
                    bindCatchpointGdbId(rankId, pending.handleId, bkptId);
                  }
                  break;
                }
              }
            } else {
              const PendingCatchpointInstall pending = queue.takeFirst();
              if (pending.cancelled) {
                if (bkptId > 0) queueOrWriteCmd(rankId, QStringLiteral("-break-delete %1\n").arg(bkptId));
              } else {
                bindCatchpointGdbId(rankId, pending.handleId, bkptId);
              }
            }
            return true;
          }
        }
        ResolvedBreakpointInfo resolved;
        (void)parseBreakpointMiRecord(line, &resolved);
        resolved.rank = rankId;
        const QString fPath = !resolved.resolvedFile.isEmpty() ? resolved.resolvedFile : resolved.requestedFile;
        const int bkptLn = (resolved.resolvedLine > 0) ? resolved.resolvedLine : resolved.requestedLine;
        const auto fnM = fnRe.match(line), pM = pendRe.match(line);
        QString pendingRaw = pM.hasMatch() ? pM.captured(1) : QString();
        if (!pendingRaw.isEmpty()) {
          pendingRaw.replace(QStringLiteral("\\\""), QStringLiteral("\"")).replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
          pendingRaw = pendingRaw.trimmed();
          if (pendingRaw.size() >= 2 &&
              ((pendingRaw.startsWith(QLatin1Char('"')) && pendingRaw.endsWith(QLatin1Char('"'))) ||
               (pendingRaw.startsWith(QLatin1Char('\'')) && pendingRaw.endsWith(QLatin1Char('\''))))) {
            pendingRaw = pendingRaw.mid(1, pendingRaw.size() - 2).trimmed();
          }
        }
        if (pendingRaw.isEmpty() && resolved.isAddressBreakpoint && resolved.resolvedAddress != 0ULL) {
          pendingRaw = QStringLiteral("*0x%1").arg(resolved.resolvedAddress, 0, 16);
        }
        const bool isModified = resolved.isModified, isTemp = resolved.isTemporary, isCreated = line.startsWith("=breakpoint-created");
        if (!fPath.isEmpty() && bkptLn > 0) rp->state.breakpoints[bkptId] = QString("%1:%2").arg(fPath).arg(bkptLn);
        else if (resolved.resolvedAddress != 0ULL) rp->state.breakpoints[bkptId] = QStringLiteral("*0x%1").arg(resolved.resolvedAddress, 0, 16);
        else if (fnM.hasMatch()) rp->state.breakpoints[bkptId] = fnM.captured(1);
        else if (!pendingRaw.isEmpty()) rp->state.breakpoints[bkptId] = pendingRaw;
        if (resolved.resolvedAddress != 0ULL) {
          m_rankBreakpointAddresses[rankId][bkptId] = resolved.resolvedAddress;
        }
        if (!resolved.requestedFile.isEmpty() && resolved.requestedLine > 0 &&
            resolved.resolvedLine > 0 && resolved.requestedLine != resolved.resolvedLine) {
          // Track slid line mapping so removing by original clicked line still deletes this GDB breakpoint ID.
          m_rankSlidBreakpointIds[rankId][QStringLiteral("%1:%2").arg(QFileInfo(resolved.requestedFile).fileName()).arg(resolved.requestedLine)].insert(bkptId);
          for (auto& pb : m_pendingBreakpoints) {
            if (pb.line == resolved.requestedLine &&
                QFileInfo(pb.file).fileName() == QFileInfo(resolved.requestedFile).fileName()) {
              pb.line = resolved.resolvedLine;
            }
          }
        }
        const QString fnName = fnM.hasMatch() ? fnM.captured(1).trimmed() : QString();
        const int parenIdx = fnName.indexOf(QLatin1Char('('));
        const QString fnBase = (parenIdx > 0) ? fnName.left(parenIdx).trimmed() : fnName;
        const QString symOrig = (!pendingRaw.isEmpty() && !resolved.isAddressBreakpoint && resolved.requestedLine <= 0)
                                    ? normalizeSymbolicName(pendingRaw)
                                    : QString();
        for (const auto& pb : m_pendingBreakpoints) {
          const QString sym = normalizeSymbolicName(pb.symbol);
          if (sym.isEmpty()) continue;
          if ((!symOrig.isEmpty() && symOrig == sym) ||
              (!fnName.isEmpty() && (fnName == sym || (!sym.contains(QLatin1Char('(')) && fnBase == sym)))) {
            m_symbolicBreakpointIds[rankId][sym].insert(bkptId);
          }
        }
        if (!symOrig.isEmpty()) {
          m_symbolicBreakpointIds[rankId][symOrig].insert(bkptId);
        }
        if (isTemp) {
          m_rankTemporaryBkptIds[rankId].insert(bkptId);
          const QString bkptBaseTmp = QFileInfo(fPath).fileName();
          for (auto& pb : m_pendingBreakpoints) {
            if (pb.temporary && bkptLn > 0 && pb.line == bkptLn &&
                QFileInfo(pb.file).fileName() == bkptBaseTmp &&
                (pb.rankFilter < 0 || pb.rankFilter == rankId)) {
              pb.remainingRanks.insert(rankId);
            }
          }
        }
        if (resolved.resolvedAddress != 0ULL || resolved.resolvedLine > 0) {
          emit breakpointResolved(resolved);
          if (!isRankValidForGen(rankId, sessionGen)) return true;
        }
        if (isModified) { if (!rp->state.isStopped()) emit rankStateChanged(rankId, rp->state); return true; }
        if (isCreated) {
          static constexpr qsizetype kMaxRegexCreatedBkpts = 2048;
          BreakpointSpec sp; sp.file = fPath; sp.line = bkptLn; sp.temporary = isTemp; sp.gdbId = bkptId;
          sp.enabled = !line.contains(QStringLiteral("enabled=\"n\""));
          if (const auto fnM = fnRe.match(line); fnM.hasMatch()) sp.regexPattern = fnM.captured(1);
          if (m_regexCreatedBreakpoints.size() >= kMaxRegexCreatedBkpts) m_regexCreatedBreakpoints.removeFirst();
          m_regexCreatedBreakpoints.append(sp);
        }
        emit breakpointRecordCreated(rankId, fPath, bkptLn, bkptId, isTemp);
        if (!isRankValidForGen(rankId, sessionGen)) return true;
        const QString bkptBase = QFileInfo(fPath).fileName();
        const bool alreadyDisabled = line.contains(QStringLiteral("enabled=\"n\""));
        const auto pendingCopy = m_pendingBreakpoints;
        for (const auto& bp : pendingCopy) {
          const QString bpSym = normalizeSymbolicName(bp.symbol);
          const bool matchLine = (bpSym.isEmpty() && bkptLn > 0 && bp.line == bkptLn && QFileInfo(bp.file).fileName() == bkptBase);
          const bool matchSym = (!bpSym.isEmpty() && m_symbolicBreakpointIds.value(rankId).value(bpSym).contains(bkptId));
          if (!matchLine && !matchSym) continue;
          if (bp.ignoreCount > 0) writeCmd(rankId, QString("-break-after %1 %2\n").arg(bkptId).arg(bp.ignoreCount));
          if (!bp.enabled && !alreadyDisabled) writeCmd(rankId, QString("-break-disable %1\n").arg(bkptId));
          if (!bp.commands.isEmpty()) writeCmd(rankId, formatBreakCommandsMi(bkptId, bp.commands));
          if (!isRankValidForGen(rankId, sessionGen)) return true;
        }
        rp = m_processes[rankId].get();
        if (rp->state.isSyncFlushing()) {
          if (--rp->state.pendingBreakpoints <= 0) {
            writeCmd(rankId, "-exec-continue\n");
            if (isRankValidForGen(rankId, sessionGen)) m_processes[rankId]->state.currentState = RankExecutionState::Running;
          }
        } else if (!rp->state.isStopped()) {
          emit rankStateChanged(rankId, rp->state);
        }
      }
      return true;
    }
    if (line.startsWith("=breakpoint-deleted,id=")) {
      static const QRegularExpression delRe("id=\"(\\d+)\"");
      if (const auto dm = delRe.match(line); dm.hasMatch()) {
        const int delId = dm.captured(1).toInt();
        const bool wasTempOnRank = m_rankTemporaryBkptIds[rankId].remove(delId);
        m_rankBreakpointAddresses[rankId].remove(delId);
        if (m_rankSlidBreakpointIds.contains(rankId)) {
          auto& slidMap = m_rankSlidBreakpointIds[rankId];
          for (auto sIt = slidMap.begin(); sIt != slidMap.end();) {
            sIt.value().remove(delId);
            if (sIt.value().isEmpty()) sIt = slidMap.erase(sIt);
            else ++sIt;
          }
        }
        if (m_symbolicBreakpointIds.contains(rankId)) {
          auto& symMap = m_symbolicBreakpointIds[rankId];
          for (auto sIt = symMap.begin(); sIt != symMap.end();) {
            sIt.value().remove(delId);
            if (sIt.value().isEmpty()) sIt = symMap.erase(sIt);
            else ++sIt;
          }
        }
        const QString loc = rp->state.breakpoints.take(delId);
        if (!loc.isEmpty()) {
          const QString f = loc.section(QLatin1Char(':'), 0, -2);
          const int ln = loc.section(QLatin1Char(':'), -1).toInt();
          for (auto it = m_pendingBreakpoints.begin(); it != m_pendingBreakpoints.end(); ++it) {
            if (wasTempOnRank && it->temporary && (it->rankFilter < 0 || it->rankFilter == rankId) &&
                it->line == ln && QFileInfo(it->file).fileName() == QFileInfo(f).fileName()) {
              const QString hitFile = it->file;
              const int hitLine = it->line;
              it->remainingRanks.remove(rankId);
              if (it->remainingRanks.isEmpty()) {
                m_breakpointExtras.remove(QStringLiteral("%1:%2").arg(hitFile).arg(hitLine));
                m_pendingBreakpoints.erase(it);
              }
              emit temporaryBreakpointHit(rankId, hitFile, hitLine);
              break;
            }
          }
        }
      }
      return true;
    }
    return false;
  }

  bool handleCheckpointMiRecord(int rankId, const QString& line) {
    auto unquoteConsole = [](const QString& raw) {
      QString p = raw.mid(1).trimmed();
      if (p.startsWith(QLatin1Char('"')) && p.endsWith(QLatin1Char('"')) && p.size() >= 2) p = p.mid(1, p.size() - 2);
      return mi::unescapeMiString(p);
    };
    auto upsertCheckpoint = [&](int r, const ProcessCheckpoint& entry) {
      auto& list = m_rankCheckpoints[r];
      for (auto& existing : list) if (existing.id == entry.id) {
        existing.forkPid = entry.forkPid;
        if (!entry.location.isEmpty()) existing.location = entry.location;
        if (!entry.note.isEmpty()) existing.note = entry.note;
        if (existing.timestamp.isEmpty()) existing.timestamp = entry.timestamp;
        return;
      }
      list.append(entry);
    };
    if (m_pendingCheckpointCreate.value(rankId, false) && (line.startsWith(QLatin1Char('~')) || line.startsWith(QLatin1Char('&')))) {
      m_checkpointCreateBuffer[rankId] += unquoteConsole(line); return true;
    }
    if (m_pendingCheckpointCreate.value(rankId, false) && (line.startsWith(QLatin1String("212^done")) || line.startsWith(QLatin1String("212^error")) || line == QLatin1String("^done"))) {
      m_pendingCheckpointCreate[rankId] = false;
      const QString buf = m_checkpointCreateBuffer.take(rankId), note = m_pendingCheckpointNote.take(rankId);
      if (!line.contains(QLatin1String("^error"))) {
        static const QRegularExpression cpRe(QStringLiteral("checkpoint\\s+(\\d+)\\s*:\\s*fork returned pid\\s+(\\d+)"), QRegularExpression::CaseInsensitiveOption);
        if (const auto m = cpRe.match(buf); m.hasMatch()) {
          ProcessCheckpoint cp = {m.captured(1).toInt(), rankId, m.captured(2).toLongLong(), QString(), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), note};
          if (rankId >= 0 && rankId < static_cast<int>(m_processes.size()) && m_processes[rankId]) {
            const auto& st = m_processes[rankId]->state;
            const QString fn = st.currentFunction.isEmpty() ? QStringLiteral("main") : st.currentFunction;
            cp.location = (!st.currentFile.isEmpty() && st.currentLine > 0)
                              ? QStringLiteral("%1 (%2:%3)")
                                    .arg(fn, QFileInfo(st.currentFile).fileName(), QString::number(st.currentLine))
                              : fn;
          }
          upsertCheckpoint(rankId, cp); emit checkpointsReady(rankId, m_rankCheckpoints.value(rankId)); requestCheckpoints(rankId);
        }
      }
      return true;
    }
    if (m_pendingInfoCheckpoints.value(rankId, false) && (line.startsWith(QLatin1Char('~')) || line.startsWith(QLatin1Char('&')))) {
      m_infoCheckpointsBuffer[rankId] += unquoteConsole(line); return true;
    }
    if (line.startsWith(QLatin1String("213^done")) || line.startsWith(QLatin1String("213^error"))) {
      m_pendingInfoCheckpoints[rankId] = false;
      const QString buf = m_infoCheckpointsBuffer.take(rankId);
      if (line.startsWith(QLatin1String("213^done"))) {
        QHash<int, ProcessCheckpoint> prevById;
        for (const auto& existing : m_rankCheckpoints.value(rankId)) prevById.insert(existing.id, existing);
        static const QRegularExpression rowRe(
            QStringLiteral("^\\s*(?:[*-]\\s*)?(\\d+)\\s+(?:[yn]\\s+)?process\\s+(\\d+)\\s*(.*)$"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression activeRe(
            QStringLiteral("^\\s*(?:\\*|(?:[*-]\\s*)?\\d+\\s+y\\s+process\\b)"),
            QRegularExpression::CaseInsensitiveOption);
        QVector<ProcessCheckpoint> parsed;
        for (const QString& rawLn : buf.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
          if (const auto m = rowRe.match(rawLn); m.hasMatch()) {
            const int cid = m.captured(1).toInt();
            const ProcessCheckpoint prev = prevById.value(cid);
            const bool isActive = activeRe.match(rawLn).hasMatch();
            QString loc = m.captured(3).trimmed();
            if (loc.startsWith(QStringLiteral("at "), Qt::CaseInsensitive)) loc = loc.mid(3).trimmed();
            parsed.append(ProcessCheckpoint{cid, rankId, m.captured(2).toLongLong(), loc,
                                            prev.timestamp.isEmpty() ? QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) : prev.timestamp,
                                            prev.note, isActive});
          }
        }
        m_rankCheckpoints[rankId] = parsed;
        emit checkpointsReady(rankId, m_rankCheckpoints.value(rankId));
      }
      return true;
    }
    return false;
  }

  std::unique_ptr<QProcess> m_mpirunProcess;
  QTimer* m_workerWatchdog = nullptr;
  QTimer* m_siblingFinalizeProbeTimer = nullptr;
  std::vector<std::unique_ptr<RankProcess>> m_processes;
  std::vector<PendingBreakpoint> m_pendingBreakpoints;
  QHash<uint64_t, int> m_pendingAddressBreakpoints;
  QHash<int, QHash<int, uint64_t>> m_rankBreakpointAddresses;
  QHash<int, QHash<QString, QSet<int>>> m_rankSlidBreakpointIds;
  std::vector<PendingWatchpoint> m_pendingWatchpoints;
  QString m_fifoTempDir, m_pthreadTraceDir, m_currentBinaryPath, m_lastLaunchCommandSummary, m_pmpiShmPrefix, m_pthreadTraceFile;
  QString m_schedulerLockingMode = QStringLiteral("off");
  QHash<int, QHash<QString, QString>> m_varNameMap, m_varNameRevMap;
  QHash<int, qint64> m_rankPids;
  QHash<int, QVector<StackFrameEntry>> m_rankFrames;
  QHash<int, QVector<ThreadEntry>> m_rankThreads;
  QHash<int, int> m_activeThreadIds, m_pendingFrameSelect, m_pendingConsoleCmdCount, m_activeLaneIds;
  QHash<int, QString> m_consoleReplyBuffer, m_infoHandleBuffer, m_pendingCompletePrefix, m_completeBuffer, m_rankArch;
  QHash<int, QString> m_checkpointCreateBuffer, m_pendingCheckpointNote, m_infoCheckpointsBuffer;
  QHash<int, bool> m_pendingInfoHandle, m_pendingCheckpointCreate, m_pendingInfoCheckpoints;
  QHash<int, QHash<QString, int>> m_watchpointIds;
  QHash<int, PendingVarChildQuery> m_varChildQueries;
  QHash<int, int> m_tokenToVarCreateQuery, m_tokenToVarListQuery;
  QHash<int, QList<int>> m_pendingPluginMemReads, m_pendingPluginMemWrites;
  QSet<int> m_pendingPluginEvals;
  QHash<int, QString> m_pendingPluginTypeVars;
  QHash<int, QString> m_evalTokenExprs;
  uint64_t m_sessionGeneration = 0;
  int m_pendingSiblingProbeRank = -1;
  int m_evalSeq = 0;
  int allocateWatchCreateToken(const QString& varName) {
    if (m_nextWatchCreateToken >= 399999) m_nextWatchCreateToken = 300000;
    const int tok = m_nextWatchCreateToken++;
    m_pendingWatchCreateTokenToName.insert(tok, varName);
    return tok;
  }

  int m_nextVarQueryId = 1, m_nextVarQueryToken = 4000, m_nextPluginMiToken = 500000;
  int m_nextCatchpointHandleId = 1, m_nextCatchpointMiToken = 600000, m_nextWatchCreateToken = 300000;
  std::vector<QString> m_watchVariables;
  QHash<int, QString> m_pendingWatchCreateTokenToName;
  QHash<int, QHash<QString, QSet<int>>> m_symbolicBreakpointIds;
  bool m_breakpointsCleared = false, m_shuttingDown = false, m_inDestructor = false;
  QHash<QString, SignalDisposition> m_signalDispositions;
  QVector<TrackedCatchpoint> m_trackedCatchpoints;
  QHash<int, QList<PendingCatchpointInstall>> m_pendingCatchpointInstalls;
  QHash<int, QSet<int>> m_rankTemporaryBkptIds;
  QStringList m_pendingRegexBreakpoints;
  QVector<BreakpointSpec> m_regexCreatedBreakpoints;
  QHash<int, QVector<ProcessCheckpoint>> m_rankCheckpoints;
  QHash<QString, QHash<int, QString>> m_archRegisterNames;
  QHash<int, SourceLanguage> m_rankLanguage;
  LaunchHookCallback m_launchHookCallback;
  core::GdbMiTranscriptRecorder m_miTranscript;
};

inline void GdbRankCoordinator::startDebugSession(int rankCount, const QString& executable) {
  launchParallelSession(executable, rankCount);
}
inline void GdbRankCoordinator::terminateSession() { stopAll(m_shuttingDown); }
inline void GdbRankCoordinator::terminateAllSessions() { stopAll(m_shuttingDown); }
inline qint64 GdbRankCoordinator::pidForRank(int rank) const {
  if (m_rankPids.contains(rank) && m_rankPids.value(rank) > 0) return m_rankPids.value(rank);
  if (rank >= 0 && rank < static_cast<int>(m_processes.size()) && m_processes[rank] && m_processes[rank]->inferiorPid > 0)
    return static_cast<qint64>(m_processes[rank]->inferiorPid);
  return 0;
}
inline qint64 GdbRankCoordinator::gdbWorkerPidForRank(int rank) const {
  if (rank >= 0 && rank < static_cast<int>(m_processes.size()) && m_processes[rank]) {
    if (m_processes[rank]->process) return m_processes[rank]->process->processId();
    if (!m_fifoTempDir.isEmpty()) {
      QFile pf(QStringLiteral("%1/r%2.pid").arg(m_fifoTempDir).arg(rank));
      if (pf.open(QIODevice::ReadOnly)) {
        bool ok = false;
        const qint64 pid = QString::fromUtf8(pf.readAll()).trimmed().toLongLong(&ok);
        if (ok && pid > 0) return pid;
      }
    }
    if (m_mpirunProcess && m_mpirunProcess->processId() > 0) return m_mpirunProcess->processId();
  }
  return 0;
}
inline bool GdbRankCoordinator::isRankActiveForCoordination(int rank) const noexcept {
  if (rank < 0 || rank >= static_cast<int>(m_processes.size()) || !m_processes[rank]) return false;
  const auto& rp = m_processes[rank];
  return !rp->crashed && !rp->state.isExited() && rp->state.executionState() != RankExecutionState::Error;
}
inline bool GdbRankCoordinator::isMockRank(int rankId) const {
  return rankId >= 0 && rankId < static_cast<int>(m_processes.size()) && m_processes[rankId] &&
         m_processes[rankId]->fifoInFd < 0 && !m_processes[rankId]->process;
}
inline void GdbRankCoordinator::sendPluginMemoryRead(int rankId, int token, uint64_t address, size_t length) {
  if (rankId < 0 || rankId >= static_cast<int>(m_processes.size()) || !m_processes[rankId] ||
      length == 0u || length > static_cast<size_t>(kMaxMiMemoryReadBytes)) return;
  if (!m_processes[rankId]->state.isStopped()) return;
  m_pendingPluginMemReads[rankId].append(token);
  writeCmd(rankId, QStringLiteral("%1-data-read-memory-bytes 0x%2 %3\n").arg(token).arg(address, 0, 16).arg(length));
}
inline void GdbRankCoordinator::sendPluginMemoryWrite(int rankId, int token, uint64_t address, const QByteArray& data) {
  if (rankId < 0 || rankId >= static_cast<int>(m_processes.size()) || !m_processes[rankId] || data.isEmpty()) return;
  if (!m_processes[rankId]->state.isStopped()) return;
  m_pendingPluginMemWrites[rankId].append(token);
  writeCmd(rankId, QStringLiteral("%1-data-write-memory-bytes 0x%2 \"%3\"\n").arg(token).arg(address, 0, 16).arg(QString::fromLatin1(data.toHex())));
}
inline void GdbRankCoordinator::cancelPluginMemoryRequest(int rankId, int token) {
  if (m_pendingPluginMemReads.contains(rankId)) m_pendingPluginMemReads[rankId].removeOne(token);
  if (m_pendingPluginMemWrites.contains(rankId)) m_pendingPluginMemWrites[rankId].removeOne(token);
}
inline void GdbRankCoordinator::initializeMockSession(int rankCount, bool simulateInitialSync) {
  terminateAllSessions(); ++m_sessionGeneration; m_watchVariables.clear();
  for (int i = 0; i < rankCount; ++i) {
    auto rp = std::make_unique<RankProcess>();
    rp->id = i; rp->state.rankId = i; rp->state.currentState = RankExecutionState::Running; rp->state.currentLine = 0;
    if (!simulateInitialSync) rp->state.lastFiredTimestamp = "mocked";
    m_processes.push_back(std::move(rp));
  }
}

}  // namespace gridlock
