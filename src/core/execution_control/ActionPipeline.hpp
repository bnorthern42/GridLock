// Ordered multi-action event-point hit executor and bounded chronological
// `HitHistoryStore`.

#pragma once

#include "BackendCapabilities.hpp"
#include "CheckpointManager.hpp"
#include "EventPointRegistry.hpp"
#include "TriggerEvaluator.hpp"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>

class IBackendCoordinator;

namespace gridlock::core::execution {

// Bounded chronological log of fired event-point hits across MPI ranks.
//
// Evicts the oldest record once `m_records.size()` exceeds `m_maxEntries`
// (`4096` default) so high-frequency tracepoints remain bounded in memory.
class HitHistoryStore {
 public:
  // Constructs a store retaining up to `maxEntries` chronological hit records.
  explicit HitHistoryStore(size_t maxEntries = 4096) noexcept : m_maxEntries(maxEntries) {}

  // Returns the process-wide shared `HitHistoryStore` singleton.
  [[nodiscard]] static HitHistoryStore& instance();

  // Assigns a monotonic sequence number, appends `record` (evicting the oldest
  // entry if full), and returns the assigned sequence number.
  uint64_t append(HitHistoryRecord record);

  // Discards all stored hit records.
  void clear() { m_records.clear(); }

  // Returns all retained hit records in chronological order.
  [[nodiscard]] const QVector<HitHistoryRecord>& records() const noexcept { return m_records; }
  // Returns all retained records matching `eventPointId`.
  [[nodiscard]] QVector<HitHistoryRecord> recordsForEventPoint(uint64_t eventPointId) const;
  // Returns all retained records triggered on `rank`.
  [[nodiscard]] QVector<HitHistoryRecord> recordsForRank(int rank) const;

 private:
  size_t m_maxEntries = 4096;
  uint64_t m_nextSequence = 1;
  QVector<HitHistoryRecord> m_records;
};

// Pluggable host execution callbacks invoked by `ActionPipeline` for
// side-effect actions so pipeline logic stays testable headlessly without a
// live debugger or Lua VM.
struct ActionExecutionHooks {
  // Evaluates a debugger expression inside `{expr}` log templates on `rank`.
  std::function<QString(int rank, const QString& expr)> evaluateExpression;
  // Emits a formatted tracepoint log line for `(rank, target)`.
  std::function<void(int rank, const QString& target, const QString& expandedLog)> logMessage;
  // Captures the stack backtrace for `(rank, threadId)`.
  std::function<QStringList(int rank, int threadId)> captureStack;
  // Requests a CoW checkpoint on `rank` annotated with `note`.
  std::function<bool(int rank, const QString& note)> createCheckpoint;
  // Reads `byteCount` target memory bytes at `exprOrAddr` on `rank`.
  std::function<QByteArray(int rank, const QString& exprOrAddr, uint64_t byteCount)> captureMemory;
  // Executes an inline Lua snippet for `rank`.
  std::function<bool(int rank, const QString& luaCode)> executeLua;
  // Executes a Lua script file for `rank`.
  std::function<bool(int rank, const QString& luaScriptPath)> executeLuaFile;
  // Dispatches raw GDB/LLDB command lines on `rank`.
  std::function<void(int rank, const QStringList& commands)> runDebuggerCommands;
  // Displays a user-facing notification message.
  std::function<void(const QString& message)> notifyUser;
};

// Outcome returned after evaluating and executing an event-point hit through
// `ActionPipeline::processHit()`.
struct ActionPipelineResult {
  // True when scope, condition, and hit-policy gates passed and the pipeline
  // fired.
  bool fired = false;
  // True when an executed `Suspend` action requires halting target execution
  // instead of auto-continuing.
  bool shouldSuspend = false;
  // Effective halt granularity when `shouldSuspend` is true.
  SuspendScope suspendScope = SuspendScope::AllRanks;
  // 1-based hit count recorded on the event point.
  uint64_t hitNumber = 0;
  // Ordered list of action kinds executed during this hit.
  QVector<EventActionKind> executedActions;
  // Action kinds skipped because `BackendCapabilities` reported them
  // unsupported in the active `SessionRuntimeContext`.
  QVector<EventActionKind> skippedUnsupportedActions;
  // Event point IDs enabled by `EnableEventPoint` actions or `dependsOnId`
  // chaining.
  QVector<uint64_t> enabledEventPointIds;
  // Event point IDs disabled by `DisableEventPoint` actions or `HitPolicy::Once`.
  QVector<uint64_t> disabledEventPointIds;
  // Immutable audit record appended to `HitHistoryStore`.
  HitHistoryRecord historyRecord;
};

// Coordinates `TriggerEvaluator`, `BackendCapabilities`, `EventPointRegistry`
// dependency chaining, ordered side-effect actions, and `HitHistoryStore`
// recording.
//
// Evaluates scope, condition, and `HitPolicy` before running any action;
// unsupported actions for the active backend (such as CoW checkpoints under
// LLDB-DAP or remote targets) are recorded in `skippedUnsupportedActions` with
// diagnostic warnings rather than aborting subsequent actions in the pipeline.
class ActionPipeline : public QObject {
  Q_OBJECT

 public:
  // Constructs a pipeline bound to `registry`.
  explicit ActionPipeline(EventPointRegistry* registry,
                          QObject* parent = nullptr);

  // Default virtual destructor.
  ~ActionPipeline() override = default;

  // Binds the active debugger coordinator used when hooks are not overridden.
  void setCoordinator(IBackendCoordinator* coordinator) noexcept { m_coordinator = coordinator; }
  // Binds the `CheckpointManager` invoked by `CreateCheckpoint` actions.
  void setCheckpointManager(CheckpointManager* mgr) noexcept { m_checkpointManager = mgr; }
  // Returns the currently bound `CheckpointManager`, or null.
  [[nodiscard]] CheckpointManager* checkpointManager() const noexcept { return m_checkpointManager; }
  // Installs custom side-effect execution callbacks.
  void setHooks(ActionExecutionHooks hooks) { m_hooks = std::move(hooks); }

  // Returns the mutable chronological hit history store.
  [[nodiscard]] HitHistoryStore& history() noexcept { return m_history; }
  // Returns the hit history store (const overload).
  [[nodiscard]] const HitHistoryStore& history() const noexcept { return m_history; }

  // Interpolates `{expr}` placeholders inside `logTemplate` for `rank` using
  // `ActionExecutionHooks::evaluateExpression`.
  [[nodiscard]] QString expandLogTemplate(int rank, const QString& logTemplate) const;

  // Evaluates `eventPointId` against `triggerCtx`; when triggered, validates
  // each action against `runtimeCtx`, executes supported actions in order,
  // activates `dependsOnId` dependents, records a `HitHistoryRecord`, and
  // reports whether execution should suspend or auto-continue.
  ActionPipelineResult processHit(uint64_t eventPointId,
                                  const TriggerContext& triggerCtx,
                                  const SessionRuntimeContext& runtimeCtx = {});

 signals:
  // Emitted after `processHit()` completes for a fired event point.
  void hitProcessed(const gridlock::core::execution::ActionPipelineResult& result);

 private:
  EventPointRegistry* m_registry = nullptr;
  IBackendCoordinator* m_coordinator = nullptr;
  CheckpointManager* m_checkpointManager = nullptr;
  ActionExecutionHooks m_hooks;
  HitHistoryStore m_history;
};

}  // namespace gridlock::core::execution
