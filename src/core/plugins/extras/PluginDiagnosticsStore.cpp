/**
 * @file PluginDiagnosticsStore.cpp
 * @brief Thread-safe `gridlock_diag_api_t` implementation backed by `AnchorStore` so plugin
 *        diagnostic spans track edits, insertions, deletions, and undo/redo automatically.
 */

#include "PluginDiagnosticsStore.hpp"

#include "../PluginHostBridge.hpp"
#include "../buffers/BufferExtensionStore.hpp"

#include <algorithm>
#include <set>

namespace gridlock::core::plugins {

namespace {
constexpr size_t kMaxDiagnosticsPerPublish = 4096u;
constexpr qsizetype kMaxDiagTextLen = 1024;

QString sanitizeDiagText(const char* raw) {
  if (!raw) return {};
  QString s = QString::fromUtf8(raw);
  s.replace(QLatin1Char('\r'), QLatin1Char(' '));
  s.replace(QLatin1Char('\n'), QLatin1Char(' '));
  if (s.size() > kMaxDiagTextLen) s = s.left(kMaxDiagTextLen - 3) + QStringLiteral("...");
  return s.trimmed();
}

PluginDiagnosticsStore* resolveDiagStore(void* hostCtx, uint32_t* outOwnerId = nullptr) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (!ctx || !ctx->bridge) return nullptr;
  if (outOwnerId) *outOwnerId = ctx->numericPluginId;
  return ctx->bridge->diagnosticsStore();
}
}  // namespace

PluginDiagnosticsStore::PluginDiagnosticsStore(BufferExtensionStore* bufferStore, QObject* parent)
    : QObject(parent), m_bufferStore(bufferStore) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_diag_api_t));
  m_vtable.set_diagnostics = &PluginDiagnosticsStore::cbSetDiagnostics;
  m_vtable.clear_diagnostics = &PluginDiagnosticsStore::cbClearDiagnostics;
}

void PluginDiagnosticsStore::releaseBucketAnchors(const DiagnosticBucket& bucket) {
  if (!m_bufferStore) return;
  for (const auto& rec : bucket.items) {
    if (rec.startAnchorId != core::editor::kInvalidAnchorId) {
      m_bufferStore->removeBufferAnchor(rec.bufferId, rec.startAnchorId);
    }
    if (rec.endAnchorId != core::editor::kInvalidAnchorId) {
      m_bufferStore->removeBufferAnchor(rec.bufferId, rec.endAnchorId);
    }
  }
}

PluginDiagnosticRecord PluginDiagnosticsStore::resolveRecord(const PluginDiagnosticRecord& rec) const {
  PluginDiagnosticRecord resolved = rec;
  if (!m_bufferStore) return resolved;
  if (rec.startAnchorId != core::editor::kInvalidAnchorId) {
    if (const auto sPos = m_bufferStore->resolveBufferAnchor(rec.bufferId, rec.startAnchorId);
        sPos.has_value()) {
      resolved.line = sPos->first;
      resolved.col = sPos->second;
    }
  }
  if (rec.endAnchorId != core::editor::kInvalidAnchorId) {
    if (const auto ePos = m_bufferStore->resolveBufferAnchor(rec.bufferId, rec.endAnchorId);
        ePos.has_value()) {
      resolved.endCol = (ePos->first == resolved.line) ? ePos->second : resolved.col;
    }
  }
  return resolved;
}

void PluginDiagnosticsStore::prepareRebindBufferAnchors(uint64_t bufId) {
  if (!m_bufferStore || bufId == GRIDLOCK_INVALID_BUF_ID) return;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto it = m_buckets.lower_bound(BucketKey{bufId, 0u});
       it != m_buckets.end() && it->first.bufferId == bufId; ++it) {
    for (auto& rec : it->second.items) {
      const PluginDiagnosticRecord resolved = resolveRecord(rec);
      rec.line = resolved.line;
      rec.col = resolved.col;
      rec.endCol = resolved.endCol;
      if (rec.startAnchorId != core::editor::kInvalidAnchorId) {
        m_bufferStore->removeBufferAnchor(bufId, rec.startAnchorId);
        rec.startAnchorId = core::editor::kInvalidAnchorId;
      }
      if (rec.endAnchorId != core::editor::kInvalidAnchorId) {
        m_bufferStore->removeBufferAnchor(bufId, rec.endAnchorId);
        rec.endAnchorId = core::editor::kInvalidAnchorId;
      }
    }
  }
}

void PluginDiagnosticsStore::rebindBufferAnchors(uint64_t bufId) {
  if (!m_bufferStore || bufId == GRIDLOCK_INVALID_BUF_ID) return;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto it = m_buckets.lower_bound(BucketKey{bufId, 0u});
       it != m_buckets.end() && it->first.bufferId == bufId; ++it) {
    for (auto& rec : it->second.items) {
      rec.startAnchorId =
          m_bufferStore->createBufferAnchor(bufId, rec.line, rec.col, core::editor::Gravity::Right);
      rec.endAnchorId = (rec.endCol > rec.col)
                            ? m_bufferStore->createBufferAnchor(bufId, rec.line, rec.endCol,
                                                                core::editor::Gravity::Left)
                            : core::editor::kInvalidAnchorId;
    }
  }
}

void PluginDiagnosticsStore::onPluginUnloading(uint32_t numericPluginId, const QString&) {
  std::set<uint64_t> affectedBuffers;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto it = m_buckets.begin(); it != m_buckets.end();) {
      if (it->second.ownerPluginId == numericPluginId) {
        releaseBucketAnchors(it->second);
        affectedBuffers.insert(it->first.bufferId);
        it = m_buckets.erase(it);
      } else {
        ++it;
      }
    }
  }
  if (!affectedBuffers.empty()) {
    for (const uint64_t bid : affectedBuffers) emit diagnosticsChanged(bid);
    emit allDiagnosticsChanged();
  }
}

void PluginDiagnosticsStore::clearAll() {
  std::set<uint64_t> affectedBuffers;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [key, bucket] : m_buckets) {
      releaseBucketAnchors(bucket);
      affectedBuffers.insert(key.bufferId);
    }
    m_buckets.clear();
  }
  if (!affectedBuffers.empty()) {
    for (const uint64_t bid : affectedBuffers) emit diagnosticsChanged(bid);
    emit allDiagnosticsChanged();
  }
}

QVector<PluginDiagnosticRecord> PluginDiagnosticsStore::diagnosticsForBuffer(uint64_t bufferId) const {
  if (bufferId == GRIDLOCK_INVALID_BUF_ID) return {};
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<PluginDiagnosticRecord> out;
  for (auto it = m_buckets.lower_bound(BucketKey{bufferId, 0u});
       it != m_buckets.end() && it->first.bufferId == bufferId; ++it) {
    for (const auto& rec : it->second.items) out.append(resolveRecord(rec));
  }
  return out;
}

QVector<PluginDiagnosticRecord> PluginDiagnosticsStore::diagnosticsForBufferLine(
    uint64_t bufferId, uint32_t lineOneBased) const {
  if (bufferId == GRIDLOCK_INVALID_BUF_ID || lineOneBased == 0u) return {};
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<PluginDiagnosticRecord> out;
  for (auto it = m_buckets.lower_bound(BucketKey{bufferId, 0u});
       it != m_buckets.end() && it->first.bufferId == bufferId; ++it) {
    for (const auto& raw : it->second.items) {
      PluginDiagnosticRecord rec = resolveRecord(raw);
      if (rec.line == lineOneBased) out.append(std::move(rec));
    }
  }
  return out;
}

QVector<PluginDiagnosticRecord> PluginDiagnosticsStore::allDiagnostics() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<PluginDiagnosticRecord> out;
  for (const auto& [_, bucket] : m_buckets) {
    for (const auto& rec : bucket.items) out.append(resolveRecord(rec));
  }
  return out;
}

GridLockStatus GRIDLOCK_CALL PluginDiagnosticsStore::cbSetDiagnostics(
    void* hostCtx,
    gridlock_buf_id_t bufId,
    uint32_t nsId,
    const gridlock_diagnostic_item_t* items,
    size_t itemCount) noexcept {
  try {
    uint32_t ownerId = 0u;
    auto* self = resolveDiagStore(hostCtx, &ownerId);
    if (!self || bufId == GRIDLOCK_INVALID_BUF_ID || (itemCount > 0u && !items)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }

    const size_t clampedCount = (std::min)(itemCount, kMaxDiagnosticsPerPublish);
    for (size_t i = 0u; i < clampedCount; ++i) {
      if (items[i].struct_size != 0u &&
          items[i].struct_size < sizeof(gridlock_diagnostic_item_t)) {
        return GRIDLOCK_ERR_ABI_MISMATCH;
      }
    }

    QVector<PluginDiagnosticRecord> parsed;
    parsed.reserve(static_cast<qsizetype>(clampedCount));
    auto rollbackParsedAnchors = [&]() noexcept {
      if (!self->m_bufferStore) return;
      for (const auto& rec : parsed) {
        if (rec.startAnchorId != core::editor::kInvalidAnchorId) {
          self->m_bufferStore->removeBufferAnchor(rec.bufferId, rec.startAnchorId);
        }
        if (rec.endAnchorId != core::editor::kInvalidAnchorId) {
          self->m_bufferStore->removeBufferAnchor(rec.bufferId, rec.endAnchorId);
        }
      }
      parsed.clear();
    };
    try {
      for (size_t i = 0u; i < clampedCount; ++i) {
        const auto& raw = items[i];
        PluginDiagnosticRecord rec;
        rec.ownerPluginId = ownerId;
        rec.bufferId = bufId;
        rec.nsId = nsId;
        rec.line = (std::max)(1u, raw.line);
        rec.col = raw.col;
        rec.endCol = raw.end_col;
        rec.severity = std::clamp<int32_t>(raw.severity, GRIDLOCK_DIAG_HINT, GRIDLOCK_DIAG_ERROR);
        rec.code = sanitizeDiagText(raw.code_utf8);
        rec.message = sanitizeDiagText(raw.message_utf8);
        if (self->m_bufferStore) {
          rec.startAnchorId = self->m_bufferStore->createBufferAnchor(
              bufId, rec.line, rec.col, core::editor::Gravity::Right);
          if (rec.endCol > rec.col) {
            rec.endAnchorId = self->m_bufferStore->createBufferAnchor(
                bufId, rec.line, rec.endCol, core::editor::Gravity::Left);
          }
        }
        parsed.append(std::move(rec));
      }
    } catch (...) {
      rollbackParsedAnchors();
      throw;
    }

    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      const BucketKey key{bufId, nsId};
      if (const auto prev = self->m_buckets.find(key); prev != self->m_buckets.end()) {
        self->releaseBucketAnchors(prev->second);
      }
      if (parsed.isEmpty()) self->m_buckets.erase(key);
      else self->m_buckets[key] = DiagnosticBucket{ownerId, std::move(parsed)};
    }
    emit self->diagnosticsChanged(bufId);
    emit self->allDiagnosticsChanged();
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
}

GridLockStatus GRIDLOCK_CALL PluginDiagnosticsStore::cbClearDiagnostics(
    void* hostCtx,
    gridlock_buf_id_t bufId,
    uint32_t nsId) noexcept {
  try {
    uint32_t ownerId = 0u;
    auto* self = resolveDiagStore(hostCtx, &ownerId);
    if (!self) return GRIDLOCK_ERR_INVALID_ARG;

    std::set<uint64_t> affectedBuffers;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      for (auto it = self->m_buckets.begin(); it != self->m_buckets.end();) {
        const bool bufMatch = (bufId == GRIDLOCK_INVALID_BUF_ID || it->first.bufferId == bufId);
        const bool nsMatch = (nsId == 0u || it->first.nsId == nsId);
        const bool ownerMatch = (ownerId == 0u || it->second.ownerPluginId == ownerId);
        if (bufMatch && nsMatch && ownerMatch) {
          self->releaseBucketAnchors(it->second);
          affectedBuffers.insert(it->first.bufferId);
          it = self->m_buckets.erase(it);
        } else {
          ++it;
        }
      }
    }
    if (!affectedBuffers.empty()) {
      for (const uint64_t bid : affectedBuffers) emit self->diagnosticsChanged(bid);
      emit self->allDiagnosticsChanged();
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
}

}  // namespace gridlock::core::plugins
