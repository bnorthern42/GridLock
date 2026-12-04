/**
 * @file PluginDiagnosticsStore.cpp
 * @brief Thread-safe implementation of `gridlock_diag_api_t` (`set_diagnostics`, `clear_diagnostics`)
 *        with automatic per-plugin unload purging.
 */

#include "PluginDiagnosticsStore.hpp"

#include "../PluginHostBridge.hpp"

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

PluginDiagnosticsStore::PluginDiagnosticsStore(QObject* parent) : QObject(parent) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_diag_api_t));
  m_vtable.set_diagnostics = &PluginDiagnosticsStore::cbSetDiagnostics;
  m_vtable.clear_diagnostics = &PluginDiagnosticsStore::cbClearDiagnostics;
}

void PluginDiagnosticsStore::onPluginUnloading(uint32_t numericPluginId, const QString&) {
  std::set<uint64_t> affectedBuffers;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto it = m_buckets.begin(); it != m_buckets.end();) {
      if (it->second.ownerPluginId == numericPluginId) {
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
    for (const auto& [key, _] : m_buckets) affectedBuffers.insert(key.bufferId);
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
    out.append(it->second.items);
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
    for (const auto& rec : it->second.items) {
      if (rec.line == lineOneBased) out.append(rec);
    }
  }
  return out;
}

QVector<PluginDiagnosticRecord> PluginDiagnosticsStore::allDiagnostics() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<PluginDiagnosticRecord> out;
  for (const auto& [_, bucket] : m_buckets) {
    out.append(bucket.items);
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

    const size_t clampedCount = std::min(itemCount, kMaxDiagnosticsPerPublish);
    QVector<PluginDiagnosticRecord> parsed;
    parsed.reserve(static_cast<qsizetype>(clampedCount));
    for (size_t i = 0u; i < clampedCount; ++i) {
      const auto& raw = items[i];
      if (raw.struct_size != 0u && raw.struct_size < sizeof(gridlock_diagnostic_item_t)) {
        return GRIDLOCK_ERR_ABI_MISMATCH;
      }
      PluginDiagnosticRecord rec;
      rec.ownerPluginId = ownerId;
      rec.bufferId = bufId;
      rec.nsId = nsId;
      rec.line = std::max(1u, raw.line);
      rec.col = raw.col;
      rec.endCol = raw.end_col;
      rec.severity = std::clamp<int32_t>(raw.severity, GRIDLOCK_DIAG_HINT, GRIDLOCK_DIAG_ERROR);
      rec.code = sanitizeDiagText(raw.code_utf8);
      rec.message = sanitizeDiagText(raw.message_utf8);
      parsed.append(std::move(rec));
    }

    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      const BucketKey key{bufId, nsId};
      if (parsed.isEmpty()) {
        self->m_buckets.erase(key);
      } else {
        self->m_buckets[key] = DiagnosticBucket{ownerId, std::move(parsed)};
      }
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
