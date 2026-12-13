// Decoupled per-rank Copy-on-Write (`fork`) checkpoint manager supporting
// event-triggered snapshots, originating event-point metadata, and bounded
// rolling retention per rank.

#pragma once

#include "../hpc/IBackendCoordinator.hpp"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

#include <cstdint>

namespace gridlock::core::execution {

// Metadata record for a per-rank Copy-on-Write checkpoint triggered by an event
// point or user action.
struct EventCheckpointRecord {
  // Local monotonic GridLock checkpoint ID.
  int checkpointId = 0;
  // Actual per-rank GDB checkpoint ID correlated from
  // `IBackendCoordinator::checkpointsReady` (`-1` while pending correlation).
  int backendCheckpointId = -1;
  // Originating `EventPointSpec::id` (`0` for manual checkpoints).
  uint64_t eventPointId = 0;
  // Originating event point short code (`BP-1`, etc.).
  QString eventPointCode;
  // Target zero-based MPI rank.
  int rank = 0;
  // Creation epoch timestamp in milliseconds.
  qint64 timestampMs = 0;
  // Source `file:line` or symbol where the checkpoint was captured.
  QString callsite;
  // User or event-generated note identifying the snapshot.
  QString note;
};

// Tracks per-rank Linux `fork` Copy-on-Write process checkpoints with rolling
// retention caps so periodic event-triggered checkpoints never exhaust host
// memory or PID tables.
//
// Because GDB assigns checkpoint IDs asynchronously after `checkpoint` executes,
// `CheckpointManager` listens to `IBackendCoordinator::checkpointsReady()`,
// correlates backend checkpoint IDs onto `EventCheckpointRecord`, and dispatches
// deferred `deleteCheckpoint()` evictions once the backend confirms IDs.
class CheckpointManager : public QObject {
  Q_OBJECT

 public:
  // Constructs a checkpoint manager owned by `parent`.
  explicit CheckpointManager(QObject* parent = nullptr);

  // Default virtual destructor.
  ~CheckpointManager() override = default;

  // Returns the process-wide shared `CheckpointManager` singleton.
  static CheckpointManager& instance();

  // Binds `coordinator` and connects to its `checkpointsReady` signal for
  // backend ID correlation and eviction.
  void setCoordinator(IBackendCoordinator* coordinator);

  // Returns the currently bound `IBackendCoordinator`, or null if unbound.
  [[nodiscard]] IBackendCoordinator* coordinator() const noexcept { return m_coordinator.data(); }

  // Configures the maximum retained checkpoints per rank (clamped to `>= 1`).
  void setMaxRetainedPerRank(int maxCount);

  // Returns the rolling retention cap per rank (`16` by default).
  [[nodiscard]] int maxRetainedPerRank() const noexcept { return m_maxRetainedPerRank; }

  // Creates a per-rank CoW checkpoint via `IBackendCoordinator::createCheckpoint`
  // and evicts the oldest checkpoint for `rank` when exceeding
  // `maxRetainedPerRank()`, returning the local `checkpointId`.
  int createEventTriggeredCheckpoint(uint64_t eventPointId,
                                     const QString& eventPointCode,
                                     int rank,
                                     const QString& callsite,
                                     const QString& note = QString());

  // Returns all retained checkpoint records across every rank.
  [[nodiscard]] QVector<EventCheckpointRecord> records() const { return m_records; }

  // Returns all retained checkpoint records belonging to `rank`.
  [[nodiscard]] QVector<EventCheckpointRecord> recordsForRank(int rank) const;

  // Clears all tracked checkpoint records and pending eviction queues.
  void clear();

 signals:
  // Emitted whenever checkpoints are created, correlated, evicted, or cleared.
  void checkpointsChanged();
  // Emitted immediately after a new `EventCheckpointRecord` is registered.
  void checkpointCreated(const gridlock::core::execution::EventCheckpointRecord& record);

 private:
  void onBackendCheckpointsReady(int rank, const QVector<ProcessCheckpoint>& checkpoints);

  QPointer<IBackendCoordinator> m_coordinator;
  QMetaObject::Connection m_checkpointsReadyConn;
  int m_maxRetainedPerRank = 16;
  int m_nextCheckpointId = 1;
  QVector<EventCheckpointRecord> m_records;
  QHash<int, int> m_pendingEvictionsByRank;
  QHash<int, QStringList> m_pendingEvictionNotesByRank;
  QHash<int, QSet<int>> m_deletedBackendIdsByRank;
};

}  // namespace gridlock::core::execution
