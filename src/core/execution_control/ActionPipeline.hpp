/**
 * @file ActionPipeline.hpp
 * @brief Ordered multi-action hit executor (`Suspend`, `LogMessage`, `CaptureStack`,
 *        `CreateCheckpoint`, `CaptureMemory`, `ExecuteLua`, `RunDebuggerCommands`,
 *        `EnableEventPoint`, `DisableEventPoint`, `NotifyUser`) and `HitHistoryStore`.
 */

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

/**
 * @class HitHistoryStore
 * @brief Bounded chronological log of fired event-point hits across MPI ranks.
 */
class HitHistoryStore {
 public:
  explicit HitHistoryStore(size_t maxEntries = 4096) noexcept : m_maxEntries(maxEntries) {}

  [[nodiscard]] static HitHistoryStore& instance();

  uint64_t append(HitHistoryRecord record);
  void clear() { m_records.clear(); }

  [[nodiscard]] const QVector<HitHistoryRecord>& records() const noexcept { return m_records; }
  [[nodiscard]] QVector<HitHistoryRecord> recordsForEventPoint(uint64_t eventPointId) const;
  [[nodiscard]] QVector<HitHistoryRecord> recordsForRank(int rank) const;

 private:
  size_t m_maxEntries = 4096;
  uint64_t m_nextSequence = 1;
  QVector<HitHistoryRecord> m_records;
};

/** @brief Pluggable execution callbacks invoked by `ActionPipeline` for side-effect actions. */
struct ActionExecutionHooks {
  std::function<QString(int rank, const QString& expr)> evaluateExpression;
  std::function<void(int rank, const QString& target, const QString& expandedLog)> logMessage;
  std::function<QStringList(int rank, int threadId)> captureStack;
  std::function<bool(int rank, const QString& note)> createCheckpoint;
  std::function<QByteArray(int rank, const QString& exprOrAddr, uint64_t byteCount)> captureMemory;
  std::function<bool(int rank, const QString& luaCode)> executeLua;
  std::function<bool(int rank, const QString& luaScriptPath)> executeLuaFile;
  std::function<void(int rank, const QStringList& commands)> runDebuggerCommands;
  std::function<void(const QString& message)> notifyUser;
};

/** @brief Outcome returned after evaluating and executing an event-point hit through `ActionPipeline`. */
struct ActionPipelineResult {
  bool fired = false;
  bool shouldSuspend = false;
  SuspendScope suspendScope = SuspendScope::AllRanks;
  uint64_t hitNumber = 0;
  QVector<EventActionKind> executedActions;
  QVector<EventActionKind> skippedUnsupportedActions;
  QVector<uint64_t> enabledEventPointIds;
  QVector<uint64_t> disabledEventPointIds;
  HitHistoryRecord historyRecord;
};

/**
 * @class ActionPipeline
 * @brief Coordinates `TriggerEvaluator`, `BackendCapabilities`, `EventPointRegistry` dependency
 *        chaining, ordered side-effect actions, and `HitHistoryStore` recording.
 */
class ActionPipeline : public QObject {
  Q_OBJECT

 public:
  explicit ActionPipeline(EventPointRegistry* registry,
                          QObject* parent = nullptr);
  ~ActionPipeline() override = default;

  void setCoordinator(IBackendCoordinator* coordinator) noexcept { m_coordinator = coordinator; }
  void setCheckpointManager(CheckpointManager* mgr) noexcept { m_checkpointManager = mgr; }
  [[nodiscard]] CheckpointManager* checkpointManager() const noexcept { return m_checkpointManager; }
  void setHooks(ActionExecutionHooks hooks) { m_hooks = std::move(hooks); }

  [[nodiscard]] HitHistoryStore& history() noexcept { return m_history; }
  [[nodiscard]] const HitHistoryStore& history() const noexcept { return m_history; }

  /** @brief Interpolates `{expr}` placeholders inside `logTemplate` for `rank`. */
  [[nodiscard]] QString expandLogTemplate(int rank, const QString& logTemplate) const;

  /**
   * @brief Evaluates `eventPointId` against `triggerCtx`; if triggered, executes its ordered
   *        actions (validating against `runtimeCtx` capabilities), chains `dependsOnId`,
   *        records a `HitHistoryRecord`, and reports whether execution should suspend or auto-continue.
   */
  ActionPipelineResult processHit(uint64_t eventPointId,
                                  const TriggerContext& triggerCtx,
                                  const SessionRuntimeContext& runtimeCtx = {});

 signals:
  void hitProcessed(const gridlock::core::execution::ActionPipelineResult& result);

 private:
  EventPointRegistry* m_registry = nullptr;
  IBackendCoordinator* m_coordinator = nullptr;
  CheckpointManager* m_checkpointManager = nullptr;
  ActionExecutionHooks m_hooks;
  HitHistoryStore m_history;
};

}  // namespace gridlock::core::execution
