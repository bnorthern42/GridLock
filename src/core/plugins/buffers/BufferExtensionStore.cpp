/**
 * @file BufferExtensionStore.cpp
 * @brief Thread-safe `gridlock_buf_api_t` implementation bound directly to `BufferEngine` and `AnchorStore`.
 */

#include "BufferExtensionStore.hpp"

#include "../PluginHostBridge.hpp"
#include "../core_api/CoreApiSubSystem.hpp"
#include "../../editor/SnippetEngine.hpp"

#include <algorithm>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <utility>

namespace gridlock::core::plugins {

namespace {
BufferExtensionStore* bufStoreFromHostCtx(void* hostCtx, PluginBindingContext** outCtx = nullptr) {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (outCtx != nullptr) *outCtx = ctx;
  if (ctx == nullptr || ctx->bridge == nullptr) return nullptr;
  return ctx->bridge->bufferStore();
}

[[nodiscard]] size_t lineColToByte(const core::editor::BufferEngine& eng,
                                   uint32_t lineOneBased,
                                   uint32_t colZeroBased) {
  const size_t maxLn = (eng.line_count() > 0) ? (eng.line_count() - 1) : 0;
  const size_t ln = (std::min)(static_cast<size_t>(lineOneBased > 0 ? lineOneBased - 1 : 0), maxLn);
  const auto lr = eng.line_range(ln);
  return lr.start_byte + std::min<size_t>(colZeroBased, lr.content_length());
}
}  // namespace

BufferExtensionStore::BufferExtensionStore(QObject* parent) : QObject(parent) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_buf_api_t));
  m_vtable.open_virtual = &BufferExtensionStore::cbOpenVirtual;
  m_vtable.close_buffer = &BufferExtensionStore::cbCloseBuffer;
  m_vtable.find_buffer = &BufferExtensionStore::cbFindBuffer;
  m_vtable.get_active_buffer = &BufferExtensionStore::cbGetActiveBuffer;
  m_vtable.get_line_count = &BufferExtensionStore::cbGetLineCount;
  m_vtable.get_lines = &BufferExtensionStore::cbGetLines;
  m_vtable.set_lines = &BufferExtensionStore::cbSetLines;
  m_vtable.get_cursor = &BufferExtensionStore::cbGetCursor;
  m_vtable.set_cursor = &BufferExtensionStore::cbSetCursor;
  m_vtable.get_selection = &BufferExtensionStore::cbGetSelection;
  m_vtable.set_selection = &BufferExtensionStore::cbSetSelection;
  m_vtable.create_namespace = &BufferExtensionStore::cbCreateNamespace;
  m_vtable.set_extmark = &BufferExtensionStore::cbSetExtmark;
  m_vtable.del_extmark = &BufferExtensionStore::cbDelExtmark;
  m_vtable.clear_namespace = &BufferExtensionStore::cbClearNamespace;
  m_vtable.set_extmark_virt_lines = &BufferExtensionStore::cbSetExtmarkVirtLines;
  m_vtable.get_extmark_virt_lines = &BufferExtensionStore::cbGetExtmarkVirtLines;
  m_vtable.set_fold_state = &BufferExtensionStore::cbSetFoldState;
  m_vtable.toggle_fold_at = &BufferExtensionStore::cbToggleFoldAt;
  m_vtable.add_inlay_hint = &BufferExtensionStore::cbAddInlayHint;
  m_vtable.clear_inlay_hints = &BufferExtensionStore::cbClearInlayHints;
  m_vtable.insert_snippet = &BufferExtensionStore::cbInsertSnippet;
  m_vtable.format_buffer = &BufferExtensionStore::cbFormatBuffer;
}

QString BufferExtensionStore::normalizeUriOrPath(const QString& raw) {
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty() || trimmed.contains(QStringLiteral("://"))) return trimmed;
  const QFileInfo fi(trimmed);
  const QString canon = fi.canonicalFilePath();
  return !canon.isEmpty() ? canon : QDir::cleanPath(fi.absoluteFilePath());
}

void BufferExtensionStore::onPluginUnloading(uint32_t numericPluginId, const QString& /*pluginId*/) {
  if (numericPluginId == 0u) return;
  QVector<std::pair<uint64_t, QString>> closedVirtual;
  QVector<uint64_t> extmarkTouched;
  QVector<uint64_t> inlayTouched;
  {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    for (auto it = m_buffers.begin(); it != m_buffers.end();) {
      if (it->second.isVirtual && it->second.ownerPluginId == numericPluginId) {
        closedVirtual.append({it->first, it->second.uri});
        m_uriToId.remove(it->second.uri);
        if (m_activeBufferId == it->first) m_activeBufferId = GRIDLOCK_INVALID_BUF_ID;
        it = m_buffers.erase(it);
      } else {
        const size_t before = it->second.extmarks.size();
        purgeEntryPluginExtmarks(it->second, numericPluginId);
        if (it->second.extmarks.size() != before) extmarkTouched.append(it->first);
        const qsizetype beforeHints = it->second.inlayHints.size();
        it->second.inlayHints.removeIf([&](const PluginInlayHintRecord& h) {
          return h.ownerPluginId == numericPluginId;
        });
        if (it->second.inlayHints.size() != beforeHints) inlayTouched.append(it->first);
        ++it;
      }
    }
  }
  for (const auto& [id, uri] : closedVirtual) emit bufferClosed(id, uri);
  for (uint64_t id : extmarkTouched) emit bufferExtmarksChanged(id);
  for (uint64_t id : inlayTouched) emit bufferInlayHintsChanged(id);
}

void BufferExtensionStore::clearAll() {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  m_buffers.clear();
  m_uriToId.clear();
  m_namespacesByName.clear();
  m_activeBufferId = GRIDLOCK_INVALID_BUF_ID;
}

uint64_t BufferExtensionStore::registerOrUpdateFileBuffer(const QString& canonicalOrAbsPath,
                                                          const QString& text) {
  const QString key = normalizeUriOrPath(canonicalOrAbsPath);
  if (key.isEmpty()) return GRIDLOCK_INVALID_BUF_ID;
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  if (m_uriToId.contains(key)) {
    const uint64_t existingId = m_uriToId.value(key);
    if (auto it = m_buffers.find(existingId); it != m_buffers.end() && !it->second.isBound()) {
      setEntryFullTextUtf8(it->second, text.toStdString());
    }
    return existingId;
  }
  const uint64_t id = m_nextBufferId++;
  BufferEntry entry;
  entry.bufferId = id;
  entry.uri = key;
  entry.title = QFileInfo(key).fileName();
  entry.isVirtual = key.contains(QStringLiteral("://"));
  setEntryFullTextUtf8(entry, text.toStdString());
  m_buffers.emplace(id, std::move(entry));
  m_uriToId.insert(key, id);
  if (m_activeBufferId == GRIDLOCK_INVALID_BUF_ID) m_activeBufferId = id;
  return id;
}

void BufferExtensionStore::bindBufferEngine(uint64_t bufId, core::editor::BufferEngine* engine) {
  if (bufId == GRIDLOCK_INVALID_BUF_ID || engine == nullptr) return;
  bool willRebind = false;
  {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (auto it = m_buffers.find(bufId); it != m_buffers.end() && it->second.boundEngine != engine) {
      willRebind = true;
    }
  }
  if (!willRebind) return;
  emit bufferEngineAboutToRebind(bufId);
  bool rebound = false;
  {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (auto it = m_buffers.find(bufId); it != m_buffers.end() && it->second.boundEngine != engine) {
      bindEntryEngine(it->second, engine);
      rebound = true;
    }
  }
  if (rebound) emit bufferEngineRebound(bufId);
}

void BufferExtensionStore::unbindBufferEngine(uint64_t bufId, core::editor::BufferEngine* engine) {
  if (bufId == GRIDLOCK_INVALID_BUF_ID) return;
  bool willRebind = false;
  {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (auto it = m_buffers.find(bufId); it != m_buffers.end() && it->second.boundEngine == engine) {
      willRebind = true;
    }
  }
  if (!willRebind) return;
  emit bufferEngineAboutToRebind(bufId);
  bool rebound = false;
  {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (auto it = m_buffers.find(bufId); it != m_buffers.end() && it->second.boundEngine == engine) {
      unbindEntryEngine(it->second, engine);
      rebound = true;
    }
  }
  if (rebound) emit bufferEngineRebound(bufId);
}

bool BufferExtensionStore::isBoundToEngine(uint64_t bufId) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  return (it != m_buffers.end()) && it->second.isBound();
}

void BufferExtensionStore::syncHostBufferText(uint64_t bufId, const QString& text) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  if (auto it = m_buffers.find(bufId); it != m_buffers.end() && !it->second.isBound()) {
    setEntryFullTextUtf8(it->second, text.toStdString());
  }
}

void BufferExtensionStore::syncHostCursorAndSelection(uint64_t bufId,
                                                      uint32_t cursorLine,
                                                      uint32_t cursorCol,
                                                      bool hasSel,
                                                      uint32_t selStartLine,
                                                      uint32_t selStartCol,
                                                      uint32_t selEndLine,
                                                      uint32_t selEndCol) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  if (auto it = m_buffers.find(bufId); it != m_buffers.end() && !it->second.isBound()) {
    auto& eng = it->second.engine();
    if (hasSel) {
      const size_t sOff = lineColToByteOffset(eng, selStartLine, selStartCol);
      const size_t eOff = lineColToByteOffset(eng, (std::max)(selStartLine, selEndLine), selEndCol);
      eng.set_selection({sOff, (std::max)(sOff, eOff)});
    } else {
      eng.set_cursor(lineColToByteOffset(eng, cursorLine, cursorCol));
    }
  }
}

void BufferExtensionStore::notifyHostTabClosed(uint64_t bufId) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  if (auto it = m_buffers.find(bufId); it != m_buffers.end()) {
    if (it->second.isBound()) unbindEntryEngine(it->second, it->second.boundEngine);
    if (!it->second.isVirtual) {
      m_uriToId.remove(it->second.uri);
      if (m_activeBufferId == bufId) m_activeBufferId = GRIDLOCK_INVALID_BUF_ID;
      m_buffers.erase(it);
    }
  }
}

void BufferExtensionStore::setActiveBufferId(uint64_t bufId) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  m_activeBufferId = bufId;
}

uint64_t BufferExtensionStore::activeBufferId() const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  return m_activeBufferId;
}

uint64_t BufferExtensionStore::findBuffer(const QString& pathOrUri) const {
  const QString key = normalizeUriOrPath(pathOrUri);
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  return m_uriToId.value(key, GRIDLOCK_INVALID_BUF_ID);
}

uint32_t BufferExtensionStore::lineCount(uint64_t bufId) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  return (it != m_buffers.end())
             ? static_cast<uint32_t>(std::max<size_t>(1, it->second.engine().line_count()))
             : 0u;
}

uint64_t BufferExtensionStore::bufferRevision(uint64_t bufId) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  return (it != m_buffers.end()) ? it->second.engine().revision() : 0u;
}

QString BufferExtensionStore::fullText(uint64_t bufId) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  if (it == m_buffers.end()) return QString();
  const std::string utf8 = it->second.engine().text();
  return QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size()));
}

std::string BufferExtensionStore::linesSliceUtf8(uint64_t bufId,
                                                 int32_t startZeroBased,
                                                 int32_t endZeroBased) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  if (it == m_buffers.end()) return {};
  return sliceEntryLinesUtf8(it->second.engine(), startZeroBased, endZeroBased);
}

bool BufferExtensionStore::isVirtualBuffer(uint64_t bufId) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  return (it != m_buffers.end()) && it->second.isVirtual;
}

bool BufferExtensionStore::isReadOnlyBuffer(uint64_t bufId) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  return (it != m_buffers.end()) && it->second.isReadOnly();
}

QString BufferExtensionStore::uriForBuffer(uint64_t bufId) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  return (it != m_buffers.end()) ? it->second.uri : QString();
}

QString BufferExtensionStore::titleForBuffer(uint64_t bufId) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  return (it != m_buffers.end()) ? it->second.title : QString();
}

QVector<uint64_t> BufferExtensionStore::virtualBufferIds() const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  QVector<uint64_t> ids;
  for (const auto& [id, model] : m_buffers) {
    if (model.isVirtual) ids.append(id);
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

QVector<ExtmarkRecord> BufferExtensionStore::extmarksInRange(uint64_t bufId,
                                                             uint32_t startLineOneBased,
                                                             uint32_t endLineOneBased) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  if (it == m_buffers.end()) return {};
  return queryEntryExtmarks(it->second, startLineOneBased, endLineOneBased);
}

bool BufferExtensionStore::updateExtmarkGravity(uint64_t bufId,
                                                uint32_t nsId,
                                                uint32_t extmarkId,
                                                core::editor::Gravity gravity) {
  bool ok = false;
  {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (auto it = m_buffers.find(bufId); it != m_buffers.end()) {
      ok = updateEntryExtmarkGravity(it->second, nsId, extmarkId, gravity);
    }
  }
  if (ok) emit bufferExtmarksChanged(bufId);
  return ok;
}

core::editor::AnchorId BufferExtensionStore::createBufferAnchor(uint64_t bufId,
                                                                uint32_t lineOneBased,
                                                                uint32_t colZeroBased,
                                                                core::editor::Gravity gravity) {
  return runOnOwnerThreadIfBound(bufId, nullptr, [&]() -> core::editor::AnchorId {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    auto it = m_buffers.find(bufId);
    if (it == m_buffers.end() || lineOneBased == 0u) return core::editor::kInvalidAnchorId;
    auto& eng = it->second.engine();
    if (static_cast<size_t>(lineOneBased - 1u) >= eng.line_count()) return core::editor::kInvalidAnchorId;
    return eng.create_anchor(lineColToByte(eng, lineOneBased, colZeroBased), gravity);
  });
}

std::optional<std::pair<uint32_t, uint32_t>> BufferExtensionStore::resolveBufferAnchor(
    uint64_t bufId, core::editor::AnchorId anchorId) const {
  if (anchorId == core::editor::kInvalidAnchorId) return std::nullopt;
  return runOnOwnerThreadIfBound(bufId, nullptr, [&]() -> std::optional<std::pair<uint32_t, uint32_t>> {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    const auto it = m_buffers.find(bufId);
    if (it == m_buffers.end()) return std::nullopt;
    const auto& eng = it->second.engine();
    const auto off = eng.anchor_offset(anchorId);
    if (!off.has_value()) return std::nullopt;
    const auto pt = eng.offset_to_point(*off);
    return std::pair<uint32_t, uint32_t>{static_cast<uint32_t>(pt.line + 1), static_cast<uint32_t>(pt.column)};
  });
}

void BufferExtensionStore::removeBufferAnchor(uint64_t bufId, core::editor::AnchorId anchorId) {
  if (anchorId == core::editor::kInvalidAnchorId) return;
  runOnOwnerThreadIfBound(bufId, nullptr, [&]() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (auto it = m_buffers.find(bufId); it != m_buffers.end()) (void)it->second.engine().remove_anchor(anchorId);
  });
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbOpenVirtual(
    void* hostCtx, const char* uriUtf8, const char* titleUtf8, uint32_t flags, gridlock_buf_id_t* outBufId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || uriUtf8 == nullptr || outBufId == nullptr ||
        ctx->shuttingDown.load(std::memory_order_acquire)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    const QString uri = QString::fromUtf8(uriUtf8).trimmed();
    if (!uri.startsWith(QStringLiteral("gridlock://"))) return GRIDLOCK_ERR_INVALID_ARG;
    const QString title = (titleUtf8 && titleUtf8[0] != '\0') ? QString::fromUtf8(titleUtf8).trimmed() : uri.mid(11);
    const bool readOnly = (flags & GRIDLOCK_BUF_FLAG_READONLY) != 0u;
    const bool focusTab = true;

    uint64_t id = GRIDLOCK_INVALID_BUF_ID;
    {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      if (self->m_uriToId.contains(uri)) {
        id = self->m_uriToId.value(uri);
        auto& existing = self->m_buffers[id];
        existing.title = title;
        existing.flags = flags;
      } else {
        id = self->m_nextBufferId++;
        BufferEntry entry;
        entry.bufferId = id;
        entry.ownerPluginId = ctx->numericPluginId;
        entry.uri = uri;
        entry.title = title;
        entry.flags = flags;
        entry.isVirtual = true;
        self->m_buffers.emplace(id, std::move(entry));
        self->m_uriToId.insert(uri, id);
      }
      if (focusTab || self->m_activeBufferId == GRIDLOCK_INVALID_BUF_ID) self->m_activeBufferId = id;
    }
    *outBufId = id;
    emit self->virtualBufferOpened(id, uri, title, readOnly, focusTab);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbCloseBuffer(void* hostCtx, gridlock_buf_id_t bufId) noexcept {
  try {
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx);
    if (self == nullptr || bufId == GRIDLOCK_INVALID_BUF_ID) return GRIDLOCK_ERR_INVALID_ARG;
    QString uri;
    {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      uri = it->second.uri;
      self->m_uriToId.remove(uri);
      if (self->m_activeBufferId == bufId) self->m_activeBufferId = GRIDLOCK_INVALID_BUF_ID;
      self->m_buffers.erase(it);
    }
    emit self->bufferClosed(bufId, uri);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbFindBuffer(
    void* hostCtx, const char* pathOrUriUtf8, gridlock_buf_id_t* outBufId) noexcept {
  try {
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx);
    if (self == nullptr || pathOrUriUtf8 == nullptr || outBufId == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    const uint64_t id = self->findBuffer(QString::fromUtf8(pathOrUriUtf8));
    *outBufId = id;
    return (id != GRIDLOCK_INVALID_BUF_ID) ? GRIDLOCK_OK : GRIDLOCK_ERR_NOT_FOUND;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbGetActiveBuffer(
    void* hostCtx, gridlock_buf_id_t* outBufId) noexcept {
  try {
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx);
    if (self == nullptr || outBufId == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    *outBufId = self->activeBufferId();
    return (*outBufId != GRIDLOCK_INVALID_BUF_ID) ? GRIDLOCK_OK : GRIDLOCK_ERR_NOT_FOUND;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbGetLineCount(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t* outCount) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || outCount == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    return self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      const auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      *outCount = static_cast<uint32_t>(std::max<size_t>(1, it->second.engine().line_count()));
      return GRIDLOCK_OK;
    });
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbGetLines(
    void* hostCtx, gridlock_buf_id_t bufId, int32_t startLine, int32_t endLine,
    char* outUtf8, size_t cap, size_t* outLen) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    std::string utf8;
    const GridLockStatus st = self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      const auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      utf8 = sliceEntryLinesUtf8(it->second.engine(), startLine, endLine);
      return GRIDLOCK_OK;
    });
    if (st != GRIDLOCK_OK) return st;
    return CoreApiSubSystem::writeUtf8Output(
        QByteArray::fromRawData(utf8.data(), static_cast<qsizetype>(utf8.size())), outUtf8, cap, outLen);
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbSetLines(
    void* hostCtx, gridlock_buf_id_t bufId, int32_t startLine, int32_t endLine,
    const char* const* linesUtf8, size_t lineCount) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || (lineCount > 0u && linesUtf8 == nullptr)) return GRIDLOCK_ERR_INVALID_ARG;
    QString updatedText;
    const GridLockStatus st = self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      if (it->second.isReadOnly() && it->second.ownerPluginId != ctx->numericPluginId) return GRIDLOCK_ERR_READ_ONLY;
      struct ApplyingBufGuard {
        std::atomic<gridlock_buf_id_t>& target;
        ApplyingBufGuard(std::atomic<gridlock_buf_id_t>& t, gridlock_buf_id_t id) : target(t) { target.store(id, std::memory_order_release); }
        ~ApplyingBufGuard() { target.store(GRIDLOCK_INVALID_BUF_ID, std::memory_order_release); }
      } applyingGuard(self->m_applyingPluginBufId, bufId);
      replaceEntryLinesUtf8(it->second.engine(), startLine, endLine, linesUtf8, lineCount);
      const std::string utf8 = it->second.engine().text();
      updatedText = QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size()));
      return GRIDLOCK_OK;
    });
    if (st != GRIDLOCK_OK) return st;
    emit self->bufferLinesChanged(bufId, updatedText);
    return GRIDLOCK_OK;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbGetCursor(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t* outLine, uint32_t* outCol) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || outLine == nullptr || outCol == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    return self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      const auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      const auto& eng = it->second.engine();
      const auto pt = eng.offset_to_point(eng.selections().primary().active_byte);
      *outLine = static_cast<uint32_t>(pt.line + 1);
      *outCol = static_cast<uint32_t>(pt.column);
      return GRIDLOCK_OK;
    });
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbSetCursor(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t line, uint32_t col) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || line == 0u) return GRIDLOCK_ERR_INVALID_ARG;
    uint32_t clampedLine = line, clampedCol = col;
    const GridLockStatus st = self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      auto& eng = it->second.engine();
      eng.set_cursor(lineColToByteOffset(eng, line, col));
      const auto pt = eng.offset_to_point(eng.selections().primary().active_byte);
      clampedLine = static_cast<uint32_t>(pt.line + 1);
      clampedCol = static_cast<uint32_t>(pt.column);
      return GRIDLOCK_OK;
    });
    if (st != GRIDLOCK_OK) return st;
    emit self->bufferCursorRequested(bufId, clampedLine, clampedCol);
    return GRIDLOCK_OK;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbGetSelection(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t* outStartLine, uint32_t* outStartCol,
    uint32_t* outEndLine, uint32_t* outEndCol, char* outUtf8, size_t cap, size_t* outLen) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    std::string selUtf8;
    const GridLockStatus st = self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      const auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      uint32_t sl = 1u, sc = 0u, el = 1u, ec = 0u;
      getEntrySelectionUtf8(it->second.engine(), sl, sc, el, ec, &selUtf8);
      if (outStartLine) *outStartLine = sl;
      if (outStartCol) *outStartCol = sc;
      if (outEndLine) *outEndLine = el;
      if (outEndCol) *outEndCol = ec;
      return GRIDLOCK_OK;
    });
    if (st != GRIDLOCK_OK) return st;
    return CoreApiSubSystem::writeUtf8Output(
        QByteArray::fromRawData(selUtf8.data(), static_cast<qsizetype>(selUtf8.size())), outUtf8, cap, outLen);
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbSetSelection(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t startLine, uint32_t startCol,
    uint32_t endLine, uint32_t endCol) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || startLine == 0u || endLine < startLine) return GRIDLOCK_ERR_INVALID_ARG;
    uint32_t sl = startLine, sc = startCol, el = endLine, ec = endCol;
    const GridLockStatus st = self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      auto& eng = it->second.engine();
      const size_t sOff = lineColToByteOffset(eng, startLine, startCol);
      const size_t eOff = lineColToByteOffset(eng, (std::max)(startLine, endLine), endCol);
      eng.set_selection({sOff, (std::max)(sOff, eOff)});
      getEntrySelectionUtf8(eng, sl, sc, el, ec);
      return GRIDLOCK_OK;
    });
    if (st != GRIDLOCK_OK) return st;
    emit self->bufferSelectionRequested(bufId, sl, sc, el, ec);
    return GRIDLOCK_OK;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbCreateNamespace(
    void* hostCtx, const char* nameUtf8, uint32_t* outNsId) noexcept {
  try {
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx);
    if (self == nullptr || nameUtf8 == nullptr || outNsId == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
    const QString name = QString::fromUtf8(nameUtf8).trimmed();
    if (name.isEmpty()) return GRIDLOCK_ERR_INVALID_ARG;
    std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
    if (!self->m_namespacesByName.contains(name)) {
      self->m_namespacesByName.insert(name, self->m_nextNamespaceId++);
    }
    *outNsId = self->m_namespacesByName.value(name);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbSetExtmark(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t nsId,
    const gridlock_extmark_desc_t* desc, uint32_t* outExtmarkId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || nsId == 0u || desc == nullptr ||
        desc->struct_size < sizeof(gridlock_extmark_desc_t) || desc->line == 0u) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    ExtmarkRecord rec;
    rec.namespaceId = nsId;
    rec.ownerPluginId = ctx->numericPluginId;
    rec.line = desc->line;
    rec.col = desc->col;
    rec.signText = desc->sign_text_utf8 ? QString::fromUtf8(desc->sign_text_utf8) : QString();
    rec.signHlToken = desc->sign_hl_token_utf8 ? QString::fromUtf8(desc->sign_hl_token_utf8) : QString();
    rec.virtText = desc->virt_text_utf8 ? QString::fromUtf8(desc->virt_text_utf8) : QString();
    rec.virtTextHlToken = desc->virt_text_hl_token_utf8 ? QString::fromUtf8(desc->virt_text_hl_token_utf8) : QString();
    rec.virtTextPos = desc->virt_text_pos;
    rec.lineHlToken = desc->line_hl_token_utf8 ? QString::fromUtf8(desc->line_hl_token_utf8) : QString();

    const GridLockStatus st = self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      rec.extmarkId = (desc->id != 0u) ? desc->id : self->m_nextExtmarkId++;
      if (outExtmarkId != nullptr) *outExtmarkId = rec.extmarkId;
      upsertEntryExtmark(it->second, std::move(rec));
      return GRIDLOCK_OK;
    });
    if (st != GRIDLOCK_OK) return st;
    emit self->bufferExtmarksChanged(bufId);
    return GRIDLOCK_OK;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbDelExtmark(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t nsId, uint32_t extmarkId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || nsId == 0u || extmarkId == 0u) return GRIDLOCK_ERR_INVALID_ARG;
    bool removed = false;
    const GridLockStatus st = self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      removed = removeEntryExtmark(it->second, nsId, extmarkId);
      return removed ? GRIDLOCK_OK : GRIDLOCK_ERR_NOT_FOUND;
    });
    if (removed) emit self->bufferExtmarksChanged(bufId);
    return st;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbClearNamespace(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t nsId) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || nsId == 0u) return GRIDLOCK_ERR_INVALID_ARG;
    QVector<uint64_t> touched;
    const GridLockStatus st = self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      if (bufId == GRIDLOCK_INVALID_BUF_ID) {
        for (auto& [id, entry] : self->m_buffers) {
          clearEntryNamespace(entry, nsId);
          touched.append(id);
        }
      } else {
        auto it = self->m_buffers.find(bufId);
        if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
        clearEntryNamespace(it->second, nsId);
        touched.append(bufId);
      }
      return GRIDLOCK_OK;
    });
    if (st != GRIDLOCK_OK) return st;
    for (uint64_t id : touched) emit self->bufferExtmarksChanged(id);
    return GRIDLOCK_OK;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbSetExtmarkVirtLines(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t nsId, uint32_t extmarkId,
    const gridlock_virt_line_t* lines, size_t lineCount) noexcept {
  try {
    PluginBindingContext* ctx = nullptr;
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx, &ctx);
    if (self == nullptr || nsId == 0u || extmarkId == 0u || (lineCount > 0 && lines == nullptr)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    std::vector<core::editor::VirtualLine> converted;
    converted.reserve(lineCount);
    for (size_t i = 0; i < lineCount; ++i) {
      core::editor::VirtualLine vl;
      if (lines[i].chunk_count > 0 && lines[i].chunks == nullptr) return GRIDLOCK_ERR_INVALID_ARG;
      vl.reserve(lines[i].chunk_count);
      for (size_t c = 0; c < lines[i].chunk_count; ++c) {
        const auto& ch = lines[i].chunks[c];
        vl.push_back(core::editor::VirtualTextChunk{
            ch.text_utf8 ? std::string(ch.text_utf8) : std::string{},
            ch.hl_group_utf8 ? std::string(ch.hl_group_utf8) : std::string{},
        });
      }
      converted.push_back(std::move(vl));
    }
    const GridLockStatus st = self->runOnOwnerThreadIfBound(bufId, &ctx->shuttingDown, [&]() -> GridLockStatus {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      auto& entry = it->second;
      auto& eng = entry.engine();
      for (auto& rec : entry.extmarks) {
        if (rec.namespaceId == nsId && rec.extmarkId == extmarkId) {
          rec.virtLines = converted;
          if (rec.anchorId != core::editor::kInvalidAnchorId) {
            (void)eng.anchors().set_anchor_virtual_lines(rec.anchorId, std::move(converted));
          }
          return GRIDLOCK_OK;
        }
      }
      return GRIDLOCK_ERR_NOT_FOUND;
    });
    if (st != GRIDLOCK_OK) return st;
    emit self->bufferExtmarksChanged(bufId);
    return GRIDLOCK_OK;
  } catch (...) { return GRIDLOCK_ERR_UNSUPPORTED; }
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbGetExtmarkVirtLines(
    void* hostCtx, gridlock_buf_id_t bufId, uint32_t nsId, uint32_t extmarkId,
    char* outJsonUtf8, size_t cap, size_t* outLen) noexcept {
  try {
    BufferExtensionStore* self = bufStoreFromHostCtx(hostCtx);
    if (self == nullptr || nsId == 0u || extmarkId == 0u) return GRIDLOCK_ERR_INVALID_ARG;

    QJsonArray linesArr;
    bool found = false;
    {
      std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
      const auto it = self->m_buffers.find(bufId);
      if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      for (const auto& rec : it->second.extmarks) {
        if (rec.namespaceId == nsId && rec.extmarkId == extmarkId) {
          for (const auto& vl : rec.virtLines) {
            QJsonArray chunksArr;
            for (const auto& ch : vl) {
              QJsonObject obj;
              obj.insert(QStringLiteral("text"), QString::fromStdString(ch.text));
              obj.insert(QStringLiteral("hl"), QString::fromStdString(ch.hl_group));
              chunksArr.append(obj);
            }
            linesArr.append(chunksArr);
          }
          found = true;
          break;
        }
      }
    }
    if (!found) return GRIDLOCK_ERR_NOT_FOUND;
    const QByteArray json = QJsonDocument(linesArr).toJson(QJsonDocument::Compact);
    return CoreApiSubSystem::writeUtf8Output(json, outJsonUtf8, cap, outLen);
  } catch (...) {
    return GRIDLOCK_ERR_UNSUPPORTED;
  }
}

}  // namespace gridlock::core::plugins
