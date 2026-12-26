/// @file IBackendCoordinator.hpp
/// @brief Abstract base interface for parallel debugger backend coordinators (`GDB/MI3` and `LLDB-DAP`).

#pragma once

#include <sys/types.h>

#include <cstdint>
#include <limits>

#include <QByteArray>
#include <QJsonArray>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringView>
#include <QVariantList>
#include <QVector>

#include "gdb/LanguageExpressionHelper.hpp"
#include <algorithm>

/// @brief Single unwound call-stack frame for an MPI rank thread.
struct StackFrameEntry {
  /// @brief Zero-based frame depth (`0` = innermost active frame).
  int level = 0;
  /// @brief Backend-specific frame identifier (DAP `frameId` or MI `level`).
  int frameId = 0;
  /// @brief Instruction pointer or return-site virtual address.
  quint64 address = 0;
  /// @brief Demangled C/C++/Fortran function or symbol name.
  QString function;
  /// @brief Resolved DWARF source file path, if available.
  QString file;
  /// @brief 1-based DWARF source line number (`0` if unavailable).
  int line = 0;
};

/// @brief Live OS or OpenMP thread descriptor inside an MPI rank process.
struct ThreadEntry {
  /// @brief Thread name or OS target descriptor (for example `"main"`).
  QString name;
  /// @brief Operational state token (`"stopped"`, `"running"`, etc.).
  QString state;
  /// @brief Summary of the thread's top frame (`func @ file:line`).
  QString topFrameSummary;
  /// @brief Raw debugger target descriptor (for example `"Thread 0x7ffff7d2c6c0 (LWP 1094746)"`).
  QString targetId;
  /// @brief Kernel/OS thread ID (Linux LWP / TID) when known; `0` if unavailable.
  int64_t osTid = 0;
  /// @brief 1-based debugger thread identifier.
  int threadId = 1;
  /// @brief True when this thread is currently selected in the debugger.
  bool isCurrent = false;
};

/// @brief Parse a positive kernel/OS thread ID (LWP / TID) from a debugger target-id or thread descriptor.
/// @details Matches case-insensitive word-bounded `(?:LWP|TID)\s*(\d+)` in linear time,
///          rejecting `0`, negative values, trailing identifier characters, and `int64_t` overflow.
inline int64_t parseOsTidFromTargetId(QStringView raw) {
  const qsizetype n = raw.size();
  auto isWordChar = [](QChar c) -> bool { return c.isLetterOrNumber() || c == u'_'; };
  auto toUpperAscii = [](QChar c) -> char16_t {
    const char16_t u = c.unicode();
    return (u >= u'a' && u <= u'z') ? static_cast<char16_t>(u - u'a' + u'A') : u;
  };

  for (qsizetype i = 0; i + 3 < n; ++i) {
    if (i > 0 && isWordChar(raw[i - 1])) continue;
    const char16_t c0 = toUpperAscii(raw[i]);
    const char16_t c1 = toUpperAscii(raw[i + 1]);
    const char16_t c2 = toUpperAscii(raw[i + 2]);
    const bool isLwp = (c0 == u'L' && c1 == u'W' && c2 == u'P');
    const bool isTid = (c0 == u'T' && c1 == u'I' && c2 == u'D');
    if (!isLwp && !isTid) continue;

    qsizetype j = i + 3;
    while (j < n && raw[j].isSpace()) ++j;
    if (j >= n) continue;
    const qsizetype digitStart = j;
    while (j < n && raw[j].unicode() >= u'0' && raw[j].unicode() <= u'9') ++j;
    if (j == digitStart) continue;
    if (j < n && (raw[j].isLetter() || raw[j] == u'_')) continue;

    constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
    int64_t value = 0;
    bool overflow = false;
    for (qsizetype k = digitStart; k < j; ++k) {
      const int digit = static_cast<int>(raw[k].unicode() - u'0');
      if (value > (kMax - digit) / 10) {
        overflow = true;
        break;
      }
      value = value * 10 + digit;
    }
    if (!overflow && value > 0) return value;
  }
  return 0;
}

/// @brief Resolve the kernel/OS thread ID for a ThreadEntry without falling back to logical threadId.
inline int64_t resolveThreadEntryOsTid(const ThreadEntry& th) {
  if (th.osTid > 0) return th.osTid;
  if (!th.targetId.isEmpty()) {
    if (const int64_t parsed = parseOsTidFromTargetId(th.targetId); parsed > 0) return parsed;
  }
  if (!th.name.isEmpty()) {
    if (const int64_t parsed = parseOsTidFromTargetId(th.name); parsed > 0) return parsed;
  }
  if (!th.topFrameSummary.isEmpty()) {
    if (const int64_t parsed = parseOsTidFromTargetId(th.topFrameSummary); parsed > 0) return parsed;
  }
  return 0;
}

/// @brief Scoped bitmask flags controlling GDB POSIX signal handling (`stop`, `print`, `pass`).
enum class SignalDispositionFlag : uint8_t {
  /// @brief Suppress stopping, printing, and forwarding.
  None = 0,
  /// @brief Suspend target execution when the signal arrives.
  Stop = 1u << 0,
  /// @brief Print a diagnostic message when the signal arrives.
  Print = 1u << 1,
  /// @brief Forward the signal to the target inferior's handler.
  Pass = 1u << 2,
  /// @brief Combined `Stop | Print`.
  StopAndPrint = Stop | Print,
  /// @brief Combined `Stop | Print | Pass`.
  StopPrintPass = Stop | Print | Pass,
};
Q_DECLARE_FLAGS(SignalDispositionFlags, SignalDispositionFlag)
Q_DECLARE_OPERATORS_FOR_FLAGS(SignalDispositionFlags)

/// @brief Debugger stop/print/pass disposition for a POSIX signal (`handle <SIG>`).
struct SignalDisposition {
  /// @brief Canonical signal identifier (for example `"SIGFPE"`, `"SIGUSR1"`).
  QString signal;
  /// @brief True if the debugger suspends execution when the signal arrives.
  bool stop = true;
  /// @brief True if the debugger prints a notice when the signal arrives.
  bool print = true;
  /// @brief True if the signal is delivered to the target application.
  bool pass = false;
  /// @brief Human-readable signal description.
  QString description;

  /// @brief Constructs a `SignalDisposition` by unpacking `flags` for `sig`.
  static SignalDisposition fromFlags(QString sig, SignalDispositionFlags flags, QString desc = QString()) {
    return SignalDisposition{
        std::move(sig),
        flags.testFlag(SignalDispositionFlag::Stop),
        flags.testFlag(SignalDispositionFlag::Print),
        flags.testFlag(SignalDispositionFlag::Pass),
        std::move(desc)};
  }
};

/// @brief Active C++ exception, Linux syscall, `fork`/`exec`, or shared-library (`dlopen`/`dlclose`) catchpoint specification.
struct CatchpointSpec {
  /// @brief Catchpoint event category mapped to GDB MI or console `catch` subcommands.
  enum class Kind {
    /// @brief Break on C++ `throw` (`-catch-throw [-r <regex>]`).
    CppThrow,
    /// @brief Break on C++ `rethrow` (`-catch-rethrow [-r <regex>]`).
    CppRethrow,
    /// @brief Break on C++ `catch` (`-catch-catch [-r <regex>]`).
    CppCatch,
    /// @brief Break on Linux syscall entry/exit (`catch syscall <filter>`).
    Syscall,
    /// @brief Break on process `fork` (`catch fork`).
    Fork,
    /// @brief Break on process `exec` (`catch exec`).
    Exec,
    /// @brief Break on shared-library load / `dlopen` (`-catch-load [-r <regex>]`).
    LoadLib,
    /// @brief Break on shared-library unload / `dlclose` (`-catch-unload [-r <regex>]`).
    UnloadLib
  };
  /// @brief Catchpoint event category.
  Kind kind = Kind::CppThrow;
  /// @brief Optional exception/library regex or space/comma-separated syscall names.
  QString filter;
  /// @brief Assigned debugger catchpoint ID (`> 0` once installed).
  int gdbId = -1;
  /// @brief True when the catchpoint is active.
  bool enabled = true;
};

/// @brief Snapshot descriptor for a GDB Linux `fork` Copy-on-Write process checkpoint (`checkpoint` / `info checkpoints`).
struct ProcessCheckpoint {
  /// @brief GDB checkpoint identifier (`0` = main process, `>= 1` = forked snapshot).
  int id = 0;
  /// @brief Zero-based MPI rank owning this checkpoint.
  int rank = 0;
  /// @brief OS PID of the Copy-on-Write forked snapshot process.
  qint64 forkPid = 0;
  /// @brief Function plus `file:line` or address where the snapshot was captured.
  QString location;
  /// @brief Creation timestamp string.
  QString timestamp;
  /// @brief Optional user-supplied checkpoint note.
  QString note;
  /// @brief True when this checkpoint is currently active (`*` or `Active == y`).
  bool active = false;
};

/// @brief Resolved backend breakpoint record emitted on GDB/MI `^done,bkpt` / `=breakpoint-created` / `=breakpoint-modified` or DAP `setBreakpoints`.
struct ResolvedBreakpointInfo {
  QString requestedFile;
  QString resolvedFile;
  uint64_t resolvedAddress = 0;
  int rank = 0;
  int backendId = -1;
  int requestedLine = 0;
  int resolvedLine = 0;
  bool isAddressBreakpoint = false;
  bool isTemporary = false;
  bool isModified = false;
};

Q_DECLARE_METATYPE(StackFrameEntry)
Q_DECLARE_METATYPE(QVector<StackFrameEntry>)
Q_DECLARE_METATYPE(ThreadEntry)
Q_DECLARE_METATYPE(QVector<ThreadEntry>)
Q_DECLARE_METATYPE(SignalDisposition)
Q_DECLARE_METATYPE(QVector<SignalDisposition>)
Q_DECLARE_METATYPE(CatchpointSpec)
Q_DECLARE_METATYPE(QVector<CatchpointSpec>)
Q_DECLARE_METATYPE(ProcessCheckpoint)
Q_DECLARE_METATYPE(QVector<ProcessCheckpoint>)
Q_DECLARE_METATYPE(ResolvedBreakpointInfo)

/// @brief Polymorphic Qt interface for multi-rank debugger session engines (`GDB/MI3` and `LLDB-DAP`).
/// @par Threading & Rank Indexing
/// Coordinators live on the Qt GUI thread. Conventionally, 1-based `threadId` execution methods
/// map MPI rank `r` to `r + 1` (with `<= 0` targeting all active ranks), while rank-oriented APIs
/// take zero-based `rankId` (`< 0` for all ranks). Subclasses (`GdbRankCoordinator`, `DapCoordinator`)
/// implement the backend-specific wire protocol and advertise capability gaps via `BackendCapabilities`.
class IBackendCoordinator : public QObject {
  Q_OBJECT

 public:
  /// @brief Constructs the coordinator owned by `parent`.
  explicit IBackendCoordinator(QObject* parent = nullptr) : QObject(parent) {}

  /// @brief Virtual destructor for safe polymorphic cleanup.
  ~IBackendCoordinator() override = default;

  /// @brief Steps over the current source line on 1-based `threadId` (`<= 0` = all).
  virtual void stepOver(int threadId) = 0;
  /// @brief Steps into the function call on the current line for `threadId`.
  virtual void stepInto(int threadId) = 0;
  /// @brief Steps out of the current stack frame (`-exec-finish` / DAP `stepOut`).
  virtual void stepOut(int threadId) { Q_UNUSED(threadId); }
  /// @brief Steps a single machine instruction on `threadId` (`rankId + 1`).
  virtual void stepInstruction(int threadId) = 0;
  /// @brief Steps over one machine instruction (`-exec-next-instruction`) on `rank`.
  virtual void nextInstruction(int rank = -1) { Q_UNUSED(rank); }
  /// @brief Runs until source location `filePath:line` (`-exec-until`) on `rank`.
  virtual void runToCursor(const QString& filePath, int line, int rank = -1) {
    Q_UNUSED(filePath); Q_UNUSED(line); Q_UNUSED(rank);
  }
  /// @brief Runs until virtual instruction `address` (`-exec-until *0x...`) on `rank`.
  virtual void runToAddress(uint64_t address, int rank = -1) {
    Q_UNUSED(address); Q_UNUSED(rank);
  }
  /// @brief Relocates the program counter to `filePath:line` (`-exec-jump`) on `rank`.
  virtual void jumpToLocation(const QString& filePath, int line, int rank = -1) {
    Q_UNUSED(filePath); Q_UNUSED(line); Q_UNUSED(rank);
  }
  /// @brief Relocates the program counter to `address` (`-exec-jump *0x...`) on `rank`.
  virtual void jumpToAddress(uint64_t address, int rank = -1) {
    Q_UNUSED(address); Q_UNUSED(rank);
  }
  /// @brief Forces an immediate return from the active frame (`-exec-return [expr]`).
  virtual void forceEarlyReturn(const QString& returnExpr = QString(), int rank = -1) {
    Q_UNUSED(returnExpr); Q_UNUSED(rank);
  }
  /// @brief Resumes execution of 1-based `threadId` (`<= 0` resumes all ranks).
  virtual void continueExecution(int threadId) = 0;
  /// @brief Resumes zero-based MPI `rankId` (`< 0` resumes all ranks).
  virtual void continueRank(int rankId) {
    if (rankId < 0) continueExecution(-1);
    else continueExecution(rankId + 1);
  }
  /// @brief Interrupts and pauses 1-based `threadId` (`<= 0` pauses all ranks).
  virtual void pauseExecution(int threadId) = 0;
  /// @brief Interrupts and pauses zero-based `rankId` (`< 0` pauses all ranks).
  virtual void pauseRank(int rankId) { if (rankId < 0) haltAll(); else pauseExecution(rankId + 1); }
  /// @brief Interrupts and pauses all active ranks/threads.
  virtual void haltAll() { pauseExecution(-1); }

  /// @brief Enables or disables GDB Process Record time-travel recording on `rank`.
  virtual void setReverseRecordingEnabled(int rank, bool enabled) {
    if (enabled) m_reverseRecordingRanks.insert((std::max)(0, rank));
    else m_reverseRecordingRanks.remove((std::max)(0, rank));
  }
  /// @brief Returns true when time-travel recording is active on `rank`.
  virtual bool isReverseRecordingEnabled(int rank) const {
    return m_reverseRecordingRanks.contains((std::max)(0, rank));
  }
  /// @brief Runs backward in recorded history until the previous breakpoint or boundary.
  virtual void reverseContinue(int rank) { Q_UNUSED(rank); }
  /// @brief Steps backward over the previous source statement on `rank`.
  virtual void reverseStepOver(int rank) { Q_UNUSED(rank); }
  /// @brief Steps backward into the previous function call on `rank`.
  virtual void reverseStepInto(int rank) { Q_UNUSED(rank); }
  /// @brief Steps backward by one machine instruction on `rank`.
  virtual void reverseStepInstruction(int rank) { Q_UNUSED(rank); }

  /// @brief Evaluates `expression` in the active stack frame of `rankId`.
  virtual void evaluateExpression(int rankId, const QString& expression) = 0;
  /// @brief Terminates all attached debugger processes and MPI ranks.
  virtual void terminateSession() = 0;
  /// @brief Reads `count` target memory bytes starting at `memoryReference` on `rankId`.
  virtual void readMemory(int rankId, const QString& memoryReference, int count) = 0;
  /// @brief Spawns a parallel debugging session for `binaryPath` across `ranks`.
  virtual void launchParallelSession(const QString& binaryPath, int ranks) = 0;
  /// @brief Spawns a parallel debugging session with explicit MPI launcher flags `mpiArgs`.
  virtual void launchParallelSession(const QString& binaryPath,
                                     int ranks,
                                     const QString& mpiArgs) {
    Q_UNUSED(mpiArgs);
    launchParallelSession(binaryPath, ranks);
  }

  /// @brief Stores inferior CLI `targetArgs` and `workingDir` for the next launch.
  virtual void setTargetExecutionContext(const QString& targetArgs, const QString& workingDir) {
    setProperty("gridlock_target_args", targetArgs);
    setProperty("gridlock_working_dir", workingDir);
  }
  /// @brief Returns the configured inferior command-line arguments string.
  QString targetArguments() const { return property("gridlock_target_args").toString(); }
  /// @brief Returns the configured inferior working directory path.
  QString workingDirectory() const { return property("gridlock_working_dir").toString(); }

  /// @brief Supplemental per-breakpoint options (`ignoreCount`, logpoint message, enablement, temporary one-shot flag, and hit commands).
  struct BreakpointExtraOptions {
    /// @brief Non-empty trace template for non-suspending logpoints.
    QString logMessage;
    /// @brief Automated GDB command lines executed on hit (`-break-commands`).
    QStringList commands;
    /// @brief Hits to ignore before suspending (`0` stops immediately).
    int ignoreCount = 0;
    /// @brief False when non-destructively disabled via `-break-disable`.
    bool enabled = true;
    /// @brief True for one-shot temporary breakpoints (`-break-insert -t`).
    bool temporary = false;
  };

  /// @brief Complete breakpoint specification tracked across ranks and UI models.
  struct BreakpointSpec {
    /// @brief Source file path (empty for pure regex or symbolic breakpoints).
    QString file;
    /// @brief Optional boolean condition expression.
    QString condition;
    /// @brief Optional non-suspending logpoint template.
    QString logMessage;
    /// @brief Automated GDB command list executed on hit.
    QStringList commands;
    /// @brief Regex pattern for `rbreak`-created breakpoints.
    QString regexPattern;
    /// @brief C++/Fortran symbol or signature for symbolic pending breakpoints.
    QString symbol;
    /// @brief 1-based source line number.
    int line = 0;
    /// @brief Zero-based MPI rank filter (`-1` = all ranks).
    int rankFilter = -1;
    /// @brief Hits to ignore before suspending.
    int ignoreCount = 0;
    /// @brief Backend-assigned breakpoint number (`> 0` once installed).
    int gdbId = -1;
    /// @brief True when armed; false when disabled non-destructively.
    bool enabled = true;
    /// @brief True for one-shot temporary breakpoints.
    bool temporary = false;
    /// @brief True when `-f` pending shared-library resolution is enabled.
    bool pending = true;
  };

  /// @brief Installs a breakpoint at `file:line` with optional `condition` and `rankFilter` (`-1` = all ranks).
  virtual void setBreakpoint(const QString& file,
                             int line,
                             const QString& condition = QString(),
                             int rankFilter = -1) = 0;
  /// @brief Installs a breakpoint at `file:line` across multiple `rankTargets` without deleting earlier targets.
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
  /// @brief Removes the breakpoint at `file:line` across active ranks.
  virtual void removeBreakpoint(const QString& file, int line) {
    Q_UNUSED(file);
    Q_UNUSED(line);
  }
  /// @brief Configures `ignoreCount` and non-suspending `logMessage` for `file:line`.
  virtual void configureBreakpointOptions(const QString& file, int line, int ignoreCount, const QString& logMessage) {
    auto& opts = m_breakpointExtras[QStringLiteral("%1:%2").arg(file).arg(line)];
    opts.ignoreCount = (std::max)(0, ignoreCount);
    opts.logMessage = logMessage.trimmed();
  }
  /// @brief Non-destructively enables or disables the breakpoint at `filePath:line`.
  virtual void setBreakpointEnabled(const QString& filePath, int line, bool enabled) {
    m_breakpointExtras[QStringLiteral("%1:%2").arg(filePath).arg(line)].enabled = enabled;
  }
  /// @brief Inserts a one-shot temporary breakpoint (`tbreak`) at `filePath:line`.
  virtual void insertTemporaryBreakpoint(const QString& filePath,
                                         int line,
                                         const QString& condition = QString(),
                                         int targetRank = -1) {
    Q_UNUSED(condition); Q_UNUSED(targetRank);
    m_breakpointExtras[QStringLiteral("%1:%2").arg(filePath).arg(line)].temporary = true;
  }
  /// @brief Installs function-symbol regex breakpoints via GDB `rbreak <regexPattern>`.
  virtual void insertRegexBreakpoint(const QString& regexPattern) { Q_UNUSED(regexPattern); }
  /// @brief Trims whitespace and strips any leading `[fn] ` UI display prefix from a symbol name.
  [[nodiscard]] static QString normalizeSymbolicName(const QString& rawSymbol) {
    QString s = rawSymbol.trimmed();
    while (s.startsWith(QLatin1String("[fn]"), Qt::CaseInsensitive)) {
      const QString rest = s.mid(4);
      if (!rest.isEmpty() && !rest.at(0).isSpace()) break;
      s = rest.trimmed();
    }
    return s;
  }
  /// @brief Installs a symbolic/pending function breakpoint (`-break-insert -f`).
  virtual void setSymbolicBreakpoint(const QString& symbol,
                                     const QString& condition = QString(),
                                     int rankFilter = -1,
                                     bool pending = true) {
    Q_UNUSED(symbol); Q_UNUSED(condition); Q_UNUSED(rankFilter); Q_UNUSED(pending);
  }
  /// @brief Installs a symbolic breakpoint across multiple `rankTargets` without deleting earlier targets.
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
  /// @brief Removes a symbolic function breakpoint across ranks.
  virtual void removeSymbolicBreakpoint(const QString& symbol) { Q_UNUSED(symbol); }
  /// @brief Enables or disables a symbolic function breakpoint across ranks.
  virtual void setSymbolicBreakpointEnabled(const QString& symbol, bool enabled) {
    Q_UNUSED(symbol); Q_UNUSED(enabled);
  }
  /// @brief Returns true when @p symbol is already tracked (pending or resolved) by this coordinator.
  [[nodiscard]] virtual bool hasSymbolicBreakpoint(const QString& symbol) const {
    Q_UNUSED(symbol);
    return false;
  }
  /// @brief Attaches or clears automated GDB hit commands for `filePath:line`.
  virtual void setBreakpointCommands(const QString& filePath, int line, const QStringList& commands) {
    m_breakpointExtras[QStringLiteral("%1:%2").arg(filePath).arg(line)].commands = commands;
  }
  /// @brief Returns configured extra breakpoint options for `filePath:line`.
  BreakpointExtraOptions breakpointExtraOptions(const QString& filePath, int line) const {
    return m_breakpointExtras.value(QStringLiteral("%1:%2").arg(filePath).arg(line));
  }
  /// @brief Installs or removes an exact instruction-address breakpoint (`*0x...`).
  virtual void setAddressBreakpoint(uint64_t address, bool enabled, int rankFilter = -1) {
    Q_UNUSED(address); Q_UNUSED(enabled); Q_UNUSED(rankFilter);
  }
  /// @brief Clears all active breakpoints tracked by this coordinator.
  virtual void clearBreakpoints() = 0;

  /// @brief Returns the canonical engine identifier (`"gdb"` or `"lldb-dap"`).
  virtual QString activeEngineName() const = 0;
  /// @brief Returns the OS PID of MPI `rank`, or `0` when not running.
  virtual qint64 pidForRank(int rank) const = 0;
  /// @brief Attaches directly to running local process `pid`; returns true on launch.
  virtual bool attachToProcess(qint64 pid) = 0;
  /// @brief Returns the filesystem path of the currently loaded target executable.
  virtual QString currentBinaryPath() const = 0;
  /// @brief Returns the number of MPI rank processes in the active session.
  virtual int processCount() const = 0;

  /// @brief Queries up to 64 call-stack frames and OS/OpenMP threads for `rank`.
  virtual void requestStackAndThreads(int rank) { Q_UNUSED(rank); }
  /// @brief Registers `varName` for automatic cross-rank watch evaluation on stops.
  virtual void registerWatchVariable(const QString& varName) { Q_UNUSED(varName); }
  /// @brief Unregisters `varName` from automatic cross-rank watch evaluation.
  virtual void unregisterWatchVariable(const QString& varName) { Q_UNUSED(varName); }
  /// @brief Requests top-level local variables for `rankId` in the active frame.
  virtual void requestFrameLocals(int rankId) { Q_UNUSED(rankId); }
  /// @brief Requests DAP child variables for `variablesReference` on `rankId`.
  virtual void requestVariablesForReference(int rankId, int variablesReference) {
    Q_UNUSED(rankId);
    Q_UNUSED(variablesReference);
  }
  /// @brief Creates a GDB/MI variable object (`-var-create`) on `rankId`.
  virtual void createVariableObject(int rankId, const QString& varobjName, const QString& expression) {
    Q_UNUSED(rankId);
    Q_UNUSED(varobjName);
    Q_UNUSED(expression);
  }
  /// @brief Lists children of GDB/MI variable object `varobjName` on `rankId`.
  virtual void listVariableObjectChildren(int rankId, const QString& varobjName) {
    Q_UNUSED(rankId);
    Q_UNUSED(varobjName);
  }
  /// @brief Deletes GDB/MI variable object `varobjName` on `rankId`.
  virtual void deleteVariableObject(int rankId, const QString& varobjName) {
    Q_UNUSED(rankId);
    Q_UNUSED(varobjName);
  }
  /// @brief Evaluates `&<symbolName>` with MI `token` on `rankId`.
  virtual void evaluateTokenizedAddress(int rankId, int token, const QString& symbolName) {
    Q_UNUSED(rankId);
    Q_UNUSED(token);
    Q_UNUSED(symbolName);
  }
  /// @brief Selects `threadId` and `frameLevel` on `rank`, refreshing locals, registers, and active source location.
  virtual void selectStackFrame(int rank, int threadId, int frameLevel) {
    Q_UNUSED(rank);
    Q_UNUSED(threadId);
    Q_UNUSED(frameLevel);
  }

  /// @brief Hardware debug register access trigger mode for data watchpoints.
  enum class WatchpointAccessMode {
    /// @brief Break on memory write (`-break-watch` / DAP `"write"`).
    Write = 0,
    /// @brief Break on memory read (`-break-watch -r` / DAP `"read"`).
    Read = 1,
    /// @brief Break on memory read or write (`-break-watch -a` / DAP `"readWrite"`).
    ReadWrite = 2
  };

  /// @brief Dispatches a sanitized CLI or MI debugger command to `rank` (`< 0` = all).
  Q_INVOKABLE virtual void sendDebuggerCommand(int rank, const QString& command) {
    Q_UNUSED(rank);
    Q_UNUSED(command);
  }
  /// @brief Modifies lvalue `expression` to `newValue` on `rank`.
  virtual void writeVariableValue(int rank, const QString& expression, const QString& newValue) {
    Q_UNUSED(rank); Q_UNUSED(expression); Q_UNUSED(newValue);
  }
  /// @brief Modifies CPU register `regName` to `newValue` on `rank`.
  virtual void writeRegisterValue(int rank, const QString& regName, const QString& newValue) {
    Q_UNUSED(rank); Q_UNUSED(regName); Q_UNUSED(newValue);
  }
  /// @brief Arms a hardware data watchpoint on `expression` across `rankFilter`.
  virtual void setDataWatchpoint(const QString& expression,
                                 WatchpointAccessMode mode,
                                 int rankFilter = -1) {
    Q_UNUSED(expression);
    Q_UNUSED(mode);
    Q_UNUSED(rankFilter);
  }
  /// @brief Qt meta-invokable overload forwarding integer `mode` (`0`=Write, `1`=Read, `2`=ReadWrite).
  Q_INVOKABLE void setDataWatchpoint(const QString& expression,
                                     int mode,
                                     int rankFilter = -1) {
    const WatchpointAccessMode parsedMode =
        (mode == 1)   ? WatchpointAccessMode::Read
        : (mode == 2) ? WatchpointAccessMode::ReadWrite
                      : WatchpointAccessMode::Write;
    setDataWatchpoint(expression, parsedMode, rankFilter);
  }
  /// @brief Deletes any active hardware watchpoint matching `expression` across ranks.
  Q_INVOKABLE virtual void removeDataWatchpoint(const QString& expression) {
    Q_UNUSED(expression);
  }
  /// @brief Queries child fields/elements for composite `parentExpression` on `rank`.
  virtual void requestVariableChildren(int rank, const QString& parentExpression) {
    Q_UNUSED(rank);
    Q_UNUSED(parentExpression);
  }
  /// @brief Returns a human-readable summary of the active session's launch command.
  virtual QString lastLaunchCommandSummary() const { return {}; }
  /// @brief Configures `Stop`/`Print`/`Pass` disposition for `signalName` across ranks.
  virtual void setSignalDisposition(const QString& signalName,
                                    SignalDispositionFlags flags) {
    Q_UNUSED(signalName);
    Q_UNUSED(flags);
  }
  /// @brief Requests the current POSIX signal disposition table (`info handle`).
  virtual void requestSignalDispositions() {}
  /// @brief Installs a C++ exception, syscall, `fork`/`exec`, or library catchpoint.
  virtual void insertCatchpoint(const CatchpointSpec& spec) { Q_UNUSED(spec); }
  /// @brief Removes an installed catchpoint by its handle or debugger ID `gdbId`.
  virtual void removeCatchpoint(int gdbId) { Q_UNUSED(gdbId); }
  /// @brief Queries live debugger tab completions for `prefix`.
  virtual void requestConsoleCompletions(const QString& prefix) { Q_UNUSED(prefix); }
  /// @brief Creates a Linux `fork` CoW process checkpoint on `rank` with optional `note`.
  virtual void createCheckpoint(int rank, const QString& note = QString()) { Q_UNUSED(rank); Q_UNUSED(note); }
  /// @brief Restores saved CoW `checkpointId` on `rank`.
  virtual void restoreCheckpoint(int rank, int checkpointId) { Q_UNUSED(rank); Q_UNUSED(checkpointId); }
  /// @brief Deletes saved CoW `checkpointId` on `rank`.
  virtual void deleteCheckpoint(int rank, int checkpointId) { Q_UNUSED(rank); Q_UNUSED(checkpointId); }
  /// @brief Requests the active checkpoint table (`info checkpoints`) for `rank`.
  virtual void requestCheckpoints(int rank) { Q_UNUSED(rank); }
  /// @brief Pre-validates debugger and MPI launcher binaries before marking ranks `Running`.
  virtual bool validateLaunchEnvironment(int ranks, QString* outError = nullptr) const {
    Q_UNUSED(ranks);
    Q_UNUSED(outError);
    return true;
  }
  /// @brief Writes raw `data` bytes at virtual `address` in `rankId`'s live process.
  virtual void writeMemory(int rankId, uint64_t address, const QByteArray& data) {
    Q_UNUSED(rankId);
    Q_UNUSED(address);
    Q_UNUSED(data);
  }
  /// @brief Configures GDB thread scheduler-locking mode (`"off"`, `"on"`, `"step"`, or `"replay"`).
  virtual bool setSchedulerLockingMode(const QString& mode, QString* outError = nullptr) {
    Q_UNUSED(mode);
    if (outError) *outError = QStringLiteral("Scheduler locking is unsupported by the active debugger backend (requires GDB/MI3).");
    return false;
  }
  /// @brief Loads a post-mortem core dump file (with optional symbol binary) for inspection.
  virtual bool loadCoreDump(const QString& coreFilePath,
                            const QString& executablePath = QString(),
                            QString* outError = nullptr) {
    Q_UNUSED(coreFilePath);
    Q_UNUSED(executablePath);
    if (outError) *outError = QStringLiteral("Core dump loading is unsupported by the active debugger backend (requires GDB/MI3).");
    return false;
  }
  /// @brief Returns the active stack-frame source language resolved for `rank`.
  virtual gridlock::SourceLanguage activeLanguageForRank(int rank) const {
    Q_UNUSED(rank);
    return gridlock::SourceLanguage::Unknown;
  }

 signals:
  /// @brief Emitted when `rankId` stops or switches frames to `file:line`.
  void locationChanged(int rankId, const QString& file, int line);
  /// @brief Emitted when `rank`'s active frame source language changes.
  void frameLanguageChanged(int rank, gridlock::SourceLanguage language);
  /// @brief Emitted strictly on genuine debugger target stops (`*stopped` / `^connected`), never on user stack-frame selections.
  void rankStopped(int rank,
                   int threadId,
                   const QString& reason,
                   const QString& file,
                   int line,
                   const QString& func,
                   uint64_t pc);
  /// @brief Emitted when `evaluateExpression()` completes on `rankId`.
  void expressionEvaluated(int rankId, const QString& expr, const QString& result);
  /// @brief Emitted when stdout/stderr or debugger console text arrives.
  void targetOutputReceived(const QString& category, const QString& output);
  /// @brief Emitted when target program stdout/stderr arrives for `rank` (stripped of MI protocol framing).
  void programOutputReceived(int rank, const QString& text, bool isError);
  /// @brief Emitted when a raw memory read from `rankId` at `address` completes.
  void memoryRead(int rankId, const QString& address, const QByteArray& data);
  /// @brief Emitted when CPU register values for `rankId` are refreshed.
  void registersUpdated(int rankId, const QJsonArray& registers);
  /// @brief Emitted when call-stack frames are parsed for `rank`.
  void stackTraceUpdated(int rank, const QVector<StackFrameEntry>& frames);
  /// @brief Emitted when child entries for `parentExpression` on `rank` are resolved.
  void variableChildrenUpdated(int rank,
                               const QString& parentExpression,
                               const QVariantList& children);
  /// @brief Emitted when `-stack-list-variables` produces local symbol names on `rankId`.
  void stackVariableNamesListed(int rankId, const QStringList& names);
  /// @brief Emitted when `-var-create` creates a root GDB variable object on `rankId`.
  void variableObjectCreated(int rankId, const QString& varobjName,
                             const QString& symbolName, const QString& type,
                             const QString& value, int numChildren);
  /// @brief Emitted when `-var-list-children` lists children of `parentVarObjName`.
  void variableObjectChildrenListed(int rankId,
                                    const QString& parentVarObjName,
                                    const QVariantList& children);
  /// @brief Emitted when tokenized `<token>-data-evaluate-expression "&(...)"` resolves.
  void tokenizedAddressEvaluated(int rankId, int token,
                                 const QString& hexAddress);
  /// @brief Emitted by DAP backends when structured variables arrive for `parentVariablesReference`.
  void dapLocalsUpdated(int rankId, int parentVariablesReference,
                        const QJsonArray& variables);
  /// @brief Emitted by DAP backends when frame scopes arrive for `rankId`.
  void dapScopesUpdated(int rankId, const QJsonArray& scopes);
  /// @brief Emitted when OS/OpenMP thread descriptors are parsed for `rank`.
  void threadsUpdated(int rank, const QVector<ThreadEntry>& threads);
  /// @brief Emitted when an interactive console/REPL command on `rank` outputs text.
  void debuggerConsoleOutput(int rank, const QString& output, bool isError);
  /// @brief Emitted when a hardware watchpoint fires on `rank` (`oldValue` -> `newValue`).
  void watchpointHit(int rank,
                     const QString& expression,
                     const QString& oldValue,
                     const QString& newValue);
  /// @brief Emitted when `info handle` signal dispositions are parsed for `rank`.
  void signalDispositionsReady(int rank, const QVector<SignalDisposition>& dispositions);
  /// @brief Emitted whenever the active catchpoint list changes.
  void catchpointsUpdated(const QVector<CatchpointSpec>& catchpoints);
  /// @brief Emitted when debugger tab completions for `prefix` are resolved.
  void consoleCompletionsReady(const QString& prefix, const QStringList& completions);
  /// @brief Emitted when a backend breakpoint record (including `rbreak`) is created.
  void breakpointRecordCreated(int rank, const QString& file, int line, int gdbId, bool temporary);
  /// @brief Emitted when GDB/LLDB resolves or modifies a breakpoint's exact instruction address and/or source line.
  void breakpointResolved(const ResolvedBreakpointInfo& info);
  /// @brief Emitted when a one-shot temporary breakpoint fires and auto-deletes.
  void temporaryBreakpointHit(int rank, const QString& file, int line);
  /// @brief Emitted when the CoW process checkpoint list for `rank` updates.
  void checkpointsReady(int rank, const QVector<ProcessCheckpoint>& checkpoints);
  /// @brief Emitted when launch or attach fails asynchronously (for example `yama/ptrace_scope` `EPERM`).
  void sessionErrorOccurred(const QString& errorMessage);

 protected:
  /// @brief Extra per-breakpoint options keyed by `"file:line"`.
  QHash<QString, BreakpointExtraOptions> m_breakpointExtras;
  /// @brief Set of ranks with active GDB Process Record time-travel recording.
  QSet<int> m_reverseRecordingRanks;
};

/// @brief Top-level convenience alias for hardware data watchpoint access modes.
using WatchpointAccessMode = IBackendCoordinator::WatchpointAccessMode;
