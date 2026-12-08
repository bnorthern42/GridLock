/**
 * @file EventPointTypes.hpp
 * @brief Unified ExecutionControl domain model for source/symbolic breakpoints, watchpoints,
 *        catchpoints, tracepoints/logpoints, MPI event points, trigger scopes, hit policies,
 *        ordered action pipelines, and hit history records.
 */

#pragma once

#include "../hpc/IBackendCoordinator.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

namespace gridlock::core::execution {

/** @brief Unified execution-control event point category. */
enum class EventPointType : uint8_t {
  SourceBreakpoint = 0,
  SymbolicBreakpoint = 1,
  Watchpoint = 2,
  Catchpoint = 3,
  Tracepoint = 4,
  MpiEvent = 5,
  Timepoint = 6,
};

/** @brief Runtime catchpoint sub-category (`throw`, `catch`, `syscall`, `fork`, `exec`, `dlopen`). */
enum class CatchpointEventKind : uint8_t {
  CppThrow = 0,
  CppRethrow = 1,
  CppCatch = 2,
  Syscall = 3,
  Fork = 4,
  Exec = 5,
  LoadLib = 6,
  UnloadLib = 7,
};

/** @brief MPI-level semantic event category. */
enum class MpiEventKind : uint8_t {
  CollectiveCall = 0,
  PointToPointCall = 1,
  CollectiveMismatch = 2,
  RequestLeak = 3,
  RankDivergence = 4,
  FinalizeReached = 5,
};

/** @brief Rank/thread scope selector determining where an event point triggers. */
enum class TriggerScopeKind : uint8_t {
  AllRanks = 0,
  RankRange = 1,
  RankList = 2,
  CurrentThread = 3,
};

/** @brief Rank/thread scope specification (`AllRanks`, `0-7`, `{0,2,5}`, or `(rank, threadId)`). */
struct TriggerScope {
  TriggerScopeKind kind = TriggerScopeKind::AllRanks;
  int rangeStart = 0;
  int rangeEnd = 0;
  QVector<int> ranks;
  int targetRank = 0;
  int targetThreadId = 1;

  [[nodiscard]] static TriggerScope allRanks() { return {}; }
  [[nodiscard]] static TriggerScope rankRange(int first, int last) {
    TriggerScope s;
    s.kind = TriggerScopeKind::RankRange;
    s.rangeStart = (first <= last) ? first : last;
    s.rangeEnd = (first <= last) ? last : first;
    return s;
  }
  [[nodiscard]] static TriggerScope rankList(QVector<int> list) {
    TriggerScope s;
    s.kind = TriggerScopeKind::RankList;
    s.ranks = std::move(list);
    return s;
  }
  [[nodiscard]] static TriggerScope currentThread(int rank, int threadId) {
    TriggerScope s;
    s.kind = TriggerScopeKind::CurrentThread;
    s.targetRank = rank;
    s.targetThreadId = threadId;
    return s;
  }
  [[nodiscard]] static TriggerScope fromLegacyRankFilter(int rankFilter) {
    return (rankFilter < 0) ? allRanks() : rankList({rankFilter});
  }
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
  [[nodiscard]] QString toDisplayString() const;
  [[nodiscard]] static TriggerScope parseSpec(const QString& spec);
};

/** @brief Hit-count gating rule evaluated after scope and condition checks pass. */
enum class HitPolicyKind : uint8_t {
  Always = 0,       ///< Fire on every matching hit.
  EveryNthHit = 1,  ///< Fire when `hitCount % N == 0` (`N >= 1`).
  AfterNthHit = 2,  ///< Skip first `N` hits; fire when `hitCount > N`.
  Once = 3,         ///< Fire on hit `1`, then auto-disable the event point.
};

struct HitPolicy {
  HitPolicyKind kind = HitPolicyKind::Always;
  uint32_t threshold = 1;

  [[nodiscard]] static HitPolicy always() noexcept { return {HitPolicyKind::Always, 1}; }
  [[nodiscard]] static HitPolicy everyNth(uint32_t n) noexcept {
    return {HitPolicyKind::EveryNthHit, n == 0 ? 1u : n};
  }
  [[nodiscard]] static HitPolicy afterNth(uint32_t n) noexcept {
    return {HitPolicyKind::AfterNthHit, n};
  }
  [[nodiscard]] static HitPolicy once() noexcept { return {HitPolicyKind::Once, 1}; }
};

/** @brief Ranks/threads halted when a `Suspend` action executes. */
enum class SuspendScope : uint8_t {
  AllRanks = 0,
  TriggeringRank = 1,
  CommunicatorRanks = 2,
  CurrentThread = 3,
};

/** @brief Composable action primitive inside an `EventPointSpec::actions` pipeline. */
enum class EventActionKind : uint8_t {
  Suspend = 0,
  LogMessage = 1,
  CaptureStack = 2,
  CreateCheckpoint = 3,
  CaptureMemory = 4,
  ExecuteLua = 5,
  RunDebuggerCommands = 6,
  EnableEventPoint = 7,
  DisableEventPoint = 8,
  NotifyUser = 9,
};

/** @brief Execution mode for `EventActionKind::ExecuteLua`. */
enum class LuaExecutionMode : uint8_t {
  ScriptFile = 0,
  InlineSnippet = 1,
};

struct EventAction {
  EventActionKind kind = EventActionKind::Suspend;
  QString payload;
  QStringList commands;
  uint64_t targetEventPointId = 0;
  uint64_t captureByteCount = 256;
  SuspendScope suspendScope = SuspendScope::AllRanks;
  LuaExecutionMode luaMode = LuaExecutionMode::ScriptFile;
  QString luaScriptPath;

  [[nodiscard]] static EventAction suspend(SuspendScope scope = SuspendScope::AllRanks) {
    EventAction a;
    a.kind = EventActionKind::Suspend;
    a.suspendScope = scope;
    return a;
  }
  [[nodiscard]] static EventAction logMessage(QString templ) {
    EventAction a;
    a.kind = EventActionKind::LogMessage;
    a.payload = std::move(templ);
    return a;
  }
  [[nodiscard]] static EventAction captureStack() {
    EventAction a;
    a.kind = EventActionKind::CaptureStack;
    return a;
  }
  [[nodiscard]] static EventAction createCheckpoint(QString note = {}) {
    EventAction a;
    a.kind = EventActionKind::CreateCheckpoint;
    a.payload = std::move(note);
    return a;
  }
  [[nodiscard]] static EventAction captureMemory(QString exprOrAddr, uint64_t bytes = 256) {
    EventAction a;
    a.kind = EventActionKind::CaptureMemory;
    a.payload = std::move(exprOrAddr);
    a.captureByteCount = bytes;
    return a;
  }
  [[nodiscard]] static EventAction executeLua(QString script) {
    EventAction a;
    a.kind = EventActionKind::ExecuteLua;
    a.luaMode = LuaExecutionMode::InlineSnippet;
    a.payload = std::move(script);
    return a;
  }
  [[nodiscard]] static EventAction executeLuaFile(QString scriptPath) {
    EventAction a;
    a.kind = EventActionKind::ExecuteLua;
    a.luaMode = LuaExecutionMode::ScriptFile;
    a.luaScriptPath = std::move(scriptPath);
    return a;
  }
  [[nodiscard]] static EventAction runDebuggerCommands(QStringList cmds) {
    EventAction a;
    a.kind = EventActionKind::RunDebuggerCommands;
    a.commands = std::move(cmds);
    return a;
  }
  [[nodiscard]] static EventAction enableEventPoint(uint64_t targetId) {
    EventAction a;
    a.kind = EventActionKind::EnableEventPoint;
    a.targetEventPointId = targetId;
    return a;
  }
  [[nodiscard]] static EventAction disableEventPoint(uint64_t targetId) {
    EventAction a;
    a.kind = EventActionKind::DisableEventPoint;
    a.targetEventPointId = targetId;
    return a;
  }
  [[nodiscard]] static EventAction notifyUser(QString message) {
    EventAction a;
    a.kind = EventActionKind::NotifyUser;
    a.payload = std::move(message);
    return a;
  }
};

/** @brief Complete specification and runtime counter state of one unified Event Point. */
struct EventPointSpec {
  uint64_t id = 0;
  QString displayCode;
  EventPointType type = EventPointType::SourceBreakpoint;
  QString groupName;
  QString target;

  // Source / Symbolic / Tracepoint fields
  QString file;
  int line = 0;
  QString symbol;
  bool pending = true;

  // Watchpoint fields
  QString watchExpression;
  IBackendCoordinator::WatchpointAccessMode watchAccess =
      IBackendCoordinator::WatchpointAccessMode::Write;

  // Catchpoint fields
  CatchpointEventKind catchKind = CatchpointEventKind::CppThrow;
  QString catchFilter;

  // MPI event fields
  MpiEventKind mpiKind = MpiEventKind::CollectiveCall;
  QString mpiSymbolFilter;

  // Timepoint fields (paired Start -> End per-rank or cross-rank/cross-file timing)
  TriggerScope startScope;
  TriggerScope endScope;
  QString endTarget;
  QString endFile;
  int endLine = 0;
  QString endSymbol;
  bool showInlineLens = true;

  // Triggering, chaining & action pipeline
  bool enabled = true;
  QString condition;
  TriggerScope scope;
  HitPolicy hitPolicy;
  SuspendScope suspendScope = SuspendScope::AllRanks;
  uint64_t dependsOnId = 0;
  QVector<EventAction> actions;
  uint64_t hitCount = 0;

  [[nodiscard]] bool hasAction(EventActionKind kind) const noexcept {
    for (const auto& act : actions) {
      if (act.kind == kind) return true;
    }
    return false;
  }
  [[nodiscard]] bool hasSuspendAction() const noexcept {
    return hasAction(EventActionKind::Suspend);
  }
  [[nodiscard]] TriggerScope effectiveStartScope() const;
  [[nodiscard]] TriggerScope effectiveEndScope() const;
  [[nodiscard]] bool isCrossRankTimepoint() const;
  [[nodiscard]] static QString formatScopePrefix(const TriggerScope& s);
  [[nodiscard]] QString effectiveTargetLabel() const;
  [[nodiscard]] QString effectiveTargetTooltip() const;
};

/** @brief Immutable audit/telemetry entry recorded whenever an event point fires. */
struct HitHistoryRecord {
  uint64_t sequence = 0;
  uint64_t eventPointId = 0;
  QString displayCode;
  EventPointType type = EventPointType::SourceBreakpoint;
  QString target;
  int rank = 0;
  int threadId = 1;
  uint64_t hitNumber = 0;
  qint64 timestampMs = 0;
  bool suspended = false;
  QString formattedLog;
  QStringList capturedFrames;
  QByteArray capturedMemory;
  QStringList warnings;
};

[[nodiscard]] QString eventPointTypeToString(EventPointType type);
[[nodiscard]] EventPointType eventPointTypeFromString(const QString& str, bool* ok = nullptr);

}  // namespace gridlock::core::execution
