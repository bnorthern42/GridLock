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

#include <QDir>
#include <QFileInfo>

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

QString normalizeDiagFilePath(const QString& raw) {
  const QString t = raw.trimmed();
  if (t.isEmpty()) return {};
  const QFileInfo fi(t);
  if (fi.exists()) {
    const QString canon = fi.canonicalFilePath();
    if (!canon.isEmpty()) return canon;
  }
  return QDir::cleanPath(fi.isRelative() ? t : fi.absoluteFilePath());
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
  m_vtable.set_file_diagnostics = &PluginDiagnosticsStore::cbSetFileDiagnostics;
  m_vtable.clear_file_diagnostics = &PluginDiagnosticsStore::cbClearFileDiagnostics;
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
  bool fileDiagsRemoved = false;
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
    for (auto it = m_fileBuckets.begin(); it != m_fileBuckets.end();) {
      if (it->first.ownerPluginId == numericPluginId) {
        it = m_fileBuckets.erase(it);
        fileDiagsRemoved = true;
      } else {
        ++it;
      }
    }
  }
  if (!affectedBuffers.empty()) {
    for (const uint64_t bid : affectedBuffers) emit diagnosticsChanged(bid);
  }
  if (fileDiagsRemoved) {
    emit diagnosticsChanged(0u);
    emit fileDiagnosticsChanged();
  }
  if (!affectedBuffers.empty() || fileDiagsRemoved) {
    emit allDiagnosticsChanged();
  }
}

void PluginDiagnosticsStore::clearAll() {
  std::set<uint64_t> affectedBuffers;
  bool hadFileDiags = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [key, bucket] : m_buckets) {
      releaseBucketAnchors(bucket);
      affectedBuffers.insert(key.bufferId);
    }
    m_buckets.clear();
    hadFileDiags = !m_fileBuckets.empty();
    m_fileBuckets.clear();
  }
  if (!affectedBuffers.empty()) {
    for (const uint64_t bid : affectedBuffers) emit diagnosticsChanged(bid);
  }
  if (hadFileDiags) {
    emit diagnosticsChanged(0u);
    emit fileDiagnosticsChanged();
  }
  if (!affectedBuffers.empty() || hadFileDiags) {
    emit allDiagnosticsChanged();
  }
}

QVector<PluginDiagnosticRecord> PluginDiagnosticsStore::diagnosticsForBuffer(uint64_t bufferId) const {
  if (bufferId == GRIDLOCK_INVALID_BUF_ID) return {};
  const QString bufUri = m_bufferStore ? normalizeDiagFilePath(m_bufferStore->uriForBuffer(bufferId)) : QString();
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<PluginDiagnosticRecord> out;
  for (auto it = m_buckets.lower_bound(BucketKey{bufferId, 0u});
       it != m_buckets.end() && it->first.bufferId == bufferId; ++it) {
    for (const auto& rec : it->second.items) out.append(resolveRecord(rec));
  }
  if (!bufUri.isEmpty()) {
    for (const auto& [_, items] : m_fileBuckets) {
      for (const auto& f : items) {
        if (f.filePath != bufUri) continue;
        PluginDiagnosticRecord rec;
        rec.ownerPluginId = f.ownerPluginId;
        rec.bufferId = bufferId;
        rec.line = (std::max)(1u, f.line);
        rec.col = f.col;
        rec.endCol = f.endCol;
        rec.severity = f.severity;
        rec.code = f.code.isEmpty() ? f.sourceName : f.code;
        rec.message = f.message;
        out.append(std::move(rec));
      }
    }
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

QVector<PluginFileDiagnosticRecord> PluginDiagnosticsStore::allFileDiagnostics() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<PluginFileDiagnosticRecord> out;
  for (const auto& [_, items] : m_fileBuckets) {
    out.append(items);
  }
  return out;
}

QVector<PluginFileDiagnosticRecord> PluginDiagnosticsStore::fileDiagnosticsForPath(
    const QString& filePath) const {
  const QString norm = normalizeDiagFilePath(filePath);
  if (norm.isEmpty()) return {};
  std::lock_guard<std::mutex> lock(m_mutex);
  QVector<PluginFileDiagnosticRecord> out;
  for (const auto& [_, items] : m_fileBuckets) {
    for (const auto& rec : items) {
      if (rec.filePath == norm) out.append(rec);
    }
  }
  return out;
}

GridLockStatus GRIDLOCK_CALL PluginDiagnosticsStore::cbSetFileDiagnostics(
    void* hostCtx,
    const char* sourceUtf8,
    const gridlock_file_diagnostic_item_t* items,
    size_t itemCount) noexcept {
  try {
    uint32_t ownerId = 0u;
    auto* self = resolveDiagStore(hostCtx, &ownerId);
    if (!self || sourceUtf8 == nullptr || sourceUtf8[0] == '\0' ||
        (itemCount > 0u && items == nullptr)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString sourceName = sanitizeDiagText(sourceUtf8);
    if (sourceName.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

    const size_t clampedCount = (std::min)(itemCount, kMaxDiagnosticsPerPublish);
    QVector<PluginFileDiagnosticRecord> parsed;
    parsed.reserve(static_cast<qsizetype>(clampedCount));
    for (size_t i = 0u; i < clampedCount; ++i) {
      const auto& raw = items[i];
      if (raw.struct_size < sizeof(gridlock_file_diagnostic_item_t)) {
        return GRIDLOCK_ERR_ABI_MISMATCH;
      }
      if (raw.file_utf8 == nullptr || raw.file_utf8[0] == '\0' ||
          raw.message_utf8 == nullptr || raw.message_utf8[0] == '\0') {
        return GRIDLOCK_ERR_INVALID_ARG;
      }
      const QString normPath = normalizeDiagFilePath(sanitizeDiagText(raw.file_utf8));
      const QString msg = sanitizeDiagText(raw.message_utf8);
      if (normPath.isEmpty() || msg.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;

      PluginFileDiagnosticRecord rec;
      rec.ownerPluginId = ownerId;
      rec.sourceName = sourceName;
      rec.filePath = normPath;
      rec.line = (raw.line == 0u) ? 1u : raw.line;
      rec.col = (raw.col > 0u) ? (raw.col - 1u) : 0u;
      rec.endCol = (raw.end_col > 0u) ? (raw.end_col - 1u) : rec.col;
      rec.severity = std::clamp<int32_t>(raw.severity, GRIDLOCK_DIAG_HINT, GRIDLOCK_DIAG_ERROR);
      rec.rank = (raw.rank >= 0) ? raw.rank : -1;
      rec.code = sanitizeDiagText(raw.code_utf8);
      rec.message = msg;
      parsed.append(std::move(rec));
    }

    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      const FileBucketKey key{ownerId, sourceName};
      if (parsed.isEmpty()) self->m_fileBuckets.erase(key);
      else self->m_fileBuckets[key] = std::move(parsed);
    }
    emit self->diagnosticsChanged(0u);
    emit self->fileDiagnosticsChanged();
    emit self->allDiagnosticsChanged();
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
}

GridLockStatus GRIDLOCK_CALL PluginDiagnosticsStore::cbClearFileDiagnostics(
    void* hostCtx, const char* sourceUtf8) noexcept {
  try {
    uint32_t ownerId = 0u;
    auto* self = resolveDiagStore(hostCtx, &ownerId);
    if (!self) return GRIDLOCK_ERR_INVALID_ARG;
    const QString filterSource =
        (sourceUtf8 != nullptr && sourceUtf8[0] != '\0') ? sanitizeDiagText(sourceUtf8) : QString();
    bool changed = false;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      for (auto it = self->m_fileBuckets.begin(); it != self->m_fileBuckets.end();) {
        const bool ownerMatch = (ownerId == 0u || it->first.ownerPluginId == ownerId);
        const bool sourceMatch = filterSource.isEmpty() || (it->first.sourceName == filterSource);
        if (ownerMatch && sourceMatch) {
          it = self->m_fileBuckets.erase(it);
          changed = true;
        } else {
          ++it;
        }
      }
    }
    if (changed) {
      emit self->diagnosticsChanged(0u);
      emit self->fileDiagnosticsChanged();
      emit self->allDiagnosticsChanged();
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
}

}  // namespace gridlock::core::plugins
