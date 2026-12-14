/// @file EventPointTypes.hpp
/// @brief Unified Execution Control domain model covering source and symbolic breakpoints, watchpoints, catchpoints, tracepoints/logpoints, MPI event points, paired Timepoints, trigger scopes, hit policies, ordered action pipelines, and immutable hit history records.

#pragma once

#include "../hpc/IBackendCoordinator.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

namespace gridlock::core::execution {

/// @brief Unified execution-control event point category.
enum class EventPointType : uint8_t {
  /// @brief File and 1-based line breakpoint (`BP-*`).
  SourceBreakpoint = 0,
  /// @brief Function or mangled symbol breakpoint supporting pending shared-library resolution (`SB-*`).
  SymbolicBreakpoint = 1,
  /// @brief Hardware or software data watchpoint (`WP-*`).
  Watchpoint = 2,
  /// @brief Exception, syscall, or shared-library load/unload catchpoint (`CP-*`).
  Catchpoint = 3,
  /// @brief Non-stopping log/trace probe (`TP-*`).
  Tracepoint = 4,
  /// @brief Semantic MPI runtime event (`ME-*`).
  MpiEvent = 5,
  /// @brief Paired `Start -> End` monotonic latency probe (`TM-*`).
  Timepoint = 6,
};

/// @brief Runtime catchpoint sub-category (`throw`, `rethrow`, `catch`, `syscall`, `fork`, `exec`, `load`, `unload`).
enum class CatchpointEventKind : uint8_t {
  /// @brief C++ exception throw (`catch throw`).
  CppThrow = 0,
  /// @brief C++ exception rethrow (`catch rethrow`).
  CppRethrow = 1,
  /// @brief C++ exception handler entry (`catch catch`).
  CppCatch = 2,
  /// @brief Linux syscall entry/exit (`catch syscall`).
  Syscall = 3,
  /// @brief Process `fork` catchpoint (`catch fork`).
  Fork = 4,
  /// @brief Process `exec` catchpoint (`catch exec`).
  Exec = 5,
  /// @brief Shared library `dlopen`/load (`catch load`).
  LoadLib = 6,
  /// @brief Shared library `dlclose`/unload (`catch unload`).
  UnloadLib = 7,
};

/// @brief MPI-level semantic event category monitored via PMPI/GDB hooks.
enum class MpiEventKind : uint8_t {
  /// @brief Entry into a collective primitive (`MPI_Barrier`, `MPI_Allreduce`, etc.).
  CollectiveCall = 0,
  /// @brief Entry into a point-to-point primitive (`MPI_Send`, `MPI_Recv`, etc.).
  PointToPointCall = 1,
  /// @brief Divergent collective operation or root mismatch across ranks.
  CollectiveMismatch = 2,
  /// @brief Unfreed non-blocking `MPI_Request` leak detection.
  RequestLeak = 3,
  /// @brief Control-flow divergence across ranks on a communicator.
  RankDivergence = 4,
  /// @brief Rank entered `MPI_Finalize()`.
  FinalizeReached = 5,
  /// @brief OpenMP parallel region entered (`#pragma omp parallel` / `GOMP_parallel` / `__kmpc_fork_call`).
  OpenMpParallelEnter = 6,
  /// @brief OpenMP parallel region exited.
  OpenMpParallelExit = 7,
  /// @brief OpenMP barrier stall / straggler detected (`GOMP_barrier` / `__kmpc_barrier`).
  OpenMpBarrierStall = 8,
  /// @brief OpenMP lock or `#pragma omp critical` contention / AB-BA cycle detected.
  OpenMpLockContention = 9,
};

/// @brief Rank or thread scope selector determining which execution contexts may trigger an event point.
enum class TriggerScopeKind : uint8_t {
  /// @brief Trigger on every MPI rank.
  AllRanks = 0,
  /// @brief Trigger on inclusive rank interval `[rangeStart, rangeEnd]`.
  RankRange = 1,
  /// @brief Trigger on explicit rank set `ranks`.
  RankList = 2,
  /// @brief Trigger strictly on `(targetRank, targetThreadId)`.
  CurrentThread = 3,
};

/// @brief Rank and thread scope specification (`AllRanks`, `0-7`, `{0,2,5}`, or `(rank, threadId)`).
struct TriggerScope {
  /// @brief Active scope matching mode.
  TriggerScopeKind kind = TriggerScopeKind::AllRanks;
  /// @brief Inclusive lower rank bound when `kind == TriggerScopeKind::RankRange`.
  int rangeStart = 0;
  /// @brief Inclusive upper rank bound when `kind == TriggerScopeKind::RankRange`.
  int rangeEnd = 0;
  /// @brief Explicit rank set when `kind == TriggerScopeKind::RankList`.
  QVector<int> ranks;
  /// @brief Target MPI rank when `kind == TriggerScopeKind::CurrentThread`.
  int targetRank = 0;
  /// @brief Target 1-based OS/GDB thread ID when `kind == TriggerScopeKind::CurrentThread`.
  int targetThreadId = 1;

  /// @brief Constructs a scope matching all ranks.
  [[nodiscard]] static TriggerScope allRanks() { return {}; }
  /// @brief Constructs a normalized inclusive rank-range scope `[min(first,last), max(first,last)]`.
  [[nodiscard]] static TriggerScope rankRange(int first, int last) {
    TriggerScope s;
    s.kind = TriggerScopeKind::RankRange;
    s.rangeStart = (first <= last) ? first : last;
    s.rangeEnd = (first <= last) ? last : first;
    return s;
  }
  /// @brief Constructs an explicit rank-list scope from `list`.
  [[nodiscard]] static TriggerScope rankList(QVector<int> list) {
    TriggerScope s;
    s.kind = TriggerScopeKind::RankList;
    s.ranks = std::move(list);
    return s;
  }
  /// @brief Constructs a single-thread scope targeting `(rank, threadId)`.
  [[nodiscard]] static TriggerScope currentThread(int rank, int threadId) {
    TriggerScope s;
    s.kind = TriggerScopeKind::CurrentThread;
    s.targetRank = rank;
    s.targetThreadId = threadId;
    return s;
  }
  /// @brief Converts a legacy integer rank filter (`< 0` for all ranks) to a `TriggerScope`.
  [[nodiscard]] static TriggerScope fromLegacyRankFilter(int rankFilter) {
    return (rankFilter < 0) ? allRanks() : rankList({rankFilter});
  }
  /// @brief Converts this scope to a legacy single-rank filter (`-1` when matching multiple or all ranks).
  [[nodiscard]] int toLegacyRankFilter() const noexcept {
    switch (kind) {
      case TriggerScopeKind::AllRanks: return -1;
      case TriggerScopeKind::RankRange: return (rangeStart == rangeEnd) ? rangeStart : -1;
      case TriggerScopeKind::RankList: return (ranks.size() == 1) ? ranks.first() : -1;
      case TriggerScopeKind::CurrentThread: return targetRank;
    }
    return -1;
  }
  /// @brief Returns true when `rank` falls within this scope (ignoring thread ID).
  [[nodiscard]] bool matchesRank(int rank) const noexcept {
    switch (kind) {
      case TriggerScopeKind::AllRanks:
        return true;
      case TriggerScopeKind::RankRange: {
        const int lo = (rangeStart <= rangeEnd) ? rangeStart : rangeEnd;
        const int hi = (rangeStart <= rangeEnd) ? rangeEnd : rangeStart;
        return rank >= lo && rank <= hi;
      }
      case TriggerScopeKind::RankList:
        return ranks.contains(rank);
      case TriggerScopeKind::CurrentThread:
        return rank == targetRank;
    }
    return false;
  }
  /// @brief Formats the scope into compact notation (`"All Ranks"`, `"0-7"`, `"0,2,5"`, or `"R0:T2"`).
  [[nodiscard]] QString toDisplayString() const;
  /// @brief Parses a user-entered rank scope string into a `TriggerScope`.
  [[nodiscard]] static TriggerScope parseSpec(const QString& spec);
};

/// @brief Hit-count gating rule evaluated after scope and condition checks pass.
enum class HitPolicyKind : uint8_t {
  /// @brief Fire on every matching hit.
  Always = 0,
  /// @brief Fire when `hitCount % threshold == 0` (`threshold >= 1`).
  EveryNthHit = 1,
  /// @brief Skip the first `threshold` hits and fire when `hitCount > threshold`.
  AfterNthHit = 2,
  /// @brief Fire on the first hit and automatically disable the event point.
  Once = 3,
};

/// @brief Hit-count gating configuration paired with a `HitPolicyKind`.
struct HitPolicy {
  /// @brief Active hit-count gating strategy.
  HitPolicyKind kind = HitPolicyKind::Always;
  /// @brief Modulo or skip threshold `N` (clamped to `>= 1` for `EveryNthHit`).
  uint32_t threshold = 1;

  /// @brief Constructs a policy firing on every hit.
  [[nodiscard]] static HitPolicy always() noexcept { return {HitPolicyKind::Always, 1}; }
  /// @brief Constructs a modulo policy firing every `n`-th hit (`n == 0` clamps to `1`).
  [[nodiscard]] static HitPolicy everyNth(uint32_t n) noexcept {
    return {HitPolicyKind::EveryNthHit, n == 0 ? 1u : n};
  }
  /// @brief Constructs a policy that skips the first `n` matching hits.
  [[nodiscard]] static HitPolicy afterNth(uint32_t n) noexcept {
    return {HitPolicyKind::AfterNthHit, n};
  }
  /// @brief Constructs a one-shot policy that auto-disables after the first hit.
  [[nodiscard]] static HitPolicy once() noexcept { return {HitPolicyKind::Once, 1}; }
};

/// @brief Execution scope halted when a `Suspend` action executes.
enum class SuspendScope : uint8_t {
  /// @brief Halt every active MPI rank.
  AllRanks = 0,
  /// @brief Halt only the rank that triggered the event point.
  TriggeringRank = 1,
  /// @brief Halt peer ranks sharing the triggering rank's MPI communicator.
  CommunicatorRanks = 2,
  /// @brief Halt only the triggering OS thread (non-stop mode).
  CurrentThread = 3,
};

/// @brief Composable action primitive executed inside an `EventPointSpec::actions` pipeline.
enum class EventActionKind : uint8_t {
  /// @brief Suspend target ranks/threads according to `EventAction::suspendScope`.
  Suspend = 0,
  /// @brief Interpolate `{expr}` placeholders and log a formatted trace message.
  LogMessage = 1,
  /// @brief Capture the active stack trace into `HitHistoryRecord::capturedFrames`.
  CaptureStack = 2,
  /// @brief Create a Linux `fork` Copy-on-Write checkpoint via `CheckpointManager`.
  CreateCheckpoint = 3,
  /// @brief Read `captureByteCount` bytes from `payload` expression or hex address.
  CaptureMemory = 4,
  /// @brief Run an inline Lua snippet or `.lua` script file through the LuaJIT host.
  ExecuteLua = 5,
  /// @brief Dispatch raw GDB/MI or LLDB commands on the triggering rank.
  RunDebuggerCommands = 6,
  /// @brief Enable downstream `targetEventPointId`.
  EnableEventPoint = 7,
  /// @brief Disable `targetEventPointId`.
  DisableEventPoint = 8,
  /// @brief Surface a transient user notification banner or toast.
  NotifyUser = 9,
};

/// @brief Execution source mode for `EventActionKind::ExecuteLua`.
enum class LuaExecutionMode : uint8_t {
  /// @brief Execute a `.lua` file from `EventAction::luaScriptPath`.
  ScriptFile = 0,
  /// @brief Execute inline Lua source from `EventAction::payload`.
  InlineSnippet = 1,
};

/// @brief Single named or positional argument evaluated on hit and passed to `ExecuteLua`.
struct LuaArgSpec {
  /// @brief Optional Lua identifier (`args.<name>` / `ctx.args.<name>`); empty for positional (`...` / `args[i]`).
  QString name;
  /// @brief Inferior variable/expression (e.g. `u[i]`, `$pc`) or literal (`"tag"`, `1e-6`, `true`).
  QString expression;

  bool operator==(const LuaArgSpec& other) const noexcept = default;

  /// @brief Parses a comma- or semicolon-separated argument string (respecting quotes and brackets) into `LuaArgSpec` entries.
  [[nodiscard]] static QVector<LuaArgSpec> parseArgList(const QString& specText);
  /// @brief Formats `args` as a compact comma-separated string (`name=expr, expr2`).
  [[nodiscard]] static QString formatArgList(const QVector<LuaArgSpec>& args);
};

/// @brief Single configurable action step inside an event point's ordered action pipeline.
struct EventAction {
  /// @brief Action primitive kind.
  EventActionKind kind = EventActionKind::Suspend;
  /// @brief Primary template, expression, note, message, or inline Lua code.
  QString payload;
  /// @brief Raw debugger command list for `RunDebuggerCommands`.
  QStringList commands;
  /// @brief Target event point ID for `EnableEventPoint` / `DisableEventPoint`.
  uint64_t targetEventPointId = 0;
  /// @brief Byte count to read for `CaptureMemory`.
  uint64_t captureByteCount = 256;
  /// @brief Halt granularity for `Suspend`.
  SuspendScope suspendScope = SuspendScope::AllRanks;
  /// @brief Script-file vs. inline-snippet mode for `ExecuteLua`.
  LuaExecutionMode luaMode = LuaExecutionMode::ScriptFile;
  /// @brief Filesystem path to a `.lua` script when `luaMode == LuaExecutionMode::ScriptFile`.
  QString luaScriptPath;
  /// @brief Ordered named/positional variable or expression arguments evaluated on hit for `ExecuteLua`.
  QVector<LuaArgSpec> luaArgs;

  /// @brief Builds a `Suspend` action halting `scope`.
  [[nodiscard]] static EventAction suspend(SuspendScope scope = SuspendScope::AllRanks) {
    EventAction a;
    a.kind = EventActionKind::Suspend;
    a.suspendScope = scope;
    return a;
  }
  /// @brief Builds a `LogMessage` action interpolating `templ`.
  [[nodiscard]] static EventAction logMessage(QString templ) {
    EventAction a;
    a.kind = EventActionKind::LogMessage;
    a.payload = std::move(templ);
    return a;
  }
  /// @brief Builds a `CaptureStack` action.
  [[nodiscard]] static EventAction captureStack() {
    EventAction a;
    a.kind = EventActionKind::CaptureStack;
    return a;
  }
  /// @brief Builds a `CreateCheckpoint` action annotated with optional `note`.
  [[nodiscard]] static EventAction createCheckpoint(QString note = {}) {
    EventAction a;
    a.kind = EventActionKind::CreateCheckpoint;
    a.payload = std::move(note);
    return a;
  }
  /// @brief Builds a `CaptureMemory` action reading `bytes` from `exprOrAddr`.
  [[nodiscard]] static EventAction captureMemory(QString exprOrAddr, uint64_t bytes = 256) {
    EventAction a;
    a.kind = EventActionKind::CaptureMemory;
    a.payload = std::move(exprOrAddr);
    a.captureByteCount = bytes;
    return a;
  }
  /// @brief Builds an inline `ExecuteLua` action running `script` with optional `args`.
  [[nodiscard]] static EventAction executeLua(QString script, QVector<LuaArgSpec> args = {}) {
    EventAction a;
    a.kind = EventActionKind::ExecuteLua;
    a.luaMode = LuaExecutionMode::InlineSnippet;
    a.payload = std::move(script);
    a.luaArgs = std::move(args);
    return a;
  }
  /// @brief Builds a script-file `ExecuteLua` action running `scriptPath` with optional `args`.
  [[nodiscard]] static EventAction executeLuaFile(QString scriptPath, QVector<LuaArgSpec> args = {}) {
    EventAction a;
    a.kind = EventActionKind::ExecuteLua;
    a.luaMode = LuaExecutionMode::ScriptFile;
    a.luaScriptPath = std::move(scriptPath);
    a.luaArgs = std::move(args);
    return a;
  }
  /// @brief Builds a `RunDebuggerCommands` action dispatching `cmds`.
  [[nodiscard]] static EventAction runDebuggerCommands(QStringList cmds) {
    EventAction a;
    a.kind = EventActionKind::RunDebuggerCommands;
    a.commands = std::move(cmds);
    return a;
  }
  /// @brief Builds an `EnableEventPoint` action targeting `targetId`.
  [[nodiscard]] static EventAction enableEventPoint(uint64_t targetId) {
    EventAction a;
    a.kind = EventActionKind::EnableEventPoint;
    a.targetEventPointId = targetId;
    return a;
  }
  /// @brief Builds a `DisableEventPoint` action targeting `targetId`.
  [[nodiscard]] static EventAction disableEventPoint(uint64_t targetId) {
    EventAction a;
    a.kind = EventActionKind::DisableEventPoint;
    a.targetEventPointId = targetId;
    return a;
  }
  /// @brief Builds a `NotifyUser` action displaying `message`.
  [[nodiscard]] static EventAction notifyUser(QString message) {
    EventAction a;
    a.kind = EventActionKind::NotifyUser;
    a.payload = std::move(message);
    return a;
  }
};

/// @brief Complete specification and runtime hit-counter state for one unified Event Point managed by `EventPointRegistry`.
struct EventPointSpec {
  /// @brief Monotonic unique identifier assigned by `EventPointRegistry`.
  uint64_t id = 0;
  /// @brief Short human-readable code (for example `"BP-1"`, `"WP-2"`, `"TM-1"`).
  QString displayCode;
  /// @brief Event point category.
  EventPointType type = EventPointType::SourceBreakpoint;
  /// @brief Optional logical group label for bulk filtering and preset organization.
  QString groupName;
  /// @brief Canonical target summary string (`file:line`, symbol, expression, etc.).
  QString target;

  /// @brief Source file path for `SourceBreakpoint`, `Tracepoint`, or `Timepoint` start.
  QString file;
  /// @brief 1-based source line for `SourceBreakpoint`, `Tracepoint`, or `Timepoint` start.
  int line = 0;
  /// @brief Function or symbol name for `SymbolicBreakpoint` or symbolic `Timepoint`.
  QString symbol;
  /// @brief Allow pending shared-library resolution when the target symbol is not yet loaded.
  bool pending = true;

  /// @brief Watched C/C++/Fortran lvalue expression or address for `Watchpoint`.
  QString watchExpression;
  /// @brief Hardware/software memory access trigger mode (`Write`, `Read`, `ReadWrite`).
  IBackendCoordinator::WatchpointAccessMode watchAccess =
      IBackendCoordinator::WatchpointAccessMode::Write;

  /// @brief Catchpoint sub-category when `type == EventPointType::Catchpoint`.
  CatchpointEventKind catchKind = CatchpointEventKind::CppThrow;
  /// @brief Optional regex or syscall/library name filter for `Catchpoint`.
  QString catchFilter;

  /// @brief MPI semantic event kind when `type == EventPointType::MpiEvent`.
  MpiEventKind mpiKind = MpiEventKind::CollectiveCall;
  /// @brief Optional MPI routine name filter (for example `"MPI_Allreduce"`).
  QString mpiSymbolFilter;

  /// @brief Optional start-probe rank scope override for paired `Timepoint` entries.
  TriggerScope startScope;
  /// @brief Optional end-probe rank scope override for paired `Timepoint` entries.
  TriggerScope endScope;
  /// @brief Formatted end-probe target label for `Timepoint`.
  QString endTarget;
  /// @brief End-probe source file path for `Timepoint`.
  QString endFile;
  /// @brief 1-based end-probe source line for `Timepoint`.
  int endLine = 0;
  /// @brief End-probe symbol name for `Timepoint`.
  QString endSymbol;
  /// @brief Whether to render an inline virtual-text latency lens at `endLine`.
  bool showInlineLens = true;

  /// @brief Whether this event point is currently armed.
  bool enabled = true;
  /// @brief Optional debugger boolean condition evaluated before incrementing hits.
  QString condition;
  /// @brief Primary rank/thread trigger scope.
  TriggerScope scope;
  /// @brief Hit-count gating rule (`Always`, `EveryNthHit`, `AfterNthHit`, `Once`).
  HitPolicy hitPolicy;
  /// @brief Default suspend scope when suspending execution.
  SuspendScope suspendScope = SuspendScope::AllRanks;
  /// @brief Optional upstream event point ID that must fire to auto-enable this entry.
  uint64_t dependsOnId = 0;
  /// @brief Ordered action pipeline executed when this event point triggers.
  QVector<EventAction> actions;
  /// @brief Cumulative matching hit count since creation or reset.
  uint64_t hitCount = 0;

  /// @brief Returns true if `actions` contains at least one entry of `kind`.
  [[nodiscard]] bool hasAction(EventActionKind kind) const noexcept {
    for (const auto& act : actions) {
      if (act.kind == kind) return true;
    }
    return false;
  }
  /// @brief Returns true if `actions` includes `EventActionKind::Suspend`.
  [[nodiscard]] bool hasSuspendAction() const noexcept {
    return hasAction(EventActionKind::Suspend);
  }
  /// @brief Returns `startScope` if specialized, otherwise falls back to `scope`.
  [[nodiscard]] TriggerScope effectiveStartScope() const;
  /// @brief Returns `endScope` if specialized, otherwise falls back to `scope`.
  [[nodiscard]] TriggerScope effectiveEndScope() const;
  /// @brief Returns true when a `Timepoint` pairs a start probe on one rank subset with an end probe on a different rank subset.
  [[nodiscard]] bool isCrossRankTimepoint() const;
  /// @brief Formats a compact rank-scope prefix string (such as `"R0: "`) for display.
  [[nodiscard]] static QString formatScopePrefix(const TriggerScope& s);
  /// @brief Returns the compact single-line target label shown in Execution Control.
  [[nodiscard]] QString effectiveTargetLabel() const;
  /// @brief Returns the full descriptive target tooltip for Execution Control tables.
  [[nodiscard]] QString effectiveTargetTooltip() const;
};

/// @brief Immutable audit and telemetry entry recorded whenever an event point fires.
struct HitHistoryRecord {
  /// @brief Monotonic chronological sequence number assigned by `HitHistoryStore`.
  uint64_t sequence = 0;
  /// @brief ID of the fired `EventPointSpec`.
  uint64_t eventPointId = 0;
  /// @brief Short display code snapshot (`BP-1`, `WP-2`, etc.).
  QString displayCode;
  /// @brief Event point category at trigger time.
  EventPointType type = EventPointType::SourceBreakpoint;
  /// @brief Target description snapshot.
  QString target;
  /// @brief Triggering zero-based MPI rank.
  int rank = 0;
  /// @brief Triggering 1-based OS/debugger thread ID.
  int threadId = 1;
  /// @brief 1-based hit count on the event point when this record fired.
  uint64_t hitNumber = 0;
  /// @brief Epoch timestamp in milliseconds.
  qint64 timestampMs = 0;
  /// @brief True if execution suspended on this hit; false if auto-continued.
  bool suspended = false;
  /// @brief Interpolated log message emitted by `LogMessage` actions.
  QString formattedLog;
  /// @brief Stack frames collected by `CaptureStack` actions.
  QStringList capturedFrames;
  /// @brief Raw target memory bytes collected by `CaptureMemory` actions.
  QByteArray capturedMemory;
  /// @brief Lines printed or returned by `ExecuteLua` actions on this hit.
  QStringList luaOutputLines;
  /// @brief Non-fatal warnings (such as unsupported actions skipped on the active backend).
  QStringList warnings;
};

/// @brief Converts `type` to its canonical serialized lowercase token.
/// @param type Event point category enum value.
/// @returns Lowercase string representation.
[[nodiscard]] QString eventPointTypeToString(EventPointType type);

/// @brief Parses a serialized `str` token into `EventPointType`.
/// @param str Serialized lowercase category string.
/// @param ok Optional output flag set to true if `str` matched a known category.
/// @returns Parsed `EventPointType` (defaults to `SourceBreakpoint` when invalid).
[[nodiscard]] EventPointType eventPointTypeFromString(const QString& str, bool* ok = nullptr);

}  // namespace gridlock::core::execution
