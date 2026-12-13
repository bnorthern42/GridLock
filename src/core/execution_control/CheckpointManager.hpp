/// @file CheckpointManager.hpp
/// @brief Decoupled per-rank Copy-on-Write (`fork`) checkpoint manager supporting event-triggered snapshots, originating event-point metadata, and bounded rolling retention per rank.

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

/// @brief Metadata record for a per-rank Copy-on-Write checkpoint triggered by an event point or user action.
struct EventCheckpointRecord {
  /// @brief Local monotonic GridLock checkpoint ID.
  int checkpointId = 0;
  /// @brief Actual per-rank GDB checkpoint ID correlated from `IBackendCoordinator::checkpointsReady` (`-1` while pending correlation).
  int backendCheckpointId = -1;
  /// @brief Originating `EventPointSpec::id` (`0` for manual checkpoints).
  uint64_t eventPointId = 0;
  /// @brief Originating event point short code (`BP-1`, etc.).
  QString eventPointCode;
  /// @brief Target zero-based MPI rank.
  int rank = 0;
  /// @brief Creation epoch timestamp in milliseconds.
  qint64 timestampMs = 0;
  /// @brief Source `file:line` or symbol where the checkpoint was captured.
  QString callsite;
  /// @brief User or event-generated note identifying the snapshot.
  QString note;
};

/// @brief Tracks per-rank Linux `fork` Copy-on-Write process checkpoints with rolling retention caps.
/// @par State & Protocol Invariants
/// Because GDB assigns checkpoint IDs asynchronously after `checkpoint` executes,
/// `CheckpointManager` listens to `IBackendCoordinator::checkpointsReady()`, correlates backend
/// checkpoint IDs onto `EventCheckpointRecord`, and dispatches deferred `deleteCheckpoint()`
/// evictions once the backend confirms IDs so periodic checkpoints never exhaust PID tables.
class CheckpointManager : public QObject {
  Q_OBJECT

 public:
  /// @brief Constructs a checkpoint manager owned by `parent`.
  /// @param parent Optional Qt parent object.
  explicit CheckpointManager(QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~CheckpointManager() override = default;

  /// @brief Returns the process-wide shared `CheckpointManager` singleton.
  static CheckpointManager& instance();

  /// @brief Binds `coordinator` and connects to its `checkpointsReady` signal for backend ID correlation and eviction.
  /// @param coordinator Active backend coordinator or null to unbind.
  void setCoordinator(IBackendCoordinator* coordinator);

  /// @brief Returns the currently bound `IBackendCoordinator`, or null if unbound.
  [[nodiscard]] IBackendCoordinator* coordinator() const noexcept { return m_coordinator.data(); }

  /// @brief Configures the maximum retained checkpoints per rank (clamped to `>= 1`).
  /// @param maxCount Maximum retained checkpoints per MPI rank.
  void setMaxRetainedPerRank(int maxCount);

  /// @brief Returns the rolling retention cap per rank (`16` by default).
  [[nodiscard]] int maxRetainedPerRank() const noexcept { return m_maxRetainedPerRank; }

  /// @brief Creates a per-rank CoW checkpoint via `IBackendCoordinator::createCheckpoint` and evicts the oldest checkpoint when exceeding `maxRetainedPerRank()`.
  /// @param eventPointId Originating event point ID (`0` if manual).
  /// @param eventPointCode Short event point code (for example `"BP-1"`).
  /// @param rank Target zero-based MPI rank.
  /// @param callsite Source `file:line` or symbol label.
  /// @param note Optional descriptive note.
  /// @returns Local monotonic `checkpointId` assigned to the new record.
  int createEventTriggeredCheckpoint(uint64_t eventPointId,
                                     const QString& eventPointCode,
                                     int rank,
                                     const QString& callsite,
                                     const QString& note = QString());

  /// @brief Returns all retained checkpoint records across every rank.
  [[nodiscard]] QVector<EventCheckpointRecord> records() const { return m_records; }

  /// @brief Returns all retained checkpoint records belonging to `rank`.
  /// @param rank Target zero-based MPI rank.
  /// @returns Ordered checkpoint records for `rank`.
  [[nodiscard]] QVector<EventCheckpointRecord> recordsForRank(int rank) const;

  /// @brief Clears all tracked checkpoint records and pending eviction queues.
  void clear();

 signals:
  /// @brief Emitted whenever checkpoints are created, correlated, evicted, or cleared.
  void checkpointsChanged();

  /// @brief Emitted immediately after a new `EventCheckpointRecord` is registered.
  /// @param record Newly created checkpoint record.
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
