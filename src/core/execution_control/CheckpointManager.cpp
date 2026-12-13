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
  m_pendingEvictionNotesByRank.clear();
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
  QVector<ProcessCheckpoint> sortedCps;
  sortedCps.reserve(checkpoints.size());
  for (const auto& cp : checkpoints) {
    if (cp.id > 0) sortedCps.append(cp);
  }
  std::sort(sortedCps.begin(), sortedCps.end(),
            [](const ProcessCheckpoint& a, const ProcessCheckpoint& b) { return a.id < b.id; });

  QSet<int> assignedIds;
  for (const auto& r : m_records) {
    if (r.rank == safeRank && r.backendCheckpointId > 0) assignedIds.insert(r.backendCheckpointId);
  }
  auto& deletedSet = m_deletedBackendIdsByRank[safeRank];
  int& pendingEvict = m_pendingEvictionsByRank[safeRank];
  auto& pendingNotes = m_pendingEvictionNotesByRank[safeRank];

  QVector<ProcessCheckpoint> unassigned;
  unassigned.reserve(sortedCps.size());
  for (const auto& cp : sortedCps) {
    if (assignedIds.contains(cp.id) || deletedSet.contains(cp.id)) continue;
    unassigned.append(cp);
  }

  // Pass 1: Match checkpoints with explicit notes against pending eviction notes or unassigned records first.
  QSet<int> consumedIds;
  bool updated = false;
  for (const auto& cp : unassigned) {
    const QString cpNote = cp.note.trimmed();
    if (cpNote.isEmpty()) continue;
    const qsizetype evIdx = pendingNotes.indexOf(cpNote);
    if (evIdx >= 0 && pendingEvict > 0) {
      pendingNotes.removeAt(evIdx);
      --pendingEvict;
      deletedSet.insert(cp.id);
      consumedIds.insert(cp.id);
      if (m_coordinator) m_coordinator->deleteCheckpoint(safeRank, cp.id);
      continue;
    }
    for (auto& r : m_records) {
      if (r.rank != safeRank || r.backendCheckpointId > 0) continue;
      if (r.note.trimmed() == cpNote) {
        r.backendCheckpointId = cp.id;
        consumedIds.insert(cp.id);
        updated = true;
        break;
      }
    }
  }

  // Pass 2: Fall back to positional matching ONLY for unassigned checkpoints without an unrelated manual note.
  QVector<int> fallbackIds;
  for (const auto& cp : unassigned) {
    if (consumedIds.contains(cp.id)) continue;
    if (!cp.note.trimmed().isEmpty()) continue;
    if (pendingEvict > 0) {
      --pendingEvict;
      if (!pendingNotes.isEmpty()) pendingNotes.removeFirst();
      deletedSet.insert(cp.id);
      if (m_coordinator) m_coordinator->deleteCheckpoint(safeRank, cp.id);
      continue;
    }
    fallbackIds.append(cp.id);
  }

  qsizetype nextIdx = 0;
  for (auto& r : m_records) {
    if (r.rank != safeRank || r.backendCheckpointId > 0) continue;
    if (nextIdx >= fallbackIds.size()) break;
    r.backendCheckpointId = fallbackIds[nextIdx++];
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
        const QString evictedNote = m_records[i].note.trimmed();
        m_records.removeAt(i);
        --countForRank;
        if (m_coordinator) {
          if (backendId > 0) {
            m_deletedBackendIdsByRank[safeRank].insert(backendId);
            m_coordinator->deleteCheckpoint(safeRank, backendId);
          } else {
            m_pendingEvictionsByRank[safeRank] += 1;
            if (!evictedNote.isEmpty()) m_pendingEvictionNotesByRank[safeRank].append(evictedNote);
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
  m_pendingEvictionNotesByRank.clear();
  m_deletedBackendIdsByRank.clear();
  if (m_records.isEmpty()) return;
  m_records.clear();
  emit checkpointsChanged();
}

}  // namespace gridlock::core::execution
