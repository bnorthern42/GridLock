/**
 * @file MemoryRankDiffCoordinator.cpp
 * @brief Implementation of asynchronous multi-rank/multi-thread memory diff coordination.
 */

#include "MemoryRankDiffCoordinator.hpp"

#include "../../../core/hpc/dap/DapCoordinator.hpp"
#include "../../../core/hpc/memory/MemoryBoundsValidator.hpp"
#include "../../../core/mpi/MpiLimits.hpp"

#include <QCoreApplication>
#include <QMetaObject>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace gridlock::ui {

MemoryRankDiffCoordinator::MemoryRankDiffCoordinator(QObject* parent)
    : QObject(parent),
      m_nativeReader([](pid_t pid, uintptr_t address, size_t byteCount) {
        return NativeMemoryReader::readBytesDetailed(pid, address, byteCount);
      }) {}

void MemoryRankDiffCoordinator::setBackendCoordinator(::IBackendCoordinator* coordinator) {
  if (m_coordinator == coordinator) return;
  if (m_coordinator) {
    disconnect(m_coordinator, nullptr, this, nullptr);
  }
  m_coordinator = coordinator;
  m_isSingleAdapterDap = (qobject_cast<::DapCoordinator*>(coordinator) != nullptr);
  if (m_coordinator) {
    connect(m_coordinator, &::IBackendCoordinator::expressionEvaluated,
            this, &MemoryRankDiffCoordinator::onExpressionEvaluated, Qt::UniqueConnection);
    connect(m_coordinator, &::IBackendCoordinator::memoryRead,
            this, &MemoryRankDiffCoordinator::onBackendMemoryRead, Qt::UniqueConnection);
  }
}

void MemoryRankDiffCoordinator::cancel() {
  ++m_generation;
  m_items.clear();
}

QVector<int> MemoryRankDiffCoordinator::parseTargetSpec(const QString& spec,
                                                        int baselineId,
                                                        int maxCount,
                                                        int maxTabs) {
  QVector<int> out;
  const int upperCount = std::clamp(maxCount, 1, gridlock::core::mpi::kMaxMpiRanks);
  const int cap = std::clamp(maxTabs, 1, kMaxDiffTabs);
  const QString trimmed = spec.trimmed();
  QSet<int> seen;

  auto appendId = [&](int id) {
    if (out.size() >= cap) return;
    if (id < 0 || id >= upperCount || id == baselineId || seen.contains(id)) return;
    seen.insert(id);
    out.append(id);
  };

  if (trimmed.compare(QStringLiteral("all"), Qt::CaseInsensitive) == 0) {
    for (int i = 0; i < upperCount && out.size() < cap; ++i) appendId(i);
    return out;
  }

  const QStringList parts = trimmed.split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts);
  for (const QString& part : parts) {
    if (out.size() >= cap) break;
    const int dash = part.indexOf(QLatin1Char('-'));
    if (dash > 0) {
      bool okLo = false;
      bool okHi = false;
      const int lo = part.left(dash).toInt(&okLo);
      const int hi = part.mid(dash + 1).toInt(&okHi);
      if (okLo && okHi && lo <= hi) {
        for (int v = lo; v <= hi && out.size() < cap; ++v) appendId(v);
      }
    } else {
      bool ok = false;
      const int val = part.toInt(&ok);
      if (ok) appendId(val);
    }
  }
  return out;
}

uint64_t MemoryRankDiffCoordinator::parseHexOrDecAddress(const QString& text, bool* okOut) {
  if (okOut) *okOut = false;
  const QString s = text.trimmed();
  if (s.isEmpty() || s.startsWith(QLatin1Char('$')) || s.startsWith(QLatin1Char('&'))) return 0ULL;
  bool ok = false;
  uint64_t val = 0ULL;
  if (s.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
    val = s.mid(2).toULongLong(&ok, 16);
  } else if (s.startsWith(QStringLiteral("0d"), Qt::CaseInsensitive)) {
    val = s.mid(2).toULongLong(&ok, 10);
  } else {
    val = s.toULongLong(&ok, 16);
  }
  if (ok && val != 0ULL) {
    if (okOut) *okOut = true;
    return val;
  }
  return 0ULL;
}

uint64_t MemoryRankDiffCoordinator::startComparison(const MemoryDiffRequest& request) {
  const uint64_t gen = ++m_generation;
  m_activeScope = request.scope;
  m_activeExpr = request.addressExpression.trimmed();
  m_activeLength = std::clamp(request.length, 1, kMaxDiffBytes);
  m_items.clear();

  PendingItem baseItem;
  baseItem.entry.rank = std::clamp(request.baselineRank, 0, gridlock::core::mpi::kMaxMpiRanks - 1);
  baseItem.entry.threadId = (request.scope == MemoryCompareScope::Threads) ? (std::max)(0, request.baselineThreadId) : -1;
  baseItem.entry.isBaseline = true;
  baseItem.entry.label = (request.scope == MemoryCompareScope::Threads)
                             ? QStringLiteral("Rank %1 / T%2").arg(baseItem.entry.rank).arg(baseItem.entry.threadId)
                             : QStringLiteral("Rank %1").arg(baseItem.entry.rank);
  m_items.append(std::move(baseItem));

  QSet<int> seenTargets;
  const int maxTargets = kMaxDiffTabs;
  for (int id : request.targetIds) {
    if (m_items.size() - 1 >= maxTargets) break;
    if (id < 0 || seenTargets.contains(id)) continue;
    if (request.scope == MemoryCompareScope::Ranks && id >= gridlock::core::mpi::kMaxMpiRanks) continue;
    seenTargets.insert(id);

    PendingItem tItem;
    if (request.scope == MemoryCompareScope::Threads) {
      tItem.entry.rank = baseItem.entry.rank;
      tItem.entry.threadId = id;
      tItem.entry.label = QStringLiteral("Rank %1 / T%2").arg(tItem.entry.rank).arg(tItem.entry.threadId);
    } else {
      tItem.entry.rank = id;
      tItem.entry.threadId = -1;
      tItem.entry.label = QStringLiteral("Rank %1").arg(id);
    }
    m_items.append(std::move(tItem));
  }

  if (m_activeExpr.isEmpty()) {
    for (auto& item : m_items) {
      item.entry.error = QStringLiteral("Invalid address");
      item.done = true;
    }
    finishIfComplete(gen);
    return gen;
  }

  for (int i = 0; i < m_items.size(); ++i) {
    startAddressResolution(gen, i);
  }
  finishIfComplete(gen);
  return gen;
}

void MemoryRankDiffCoordinator::startAddressResolution(uint64_t gen, int itemIndex) {
  if (gen != m_generation || itemIndex < 0 || itemIndex >= m_items.size()) return;
  auto& item = m_items[itemIndex];

  bool litOk = false;
  const uint64_t litAddr = parseHexOrDecAddress(m_activeExpr, &litOk);
  if (litOk && litAddr != 0ULL) {
    item.entry.resolvedAddress = litAddr;
    item.addrResolved = true;
    beginMemoryRead(gen, itemIndex);
    return;
  }

  if (m_activeScope == MemoryCompareScope::Ranks && m_registerResolver) {
    bool regOk = false;
    const uint64_t regAddr = m_registerResolver(item.entry.rank, m_activeExpr, &regOk);
    if (regOk && regAddr != 0ULL) {
      item.entry.resolvedAddress = regAddr;
      item.addrResolved = true;
      beginMemoryRead(gen, itemIndex);
      return;
    }
  }

  if (!m_coordinator) {
    item.entry.error = QStringLiteral("Invalid address (no active debugger)");
    item.done = true;
    return;
  }
  if (m_rankStoppedCheck && !m_rankStoppedCheck(item.entry.rank)) {
    item.entry.error = QStringLiteral("Running");
    item.done = true;
    return;
  }
  if (m_isSingleAdapterDap && m_activeScope == MemoryCompareScope::Ranks && item.entry.rank != 0) {
    item.entry.error = QStringLiteral("DAP multi-rank expression eval unsupported");
    item.done = true;
    return;
  }

  item.awaitingEval = true;
  if (m_activeScope == MemoryCompareScope::Threads && item.entry.threadId >= 0) {
    m_coordinator->selectStackFrame(item.entry.rank, item.entry.threadId, 0);
  }
  m_coordinator->evaluateExpression(item.entry.rank, m_activeExpr);

  const QPointer<MemoryRankDiffCoordinator> self(this);
  QTimer::singleShot(1500, this, [self, gen, itemIndex]() {
    if (!self || gen != self->m_generation || itemIndex >= self->m_items.size()) return;
    auto& pending = self->m_items[itemIndex];
    if (pending.awaitingEval && !pending.done) {
      pending.awaitingEval = false;
      pending.entry.error = QStringLiteral("Invalid address (evaluation timed out)");
      pending.done = true;
      self->finishIfComplete(gen);
    }
  });
}

void MemoryRankDiffCoordinator::onExpressionEvaluated(int rankId, const QString& expr, const QString& result) {
  if (m_items.isEmpty()) return;
  const uint64_t gen = m_generation;
  const QString cleanExpr = expr.trimmed();
  for (int i = 0; i < m_items.size(); ++i) {
    auto& item = m_items[i];
    if (!item.awaitingEval || item.done || item.entry.rank != rankId) continue;
    if (!cleanExpr.isEmpty() && cleanExpr != m_activeExpr) continue;

    item.awaitingEval = false;
    static const QRegularExpression hexRe(QStringLiteral("0x([0-9a-fA-F]+)"));
    bool evalOk = false;
    uint64_t evalAddr = 0ULL;
    if (const auto m = hexRe.match(result); m.hasMatch()) {
      evalAddr = m.captured(1).toULongLong(&evalOk, 16);
    }
    if (!evalOk || evalAddr == 0ULL) {
      item.entry.error = QStringLiteral("Invalid address");
      item.done = true;
      finishIfComplete(gen);
    } else {
      item.entry.resolvedAddress = evalAddr;
      item.addrResolved = true;
      beginMemoryRead(gen, i);
    }
    break;
  }
}

void MemoryRankDiffCoordinator::beginMemoryRead(uint64_t gen, int itemIndex) {
  if (gen != m_generation || itemIndex < 0 || itemIndex >= m_items.size()) return;
  auto& item = m_items[itemIndex];
  const uint64_t addr = item.entry.resolvedAddress;
  const int length = m_activeLength;

  std::string boundsErr;
  if (!gridlock::hpc::MemoryBoundsValidator::validateBounds(
          static_cast<uintptr_t>(addr),
          gridlock::hpc::MemoryBoundsValidator::MAX_SAFE_IPC_BYTES,
          0, static_cast<size_t>(length), boundsErr)) {
    item.entry.error = QStringLiteral("Invalid address");
    item.done = true;
    finishIfComplete(gen);
    return;
  }

  const qint64 pid = m_pidResolver ? m_pidResolver(item.entry.rank)
                                   : (m_coordinator ? m_coordinator->pidForRank(item.entry.rank) : 0LL);
  if (pid > 0 && m_nativeReader) {
    const QPointer<MemoryRankDiffCoordinator> self(this);
    const auto reader = m_nativeReader;
    (void)QtConcurrent::run([self, gen, itemIndex, pid, addr, length, reader]() {
      const NativeMemoryReader::NativeReadResult res =
          reader(static_cast<pid_t>(pid), static_cast<uintptr_t>(addr), static_cast<size_t>(length));
      if (!self) return;
      QMetaObject::invokeMethod(
          self,
          [self, gen, itemIndex, res]() {
            if (!self || gen != self->m_generation || itemIndex >= self->m_items.size()) return;
            auto& target = self->m_items[itemIndex];
            if (target.done) return;
            if (res.ok()) {
              target.entry.bytes = QByteArray(
                  reinterpret_cast<const char*>(res.bytes.data()),
                  static_cast<qsizetype>(res.bytes.size()));
              target.done = true;
              self->finishIfComplete(gen);
              return;
            }
            const QString nativeErr = QString::fromStdString(res.errorDetail);
            self->dispatchBackendMemoryFallback(gen, itemIndex, nativeErr);
          },
          Qt::QueuedConnection);
    });
    return;
  }

  dispatchBackendMemoryFallback(gen, itemIndex, QString());
}

void MemoryRankDiffCoordinator::dispatchBackendMemoryFallback(uint64_t gen,
                                                              int itemIndex,
                                                              const QString& nativeErr) {
  if (gen != m_generation || itemIndex < 0 || itemIndex >= m_items.size()) return;
  auto& item = m_items[itemIndex];

  if (!m_coordinator) {
    item.entry.error = nativeErr.isEmpty() ? QStringLiteral("No active debugger session") : nativeErr;
    item.done = true;
    finishIfComplete(gen);
    return;
  }

  if (m_isSingleAdapterDap && m_activeScope == MemoryCompareScope::Ranks && item.entry.rank != 0) {
    item.entry.error = nativeErr.isEmpty()
                           ? QStringLiteral("DAP multi-rank read requires local process_vm_readv")
                           : QStringLiteral("%1 (DAP multi-rank fallback unavailable)").arg(nativeErr);
    item.done = true;
    finishIfComplete(gen);
    return;
  }

  if (m_rankStoppedCheck && !m_rankStoppedCheck(item.entry.rank)) {
    item.entry.error = nativeErr.isEmpty() ? QStringLiteral("Running")
                                           : QStringLiteral("%1 (rank running)").arg(nativeErr);
    item.done = true;
    finishIfComplete(gen);
    return;
  }

  item.awaitingMemRead = true;
  if (m_activeScope == MemoryCompareScope::Threads && item.entry.threadId >= 0) {
    m_coordinator->selectStackFrame(item.entry.rank, item.entry.threadId, 0);
  }
  m_coordinator->readMemory(item.entry.rank,
                            QStringLiteral("0x%1").arg(item.entry.resolvedAddress, 0, 16),
                            m_activeLength);

  const QPointer<MemoryRankDiffCoordinator> self(this);
  QTimer::singleShot(2000, this, [self, gen, itemIndex, nativeErr]() {
    if (!self || gen != self->m_generation || itemIndex >= self->m_items.size()) return;
    auto& pending = self->m_items[itemIndex];
    if (pending.awaitingMemRead && !pending.done) {
      pending.awaitingMemRead = false;
      pending.entry.error = nativeErr.isEmpty() ? QStringLiteral("Read timed out")
                                                : nativeErr;
      pending.done = true;
      self->finishIfComplete(gen);
    }
  });
}

void MemoryRankDiffCoordinator::onBackendMemoryRead(int rankId,
                                                    const QString& /*address*/,
                                                    const QByteArray& data) {
  if (m_items.isEmpty()) return;
  const uint64_t gen = m_generation;
  for (int i = 0; i < m_items.size(); ++i) {
    auto& item = m_items[i];
    if (!item.awaitingMemRead || item.done || item.entry.rank != rankId) continue;
    item.awaitingMemRead = false;
    if (data.isEmpty()) {
      item.entry.error = QStringLiteral("Empty memory read");
    } else {
      QByteArray trimmed = data;
      if (trimmed.size() > m_activeLength) trimmed.truncate(m_activeLength);
      if (trimmed.size() < m_activeLength) {
        item.entry.error = QStringLiteral("Partial read (%1/%2)").arg(trimmed.size()).arg(m_activeLength);
      }
      item.entry.bytes = trimmed;
    }
    item.done = true;
    finishIfComplete(gen);
    break;
  }
}

void MemoryRankDiffCoordinator::finishIfComplete(uint64_t gen) {
  if (gen != m_generation || m_items.isEmpty()) return;
  for (const auto& item : m_items) {
    if (!item.done) return;
  }

  MemoryDiffBatchResult batch;
  batch.generation = gen;
  batch.scope = m_activeScope;
  batch.expression = m_activeExpr;
  batch.requestedLength = m_activeLength;
  batch.baseline = m_items[0].entry;
  batch.targets.reserve((std::max)(0, static_cast<int>(m_items.size()) - 1));
  for (int i = 1; i < m_items.size(); ++i) {
    batch.targets.append(m_items[i].entry);
  }
  emit diffCompleted(batch);
}

}  // namespace gridlock::ui
