// Unified Execution Control domain model covering source and symbolic
// breakpoints, watchpoints, catchpoints, tracepoints/logpoints, MPI event
// points, paired Timepoints, trigger scopes, hit policies, ordered action
// pipelines, and immutable hit history records.

#pragma once

#include "../hpc/IBackendCoordinator.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

namespace gridlock::core::execution {

// Unified execution-control event point category.
enum class EventPointType : uint8_t {
  // File and 1-based line breakpoint (`BP-*`).
  SourceBreakpoint = 0,
  // Function or mangled symbol breakpoint supporting pending shared-library
  // resolution (`SB-*`).
  SymbolicBreakpoint = 1,
  // Hardware or software data watchpoint (`WP-*`).
  Watchpoint = 2,
  // Exception, syscall, or shared-library load/unload catchpoint (`CP-*`).
  Catchpoint = 3,
  // Non-stopping log/trace probe (`TP-*`).
  Tracepoint = 4,
  // Semantic MPI runtime event (`ME-*`).
  MpiEvent = 5,
  // Paired `Start -> End` monotonic latency probe (`TM-*`).
  Timepoint = 6,
};

// Runtime catchpoint sub-category (`throw`, `rethrow`, `catch`, `syscall`,
// `fork`, `exec`, `load`, `unload`).
enum class CatchpointEventKind : uint8_t {
  // C++ exception throw (`catch throw`).
  CppThrow = 0,
  // C++ exception rethrow (`catch rethrow`).
  CppRethrow = 1,
  // C++ exception handler entry (`catch catch`).
  CppCatch = 2,
  // Linux syscall entry/exit (`catch syscall`).
  Syscall = 3,
  // Process `fork` catchpoint (`catch fork`).
  Fork = 4,
  // Process `exec` catchpoint (`catch exec`).
  Exec = 5,
  // Shared library `dlopen`/load (`catch load`).
  LoadLib = 6,
  // Shared library `dlclose`/unload (`catch unload`).
  UnloadLib = 7,
};

// MPI-level semantic event category monitored via PMPI/GDB hooks.
enum class MpiEventKind : uint8_t {
  // Entry into a collective primitive (`MPI_Barrier`, `MPI_Allreduce`, etc.).
  CollectiveCall = 0,
  // Entry into a point-to-point primitive (`MPI_Send`, `MPI_Recv`, etc.).
  PointToPointCall = 1,
  // Divergent collective operation or root mismatch across ranks.
  CollectiveMismatch = 2,
  // Unfreed non-blocking `MPI_Request` leak detection.
  RequestLeak = 3,
  // Control-flow divergence across ranks on a communicator.
  RankDivergence = 4,
  // Rank entered `MPI_Finalize()`.
  FinalizeReached = 5,
};

// Rank or thread scope selector determining which execution contexts may
// trigger an event point.
enum class TriggerScopeKind : uint8_t {
  // Trigger on every MPI rank.
  AllRanks = 0,
  // Trigger on inclusive rank interval `[rangeStart, rangeEnd]`.
  RankRange = 1,
  // Trigger on explicit rank set `ranks`.
  RankList = 2,
  // Trigger strictly on `(targetRank, targetThreadId)`.
  CurrentThread = 3,
};

// Rank and thread scope specification (`AllRanks`, `0-7`, `{0,2,5}`, or
// `(rank, threadId)`).
struct TriggerScope {
  // Active scope matching mode.
  TriggerScopeKind kind = TriggerScopeKind::AllRanks;
  // Inclusive lower rank bound when `kind == TriggerScopeKind::RankRange`.
  int rangeStart = 0;
  // Inclusive upper rank bound when `kind == TriggerScopeKind::RankRange`.
  int rangeEnd = 0;
  // Explicit rank set when `kind == TriggerScopeKind::RankList`.
  QVector<int> ranks;
  // Target MPI rank when `kind == TriggerScopeKind::CurrentThread`.
  int targetRank = 0;
  // Target 1-based OS/GDB thread ID when `kind == TriggerScopeKind::CurrentThread`.
  int targetThreadId = 1;

  // Constructs a scope matching all ranks.
  [[nodiscard]] static TriggerScope allRanks() { return {}; }
  // Constructs a normalized inclusive rank-range scope `[min(first,last), max(first,last)]`.
  [[nodiscard]] static TriggerScope rankRange(int first, int last) {
    TriggerScope s;
    s.kind = TriggerScopeKind::RankRange;
    s.rangeStart = (first <= last) ? first : last;
    s.rangeEnd = (first <= last) ? last : first;
    return s;
  }
  // Constructs an explicit rank-list scope from `list`.
  [[nodiscard]] static TriggerScope rankList(QVector<int> list) {
    TriggerScope s;
    s.kind = TriggerScopeKind::RankList;
    s.ranks = std::move(list);
    return s;
  }
  // Constructs a single-thread scope targeting `(rank, threadId)`.
  [[nodiscard]] static TriggerScope currentThread(int rank, int threadId) {
    TriggerScope s;
    s.kind = TriggerScopeKind::CurrentThread;
    s.targetRank = rank;
    s.targetThreadId = threadId;
    return s;
  }
  // Converts a legacy integer rank filter (`< 0` for all ranks) to a
  // `TriggerScope`.
  [[nodiscard]] static TriggerScope fromLegacyRankFilter(int rankFilter) {
    return (rankFilter < 0) ? allRanks() : rankList({rankFilter});
  }
  // Returns true when `rank` falls within this scope (ignoring thread ID).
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
  // Formats the scope into compact notation (`"All Ranks"`, `"0-7"`, `"0,2,5"`,
  // or `"R0:T2"`).
  [[nodiscard]] QString toDisplayString() const;
  // Parses a user-entered rank scope string into a `TriggerScope`.
  [[nodiscard]] static TriggerScope parseSpec(const QString& spec);
};

// Hit-count gating rule evaluated after scope and condition checks pass.
enum class HitPolicyKind : uint8_t {
  // Fire on every matching hit.
  Always = 0,
  // Fire when `hitCount % threshold == 0` (`threshold >= 1`).
  EveryNthHit = 1,
  // Skip the first `threshold` hits and fire when `hitCount > threshold`.
  AfterNthHit = 2,
  // Fire on the first hit and automatically disable the event point.
  Once = 3,
};

// Hit-count gating configuration paired with a `HitPolicyKind`.
struct HitPolicy {
  // Active hit-count gating strategy.
  HitPolicyKind kind = HitPolicyKind::Always;
  // Modulo or skip threshold `N` (clamped to `>= 1` for `EveryNthHit`).
  uint32_t threshold = 1;

  // Constructs a policy firing on every hit.
  [[nodiscard]] static HitPolicy always() noexcept { return {HitPolicyKind::Always, 1}; }
  // Constructs a modulo policy firing every `n`-th hit (`n == 0` clamps to `1`).
  [[nodiscard]] static HitPolicy everyNth(uint32_t n) noexcept {
    return {HitPolicyKind::EveryNthHit, n == 0 ? 1u : n};
  }
  // Constructs a policy that skips the first `n` matching hits.
  [[nodiscard]] static HitPolicy afterNth(uint32_t n) noexcept {
    return {HitPolicyKind::AfterNthHit, n};
  }
  // Constructs a one-shot policy that auto-disables after the first hit.
  [[nodiscard]] static HitPolicy once() noexcept { return {HitPolicyKind::Once, 1}; }
};

// Execution scope halted when a `Suspend` action executes.
enum class SuspendScope : uint8_t {
  // Halt every active MPI rank.
  AllRanks = 0,
  // Halt only the rank that triggered the event point.
  TriggeringRank = 1,
  // Halt peer ranks sharing the triggering rank's MPI communicator.
  CommunicatorRanks = 2,
  // Halt only the triggering OS thread (non-stop mode).
  CurrentThread = 3,
};

// Composable action primitive executed inside an `EventPointSpec::actions`
// pipeline.
enum class EventActionKind : uint8_t {
  // Suspend target ranks/threads according to `EventAction::suspendScope`.
  Suspend = 0,
  // Interpolate `{expr}` placeholders and log a formatted trace message.
  LogMessage = 1,
  // Capture the active stack trace into `HitHistoryRecord::capturedFrames`.
  CaptureStack = 2,
  // Create a Linux `fork` Copy-on-Write checkpoint via `CheckpointManager`.
  CreateCheckpoint = 3,
  // Read `captureByteCount` bytes from `payload` expression or hex address.
  CaptureMemory = 4,
  // Run an inline Lua snippet or `.lua` script file through the LuaJIT host.
  ExecuteLua = 5,
  // Dispatch raw GDB/MI or LLDB commands on the triggering rank.
  RunDebuggerCommands = 6,
  // Enable downstream `targetEventPointId`.
  EnableEventPoint = 7,
  // Disable `targetEventPointId`.
  DisableEventPoint = 8,
  // Surface a transient user notification banner or toast.
  NotifyUser = 9,
};

// Execution source mode for `EventActionKind::ExecuteLua`.
enum class LuaExecutionMode : uint8_t {
  // Execute a `.lua` file from `EventAction::luaScriptPath`.
  ScriptFile = 0,
  // Execute inline Lua source from `EventAction::payload`.
  InlineSnippet = 1,
};

// Single configurable action step inside an event point's ordered action
// pipeline.
struct EventAction {
  // Action primitive kind.
  EventActionKind kind = EventActionKind::Suspend;
  // Primary template, expression, note, message, or inline Lua code.
  QString payload;
  // Raw debugger command list for `RunDebuggerCommands`.
  QStringList commands;
  // Target event point ID for `EnableEventPoint` / `DisableEventPoint`.
  uint64_t targetEventPointId = 0;
  // Byte count to read for `CaptureMemory`.
  uint64_t captureByteCount = 256;
  // Halt granularity for `Suspend`.
  SuspendScope suspendScope = SuspendScope::AllRanks;
  // Script-file vs. inline-snippet mode for `ExecuteLua`.
  LuaExecutionMode luaMode = LuaExecutionMode::ScriptFile;
  // Filesystem path to a `.lua` script when `luaMode == LuaExecutionMode::ScriptFile`.
  QString luaScriptPath;

  // Builds a `Suspend` action halting `scope`.
  [[nodiscard]] static EventAction suspend(SuspendScope scope = SuspendScope::AllRanks) {
    EventAction a;
    a.kind = EventActionKind::Suspend;
    a.suspendScope = scope;
    return a;
  }
  // Builds a `LogMessage` action interpolating `templ`.
  [[nodiscard]] static EventAction logMessage(QString templ) {
    EventAction a;
    a.kind = EventActionKind::LogMessage;
    a.payload = std::move(templ);
    return a;
  }
  // Builds a `CaptureStack` action.
  [[nodiscard]] static EventAction captureStack() {
    EventAction a;
    a.kind = EventActionKind::CaptureStack;
    return a;
  }
  // Builds a `CreateCheckpoint` action annotated with optional `note`.
  [[nodiscard]] static EventAction createCheckpoint(QString note = {}) {
    EventAction a;
    a.kind = EventActionKind::CreateCheckpoint;
    a.payload = std::move(note);
    return a;
  }
  // Builds a `CaptureMemory` action reading `bytes` from `exprOrAddr`.
  [[nodiscard]] static EventAction captureMemory(QString exprOrAddr, uint64_t bytes = 256) {
    EventAction a;
    a.kind = EventActionKind::CaptureMemory;
    a.payload = std::move(exprOrAddr);
    a.captureByteCount = bytes;
    return a;
  }
  // Builds an inline `ExecuteLua` action running `script`.
  [[nodiscard]] static EventAction executeLua(QString script) {
    EventAction a;
    a.kind = EventActionKind::ExecuteLua;
    a.luaMode = LuaExecutionMode::InlineSnippet;
    a.payload = std::move(script);
    return a;
  }
  // Builds a script-file `ExecuteLua` action running `scriptPath`.
  [[nodiscard]] static EventAction executeLuaFile(QString scriptPath) {
    EventAction a;
    a.kind = EventActionKind::ExecuteLua;
    a.luaMode = LuaExecutionMode::ScriptFile;
    a.luaScriptPath = std::move(scriptPath);
    return a;
  }
  // Builds a `RunDebuggerCommands` action dispatching `cmds`.
  [[nodiscard]] static EventAction runDebuggerCommands(QStringList cmds) {
    EventAction a;
    a.kind = EventActionKind::RunDebuggerCommands;
    a.commands = std::move(cmds);
    return a;
  }
  // Builds an `EnableEventPoint` action targeting `targetId`.
  [[nodiscard]] static EventAction enableEventPoint(uint64_t targetId) {
    EventAction a;
    a.kind = EventActionKind::EnableEventPoint;
    a.targetEventPointId = targetId;
    return a;
  }
  // Builds a `DisableEventPoint` action targeting `targetId`.
  [[nodiscard]] static EventAction disableEventPoint(uint64_t targetId) {
    EventAction a;
    a.kind = EventActionKind::DisableEventPoint;
    a.targetEventPointId = targetId;
    return a;
  }
  // Builds a `NotifyUser` action displaying `message`.
  [[nodiscard]] static EventAction notifyUser(QString message) {
    EventAction a;
    a.kind = EventActionKind::NotifyUser;
    a.payload = std::move(message);
    return a;
  }
};

// Complete specification and runtime hit-counter state for one unified Event
// Point managed by `EventPointRegistry`.
struct EventPointSpec {
  // Monotonic unique identifier assigned by `EventPointRegistry`.
  uint64_t id = 0;
  // Short human-readable code (for example `"BP-1"`, `"WP-2"`, `"TM-1"`).
  QString displayCode;
  // Event point category.
  EventPointType type = EventPointType::SourceBreakpoint;
  // Optional logical group label for bulk filtering and preset organization.
  QString groupName;
  // Canonical target summary string (`file:line`, symbol, expression, etc.).
  QString target;

  // Source file path for `SourceBreakpoint`, `Tracepoint`, or `Timepoint` start.
  QString file;
  // 1-based source line for `SourceBreakpoint`, `Tracepoint`, or `Timepoint`
  // start.
  int line = 0;
  // Function or symbol name for `SymbolicBreakpoint` or symbolic `Timepoint`.
  QString symbol;
  // Allow pending shared-library resolution when the target symbol is not yet
  // loaded.
  bool pending = true;

  // Watched C/C++/Fortran lvalue expression or address for `Watchpoint`.
  QString watchExpression;
  // Hardware/software memory access trigger mode (`Write`, `Read`, `ReadWrite`).
  IBackendCoordinator::WatchpointAccessMode watchAccess =
      IBackendCoordinator::WatchpointAccessMode::Write;

  // Catchpoint sub-category when `type == EventPointType::Catchpoint`.
  CatchpointEventKind catchKind = CatchpointEventKind::CppThrow;
  // Optional regex or syscall/library name filter for `Catchpoint`.
  QString catchFilter;

  // MPI semantic event kind when `type == EventPointType::MpiEvent`.
  MpiEventKind mpiKind = MpiEventKind::CollectiveCall;
  // Optional MPI routine name filter (for example `"MPI_Allreduce"`).
  QString mpiSymbolFilter;

  // Optional start-probe rank scope override for paired `Timepoint` entries.
  TriggerScope startScope;
  // Optional end-probe rank scope override for paired `Timepoint` entries.
  TriggerScope endScope;
  // Formatted end-probe target label for `Timepoint`.
  QString endTarget;
  // End-probe source file path for `Timepoint`.
  QString endFile;
  // 1-based end-probe source line for `Timepoint`.
  int endLine = 0;
  // End-probe symbol name for `Timepoint`.
  QString endSymbol;
  // Whether to render an inline virtual-text latency lens at `endLine`.
  bool showInlineLens = true;

  // Whether this event point is currently armed.
  bool enabled = true;
  // Optional debugger boolean condition evaluated before incrementing hits.
  QString condition;
  // Primary rank/thread trigger scope.
  TriggerScope scope;
  // Hit-count gating rule (`Always`, `EveryNthHit`, `AfterNthHit`, `Once`).
  HitPolicy hitPolicy;
  // Default suspend scope when suspending execution.
  SuspendScope suspendScope = SuspendScope::AllRanks;
  // Optional upstream event point ID that must fire to auto-enable this entry.
  uint64_t dependsOnId = 0;
  // Ordered action pipeline executed when this event point triggers.
  QVector<EventAction> actions;
  // Cumulative matching hit count since creation or reset.
  uint64_t hitCount = 0;

  // Returns true if `actions` contains at least one entry of `kind`.
  [[nodiscard]] bool hasAction(EventActionKind kind) const noexcept {
    for (const auto& act : actions) {
      if (act.kind == kind) return true;
    }
    return false;
  }
  // Returns true if `actions` includes `EventActionKind::Suspend`.
  [[nodiscard]] bool hasSuspendAction() const noexcept {
    return hasAction(EventActionKind::Suspend);
  }
  // Returns `startScope` if specialized, otherwise falls back to `scope`.
  [[nodiscard]] TriggerScope effectiveStartScope() const;
  // Returns `endScope` if specialized, otherwise falls back to `scope`.
  [[nodiscard]] TriggerScope effectiveEndScope() const;
  // Returns true when a `Timepoint` pairs a start probe on one rank subset with
  // an end probe on a different rank subset.
  [[nodiscard]] bool isCrossRankTimepoint() const;
  // Formats a compact rank-scope prefix string (such as `"R0: "`) for display.
  [[nodiscard]] static QString formatScopePrefix(const TriggerScope& s);
  // Returns the compact single-line target label shown in Execution Control.
  [[nodiscard]] QString effectiveTargetLabel() const;
  // Returns the full descriptive target tooltip for Execution Control tables.
  [[nodiscard]] QString effectiveTargetTooltip() const;
};

// Immutable audit and telemetry entry recorded whenever an event point fires.
struct HitHistoryRecord {
  // Monotonic chronological sequence number assigned by `HitHistoryStore`.
  uint64_t sequence = 0;
  // ID of the fired `EventPointSpec`.
  uint64_t eventPointId = 0;
  // Short display code snapshot (`BP-1`, `WP-2`, etc.).
  QString displayCode;
  // Event point category at trigger time.
  EventPointType type = EventPointType::SourceBreakpoint;
  // Target description snapshot.
  QString target;
  // Triggering zero-based MPI rank.
  int rank = 0;
  // Triggering 1-based OS/debugger thread ID.
  int threadId = 1;
  // 1-based hit count on the event point when this record fired.
  uint64_t hitNumber = 0;
  // Epoch timestamp in milliseconds.
  qint64 timestampMs = 0;
  // True if execution suspended on this hit; false if auto-continued.
  bool suspended = false;
  // Interpolated log message emitted by `LogMessage` actions.
  QString formattedLog;
  // Stack frames collected by `CaptureStack` actions.
  QStringList capturedFrames;
  // Raw target memory bytes collected by `CaptureMemory` actions.
  QByteArray capturedMemory;
  // Non-fatal warnings (such as unsupported actions skipped on the active
  // backend).
  QStringList warnings;
};

// Converts `type` to its canonical serialized lowercase token.
[[nodiscard]] QString eventPointTypeToString(EventPointType type);

// Parses a serialized `str` token into `EventPointType`, setting `*ok` when
// non-null.
[[nodiscard]] EventPointType eventPointTypeFromString(const QString& str, bool* ok = nullptr);

}  // namespace gridlock::core::execution
