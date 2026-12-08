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
  if (m_coordinator == coordinator) return;
  if (m_checkpointsReadyConn) {
    QObject::disconnect(m_checkpointsReadyConn);
    m_checkpointsReadyConn = {};
  }
  m_coordinator = coordinator;
  m_pendingEvictionsByRank.clear();
  m_deletedBackendIdsByRank.clear();
  if (m_coordinator) {
    m_checkpointsReadyConn = connect(
        m_coordinator.data(), &IBackendCoordinator::checkpointsReady, this,
        [this](int rank, const QVector<ProcessCheckpoint>& checkpoints) {
          onBackendCheckpointsReady(rank, checkpoints);
        });
  }
}

void CheckpointManager::onBackendCheckpointsReady(int rank,
                                                  const QVector<ProcessCheckpoint>& checkpoints) {
  const int safeRank = (std::max)(0, rank);
  QVector<int> liveIds;
  liveIds.reserve(checkpoints.size());
  for (const auto& cp : checkpoints) {
    if (cp.id > 0) liveIds.append(cp.id);
  }
  std::sort(liveIds.begin(), liveIds.end());

  QSet<int> assignedIds;
  for (const auto& r : m_records) {
    if (r.rank == safeRank && r.backendCheckpointId > 0) assignedIds.insert(r.backendCheckpointId);
  }
  const auto& deletedSet = m_deletedBackendIdsByRank[safeRank];

  // Drain pending evictions first using the oldest unassigned backend IDs reported for this rank.
  int& pendingEvict = m_pendingEvictionsByRank[safeRank];
  QVector<int> newlyAssigned;
  for (int bid : liveIds) {
    if (assignedIds.contains(bid) || deletedSet.contains(bid)) continue;
    if (pendingEvict > 0) {
      --pendingEvict;
      m_deletedBackendIdsByRank[safeRank].insert(bid);
      if (m_coordinator) m_coordinator->deleteCheckpoint(safeRank, bid);
      continue;
    }
    newlyAssigned.append(bid);
  }

  // Correlate remaining unassigned backend IDs with records on this rank in creation order.
  qsizetype nextIdx = 0;
  bool updated = false;
  for (auto& r : m_records) {
    if (r.rank != safeRank || r.backendCheckpointId > 0) continue;
    if (nextIdx >= newlyAssigned.size()) break;
    r.backendCheckpointId = newlyAssigned[nextIdx++];
    updated = true;
  }
  if (updated) emit checkpointsChanged();
}

void CheckpointManager::setMaxRetainedPerRank(int maxCount) {
  m_maxRetainedPerRank = (std::max)(1, maxCount);
}

int CheckpointManager::createEventTriggeredCheckpoint(uint64_t eventPointId,
                                                      const QString& eventPointCode,
                                                      int rank,
                                                      const QString& callsite,
                                                      const QString& note) {
  const int safeRank = (std::max)(0, rank);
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

  // Append before calling createCheckpoint so synchronous checkpointsReady correlates this record immediately.
  m_records.append(rec);
  if (m_coordinator) {
    m_coordinator->createCheckpoint(safeRank, rec.note);
  }

  // Enforce rolling per-rank checkpoint retention using actual per-rank backend checkpoint IDs.
  int countForRank = 0;
  for (const auto& r : m_records) {
    if (r.rank == safeRank) ++countForRank;
  }
  while (countForRank > m_maxRetainedPerRank) {
    for (qsizetype i = 0; i < m_records.size(); ++i) {
      if (m_records[i].rank == safeRank) {
        const int backendId = m_records[i].backendCheckpointId;
        m_records.removeAt(i);
        --countForRank;
        if (m_coordinator) {
          if (backendId > 0) {
            m_deletedBackendIdsByRank[safeRank].insert(backendId);
            m_coordinator->deleteCheckpoint(safeRank, backendId);
          } else {
            m_pendingEvictionsByRank[safeRank] += 1;
          }
        }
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
  m_pendingEvictionsByRank.clear();
  m_deletedBackendIdsByRank.clear();
  if (m_records.isEmpty()) return;
  m_records.clear();
  emit checkpointsChanged();
}

}  // namespace gridlock::core::execution
