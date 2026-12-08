/**
 * @file CheckpointManager.hpp
 * @brief Decoupled per-rank Copy-on-Write (`fork`) checkpoint manager supporting event-triggered
 *        snapshots, originating event-point metadata, and bounded rolling retention per rank.
 */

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

/** @brief Metadata record for a per-rank Copy-on-Write checkpoint triggered by an event point or user. */
struct EventCheckpointRecord {
  int checkpointId = 0;
  int backendCheckpointId = -1;  ///< Actual per-rank GDB checkpoint ID correlated from `checkpointsReady`.
  uint64_t eventPointId = 0;
  QString eventPointCode;
  int rank = 0;
  qint64 timestampMs = 0;
  QString callsite;
  QString note;
};

/**
 * @class CheckpointManager
 * @brief Tracks per-rank Copy-on-Write process checkpoints with rolling retention caps so
 *        periodic event-triggered checkpoints (e.g., every 100 iterations) never exhaust memory.
 */
class CheckpointManager : public QObject {
  Q_OBJECT

 public:
  explicit CheckpointManager(QObject* parent = nullptr);
  ~CheckpointManager() override = default;

  static CheckpointManager& instance();

  void setCoordinator(IBackendCoordinator* coordinator);
  [[nodiscard]] IBackendCoordinator* coordinator() const noexcept { return m_coordinator.data(); }

  void setMaxRetainedPerRank(int maxCount);
  [[nodiscard]] int maxRetainedPerRank() const noexcept { return m_maxRetainedPerRank; }

  /**
   * @brief Creates a per-rank CoW checkpoint, invokes `IBackendCoordinator::createCheckpoint`,
   *        and evicts the oldest checkpoint for `rank` when exceeding `maxRetainedPerRank()`.
   */
  int createEventTriggeredCheckpoint(uint64_t eventPointId,
                                     const QString& eventPointCode,
                                     int rank,
                                     const QString& callsite,
                                     const QString& note = QString());

  [[nodiscard]] QVector<EventCheckpointRecord> records() const { return m_records; }
  [[nodiscard]] QVector<EventCheckpointRecord> recordsForRank(int rank) const;
  void clear();

 signals:
  void checkpointsChanged();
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
