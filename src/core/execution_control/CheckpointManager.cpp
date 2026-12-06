/**
 * @file CheckpointManager.cpp
 * @brief Implementation of per-rank Copy-on-Write (`fork`) checkpoint tracking and bounded
 *        rolling retention for event-point-triggered checkpoints.
 */

#include "CheckpointManager.hpp"

#include <QDateTime>

#include <algorithm>

namespace gridlock::core::execution {

CheckpointManager::CheckpointManager(QObject* parent) : QObject(parent) {}

CheckpointManager& CheckpointManager::instance() {
  static CheckpointManager inst;
  return inst;
}

void CheckpointManager::setCoordinator(IBackendCoordinator* coordinator) {
  m_coordinator = coordinator;
}

void CheckpointManager::setMaxRetainedPerRank(int maxCount) {
  m_maxRetainedPerRank = std::max(1, maxCount);
}

int CheckpointManager::createEventTriggeredCheckpoint(uint64_t eventPointId,
                                                      const QString& eventPointCode,
                                                      int rank,
                                                      const QString& callsite,
                                                      const QString& note) {
  const int safeRank = std::max(0, rank);
  EventCheckpointRecord rec;
  rec.checkpointId = m_nextCheckpointId++;
  rec.eventPointId = eventPointId;
  rec.eventPointCode = eventPointCode;
  rec.rank = safeRank;
  rec.timestampMs = QDateTime::currentMSecsSinceEpoch();
  rec.callsite = callsite;
  rec.note = note.trimmed().isEmpty()
                 ? QStringLiteral("%1 @ %2").arg(eventPointCode, callsite)
                 : note.trimmed();

  if (m_coordinator) {
    m_coordinator->createCheckpoint(safeRank, rec.note);
  }
  m_records.append(rec);

  // Enforce rolling per-rank checkpoint retention so periodic event triggers never exhaust memory.
  int countForRank = 0;
  for (const auto& r : m_records) {
    if (r.rank == safeRank) ++countForRank;
  }
  while (countForRank > m_maxRetainedPerRank) {
    for (qsizetype i = 0; i < m_records.size(); ++i) {
      if (m_records[i].rank == safeRank) {
        const int evictedId = m_records[i].checkpointId;
        m_records.removeAt(i);
        --countForRank;
        if (m_coordinator) m_coordinator->deleteCheckpoint(safeRank, evictedId);
        break;
      }
    }
  }

  emit checkpointCreated(rec);
  emit checkpointsChanged();
  return rec.checkpointId;
}

QVector<EventCheckpointRecord> CheckpointManager::recordsForRank(int rank) const {
  QVector<EventCheckpointRecord> out;
  for (const auto& r : m_records) {
    if (r.rank == rank) out.append(r);
  }
  return out;
}

void CheckpointManager::clear() {
  if (m_records.isEmpty()) return;
  m_records.clear();
  emit checkpointsChanged();
}

}  // namespace gridlock::core::execution
