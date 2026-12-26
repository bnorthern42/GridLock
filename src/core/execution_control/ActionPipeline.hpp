/// @file ActionPipeline.hpp
/// @brief Ordered multi-action event-point hit executor and bounded chronological `HitHistoryStore`.

#pragma once

#include "BackendCapabilities.hpp"
#include "CheckpointManager.hpp"
#include "EventPointRegistry.hpp"
#include "TriggerEvaluator.hpp"

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>

class IBackendCoordinator;

namespace gridlock::core::execution {

/// @brief Bounded chronological log of fired event-point hits across MPI ranks.
/// @par Complexity & Memory
/// Evicts the oldest record once `m_records.size()` exceeds `m_maxEntries` (`4096` default) so
/// high-frequency tracepoints remain bounded in memory.
class HitHistoryStore {
 public:
  /// @brief Constructs a store retaining up to `maxEntries` chronological hit records.
  /// @param maxEntries Maximum retained hit records before FIFO eviction.
  explicit HitHistoryStore(size_t maxEntries = 4096) noexcept : m_maxEntries(maxEntries) {}

  /// @brief Returns the process-wide shared `HitHistoryStore` singleton.
  [[nodiscard]] static HitHistoryStore& instance();

  /// @brief Assigns a monotonic sequence number, appends `record` (evicting the oldest entry if full), and returns the assigned sequence number.
  /// @param record Hit history entry to append.
  /// @returns Monotonic sequence number assigned to `record`.
  uint64_t append(HitHistoryRecord record);

  /// @brief Discards all stored hit records.
  void clear() { m_records.clear(); }

  /// @brief Returns all retained hit records in chronological order.
  [[nodiscard]] const QVector<HitHistoryRecord>& records() const noexcept { return m_records; }
  /// @brief Returns all retained records matching `eventPointId`.
  [[nodiscard]] QVector<HitHistoryRecord> recordsForEventPoint(uint64_t eventPointId) const;
  /// @brief Returns all retained records triggered on `rank`.
  [[nodiscard]] QVector<HitHistoryRecord> recordsForRank(int rank) const;

 private:
  size_t m_maxEntries = 4096;
  uint64_t m_nextSequence = 1;
  QVector<HitHistoryRecord> m_records;
};

/// @brief Pluggable host execution callbacks invoked by `ActionPipeline` for side-effect actions so pipeline logic stays testable headlessly without a live debugger or Lua VM.
struct ActionExecutionHooks {
  /// @brief Evaluates a debugger expression inside `{expr}` log templates on `rank`.
  std::function<QString(int rank, const QString& expr)> evaluateExpression;
  /// @brief Emits a formatted tracepoint log line for `(rank, target)`.
  std::function<void(int rank, const QString& target, const QString& expandedLog)> logMessage;
  /// @brief Captures the stack backtrace for `(rank, threadId)`.
  std::function<QStringList(int rank, int threadId)> captureStack;
  /// @brief Requests a CoW checkpoint on `rank` annotated with `note`.
  std::function<bool(int rank, const QString& note)> createCheckpoint;
  /// @brief Reads `byteCount` target memory bytes at `exprOrAddr` on `rank`.
  std::function<QByteArray(int rank, const QString& exprOrAddr, uint64_t byteCount)> captureMemory;
  /// @brief Executes an inline Lua snippet for `rank`.
  std::function<bool(int rank, const QString& luaCode)> executeLua;
  /// @brief Executes a Lua script file for `rank`.
  std::function<bool(int rank, const QString& luaScriptPath)> executeLuaFile;
  /// @brief Dispatches raw GDB/LLDB command lines on `rank`.
  std::function<void(int rank, const QStringList& commands)> runDebuggerCommands;
  /// @brief Displays a user-facing notification message.
  std::function<void(const QString& message)> notifyUser;
};

/// @brief Outcome returned after evaluating and executing an event-point hit through `ActionPipeline::processHit()`.
struct ActionPipelineResult {
  /// @brief True when scope, condition, and hit-policy gates passed and the pipeline fired.
  bool fired = false;
  /// @brief True when an executed `Suspend` action requires halting target execution instead of auto-continuing.
  bool shouldSuspend = false;
  /// @brief Effective halt granularity when `shouldSuspend` is true.
  SuspendScope suspendScope = SuspendScope::AllRanks;
  /// @brief 1-based hit count recorded on the event point.
  uint64_t hitNumber = 0;
  /// @brief Ordered list of action kinds executed during this hit.
  QVector<EventActionKind> executedActions;
  /// @brief Action kinds skipped because `BackendCapabilities` reported them unsupported in the active `SessionRuntimeContext`.
  QVector<EventActionKind> skippedUnsupportedActions;
  /// @brief Event point IDs enabled by `EnableEventPoint` actions or `dependsOnId` chaining.
  QVector<uint64_t> enabledEventPointIds;
  /// @brief Event point IDs disabled by `DisableEventPoint` actions or `HitPolicy::Once`.
  QVector<uint64_t> disabledEventPointIds;
  /// @brief Immutable audit record appended to `HitHistoryStore`.
  HitHistoryRecord historyRecord;
};

/// @brief Coordinates `TriggerEvaluator`, `BackendCapabilities`, `EventPointRegistry` dependency chaining, ordered side-effect actions, and `HitHistoryStore` recording.
/// @par Execution Policy
/// Evaluates scope, condition, and `HitPolicy` before running any action; unsupported actions for
/// the active backend (such as CoW checkpoints under LLDB-DAP or remote targets) are recorded in
/// `skippedUnsupportedActions` with diagnostic warnings rather than aborting subsequent actions.
class ActionPipeline : public QObject {
  Q_OBJECT

 public:
  /// @brief Constructs a pipeline bound to `registry`.
  /// @param registry Event point registry used for lookups and dependency activation.
  /// @param parent Optional Qt parent object.
  explicit ActionPipeline(EventPointRegistry* registry,
                          QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~ActionPipeline() override = default;

  /// @brief Binds the active debugger coordinator used when hooks are not overridden.
  void setCoordinator(IBackendCoordinator* coordinator) noexcept { m_coordinator = coordinator; }
  /// @brief Binds the `CheckpointManager` invoked by `CreateCheckpoint` actions.
  void setCheckpointManager(CheckpointManager* mgr) noexcept { m_checkpointManager = mgr; }
  /// @brief Returns the currently bound `CheckpointManager`, or null.
  [[nodiscard]] CheckpointManager* checkpointManager() const noexcept { return m_checkpointManager.data(); }
  /// @brief When true, allows potentially side-effecting expressions in `ExecuteLua` argument bindings.
  bool allowLuaArgSideEffects = false;
  /// @brief Per-expression evaluation timeout in milliseconds for `ExecuteLua` argument bindings.
  int luaArgEvalTimeoutMs = 500;
  /// @brief Installs custom side-effect execution callbacks.
  void setHooks(ActionExecutionHooks hooks) { m_hooks = std::move(hooks); }

  /// @brief Returns the mutable chronological hit history store.
  [[nodiscard]] HitHistoryStore& history() noexcept { return m_history; }
  /// @brief Returns the hit history store (const overload).
  [[nodiscard]] const HitHistoryStore& history() const noexcept { return m_history; }

  /// @brief Interpolates `{expr}` placeholders inside `logTemplate` for `rank` using `ActionExecutionHooks::evaluateExpression`.
  /// @param rank Target MPI rank for expression evaluation.
  /// @param logTemplate Log message template containing optional `{expr}` placeholders.
  /// @returns Expanded log string.
  [[nodiscard]] QString expandLogTemplate(int rank, const QString& logTemplate) const;

  /// @brief Evaluates `eventPointId` against `triggerCtx`, runs supported actions in order, activates dependents, and records hit history.
  /// @param eventPointId Target `EventPointSpec::id` to evaluate.
  /// @param triggerCtx Runtime hit rank, thread ID, and condition evaluator.
  /// @param runtimeCtx Active backend capabilities context.
  /// @returns Aggregate execution outcome and audit record.
  ActionPipelineResult processHit(uint64_t eventPointId,
                                  const TriggerContext& triggerCtx,
                                  const SessionRuntimeContext& runtimeCtx = {});

 signals:
  /// @brief Emitted after `processHit()` completes for a fired event point.
  /// @param result Completed pipeline result.
  void hitProcessed(const gridlock::core::execution::ActionPipelineResult& result);

 private:
  QPointer<EventPointRegistry> m_registry;
  QPointer<IBackendCoordinator> m_coordinator;
  QPointer<CheckpointManager> m_checkpointManager;
  ActionExecutionHooks m_hooks;
  HitHistoryStore m_history;
};

}  // namespace gridlock::core::execution
