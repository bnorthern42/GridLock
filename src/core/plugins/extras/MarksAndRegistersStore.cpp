/**
 * @file MarksAndRegistersStore.cpp
 * @brief Thread-safe implementation of `gridlock_marks_regs_api_t` with `AnchorStore`-tracked
 *        marks, gravity updates, and per-plugin unload reclamation.
 */

#include "MarksAndRegistersStore.hpp"

#include "../PluginHostBridge.hpp"
#include "../buffers/BufferExtensionStore.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace gridlock::core::plugins {

namespace {
MarksAndRegistersStore* resolveMarksStore(void* hostCtx, uint32_t* outOwnerId = nullptr) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  if (!ctx || !ctx->bridge) return nullptr;
  if (outOwnerId) *outOwnerId = ctx->numericPluginId;
  return ctx->bridge->marksRegsStore();
}
}  // namespace

MarksAndRegistersStore::MarksAndRegistersStore(BufferExtensionStore* bufferStore, QObject* parent)
    : QObject(parent), m_bufferStore(bufferStore) {
  m_vtable.struct_size = static_cast<uint32_t>(sizeof(gridlock_marks_regs_api_t));
  m_vtable.set_mark = &MarksAndRegistersStore::cbSetMark;
  m_vtable.get_mark = &MarksAndRegistersStore::cbGetMark;
  m_vtable.del_mark = &MarksAndRegistersStore::cbDelMark;
  m_vtable.get_register = &MarksAndRegistersStore::cbGetRegister;
  m_vtable.set_register = &MarksAndRegistersStore::cbSetRegister;
}

bool MarksAndRegistersStore::isValidMarkChar(char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
}

bool MarksAndRegistersStore::isValidRegisterChar(char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
         ch == '"' || ch == '+' || ch == '*' || ch == '_' || ch == '/' || ch == '-';
}

void MarksAndRegistersStore::onPluginUnloading(uint32_t numericPluginId, const QString&) {
  std::vector<char> removedMarks;
  std::vector<char> removedRegs;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto it = m_marks.begin(); it != m_marks.end();) {
      if (it->second.ownerPluginId == numericPluginId) {
        if (m_bufferStore && it->second.anchorId != core::editor::kInvalidAnchorId) {
          m_bufferStore->removeBufferAnchor(it->second.bufferId, it->second.anchorId);
        }
        removedMarks.push_back(it->first);
        it = m_marks.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = m_registers.begin(); it != m_registers.end();) {
      if (it->second.ownerPluginId == numericPluginId) {
        removedRegs.push_back(it->first);
        it = m_registers.erase(it);
      } else {
        ++it;
      }
    }
  }
  for (const char ch : removedMarks) emit markRemoved(ch);
  for (const char ch : removedRegs) emit registerRemoved(ch);
}

void MarksAndRegistersStore::clearAll() {
  std::vector<char> removedMarks;
  std::vector<char> removedRegs;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [ch, rec] : m_marks) {
      if (m_bufferStore && rec.anchorId != core::editor::kInvalidAnchorId) {
        m_bufferStore->removeBufferAnchor(rec.bufferId, rec.anchorId);
      }
      removedMarks.push_back(ch);
    }
    for (const auto& [ch, _] : m_registers) removedRegs.push_back(ch);
    m_marks.clear();
    m_registers.clear();
  }
  for (const char ch : removedMarks) emit markRemoved(ch);
  for (const char ch : removedRegs) emit registerRemoved(ch);
}

std::optional<PluginMarkRecord> MarksAndRegistersStore::mark(char markChar) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_marks.find(markChar);
  if (it == m_marks.end()) return std::nullopt;
  PluginMarkRecord rec = it->second;
  if (m_bufferStore && rec.anchorId != core::editor::kInvalidAnchorId) {
    if (const auto pos = m_bufferStore->resolveBufferAnchor(rec.bufferId, rec.anchorId); pos.has_value()) {
      rec.line = pos->first;
      rec.col = pos->second;
    }
  }
  return rec;
}

std::optional<QString> MarksAndRegistersStore::registerValue(char regChar) const {
  if (regChar == '_') return QString();
  std::lock_guard<std::mutex> lock(m_mutex);
  const auto it = m_registers.find(regChar);
  if (it == m_registers.end()) return std::nullopt;
  return it->second.content;
}

bool MarksAndRegistersStore::setMarkGravity(char markChar, core::editor::Gravity gravity) {
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = m_marks.find(markChar);
  if (it == m_marks.end()) return false;
  auto& rec = it->second;
  if (m_bufferStore && rec.anchorId != core::editor::kInvalidAnchorId) {
    if (const auto pos = m_bufferStore->resolveBufferAnchor(rec.bufferId, rec.anchorId); pos.has_value()) {
      rec.line = pos->first;
      rec.col = pos->second;
    }
    m_bufferStore->removeBufferAnchor(rec.bufferId, rec.anchorId);
  }
  rec.gravity = gravity;
  rec.anchorId = m_bufferStore ? m_bufferStore->createBufferAnchor(rec.bufferId, rec.line, rec.col, gravity)
                               : core::editor::kInvalidAnchorId;
  return true;
}

void MarksAndRegistersStore::prepareRebindBufferAnchors(uint64_t bufId) {
  if (!m_bufferStore || bufId == GRIDLOCK_INVALID_BUF_ID) return;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& [_, rec] : m_marks) {
    if (rec.bufferId != bufId || rec.anchorId == core::editor::kInvalidAnchorId) continue;
    if (const auto pos = m_bufferStore->resolveBufferAnchor(bufId, rec.anchorId); pos.has_value()) {
      rec.line = pos->first;
      rec.col = pos->second;
    }
    m_bufferStore->removeBufferAnchor(bufId, rec.anchorId);
    rec.anchorId = core::editor::kInvalidAnchorId;
  }
}

void MarksAndRegistersStore::rebindBufferAnchors(uint64_t bufId) {
  if (!m_bufferStore || bufId == GRIDLOCK_INVALID_BUF_ID) return;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto& [_, rec] : m_marks) {
    if (rec.bufferId != bufId) continue;
    rec.anchorId = m_bufferStore->createBufferAnchor(bufId, rec.line, rec.col, rec.gravity);
  }
}

GridLockStatus GRIDLOCK_CALL MarksAndRegistersStore::cbSetMark(void* hostCtx,
                                                               char markChar,
                                                               gridlock_buf_id_t bufId,
                                                               uint32_t line,
                                                               uint32_t col) noexcept {
  try {
    uint32_t ownerId = 0u;
    auto* self = resolveMarksStore(hostCtx, &ownerId);
    if (!self || !isValidMarkChar(markChar) || bufId == GRIDLOCK_INVALID_BUF_ID || line == 0u) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }

    QString uri;
    core::editor::AnchorId anchorId = core::editor::kInvalidAnchorId;
    if (self->m_bufferStore) {
      uri = self->m_bufferStore->uriForBuffer(bufId);
      anchorId = self->m_bufferStore->createBufferAnchor(bufId, line, col, core::editor::Gravity::Right);
    }

    PluginMarkRecord rec;
    rec.ownerPluginId = ownerId;
    rec.markChar = markChar;
    rec.bufferId = bufId;
    rec.line = line;
    rec.col = col;
    rec.anchorId = anchorId;
    rec.gravity = core::editor::Gravity::Right;
    rec.fileOrUri = uri;

    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      if (const auto prev = self->m_marks.find(markChar); prev != self->m_marks.end()) {
        if (self->m_bufferStore && prev->second.anchorId != core::editor::kInvalidAnchorId) {
          self->m_bufferStore->removeBufferAnchor(prev->second.bufferId, prev->second.anchorId);
        }
      }
      self->m_marks[markChar] = std::move(rec);
    }
    emit self->markUpdated(markChar);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
}

GridLockStatus GRIDLOCK_CALL MarksAndRegistersStore::cbGetMark(void* hostCtx,
                                                               char markChar,
                                                               gridlock_mark_info_t* outMark) noexcept {
  try {
    auto* self = resolveMarksStore(hostCtx);
    if (!self || !isValidMarkChar(markChar) || !outMark) return GRIDLOCK_ERR_INVALID_ARG;
    if (outMark->struct_size != 0u && outMark->struct_size < sizeof(gridlock_mark_info_t)) {
      return GRIDLOCK_ERR_ABI_MISMATCH;
    }

    const auto recOpt = self->mark(markChar);
    if (!recOpt.has_value()) return GRIDLOCK_ERR_NOT_FOUND;
    const PluginMarkRecord& rec = *recOpt;

    std::memset(outMark, 0, sizeof(gridlock_mark_info_t));
    outMark->struct_size = static_cast<uint32_t>(sizeof(gridlock_mark_info_t));
    outMark->mark_char = rec.markChar;
    outMark->buffer_id = rec.bufferId;
    outMark->line = rec.line;
    outMark->col = rec.col;
    if (!rec.fileOrUri.isEmpty()) {
      const QByteArray utf8 = rec.fileOrUri.toUtf8();
      std::snprintf(outMark->file_or_uri_utf8, sizeof(outMark->file_or_uri_utf8), "%s", utf8.constData());
    }
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
}

GridLockStatus GRIDLOCK_CALL MarksAndRegistersStore::cbDelMark(void* hostCtx, char markChar) noexcept {
  try {
    auto* self = resolveMarksStore(hostCtx);
    if (!self || !isValidMarkChar(markChar)) return GRIDLOCK_ERR_INVALID_ARG;
    bool erased = false;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      if (const auto it = self->m_marks.find(markChar); it != self->m_marks.end()) {
        if (self->m_bufferStore && it->second.anchorId != core::editor::kInvalidAnchorId) {
          self->m_bufferStore->removeBufferAnchor(it->second.bufferId, it->second.anchorId);
        }
        self->m_marks.erase(it);
        erased = true;
      }
    }
    if (!erased) return GRIDLOCK_ERR_NOT_FOUND;
    emit self->markRemoved(markChar);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
}

GridLockStatus GRIDLOCK_CALL MarksAndRegistersStore::cbGetRegister(void* hostCtx,
                                                                   char regChar,
                                                                   char* outUtf8,
                                                                   size_t cap,
                                                                   size_t* outLen) noexcept {
  try {
    auto* self = resolveMarksStore(hostCtx);
    if (!self || !isValidRegisterChar(regChar)) return GRIDLOCK_ERR_INVALID_ARG;
    if (outLen) *outLen = 0u;

    if (regChar == '_') {
      if (outUtf8 && cap > 0u) outUtf8[0] = '\0';
      return GRIDLOCK_OK;
    }

    QByteArray bytes;
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      const auto it = self->m_registers.find(regChar);
      if (it == self->m_registers.end()) return GRIDLOCK_ERR_NOT_FOUND;
      bytes = it->second.content.toUtf8();
    }

    const size_t fullLen = static_cast<size_t>(bytes.size());
    if (outLen) *outLen = fullLen;
    if (!outUtf8 || cap == 0u) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    const size_t copyLen = (std::min)(fullLen, cap - 1u);
    if (copyLen > 0u) std::memcpy(outUtf8, bytes.constData(), copyLen);
    outUtf8[copyLen] = '\0';
    return (cap < fullLen + 1u) ? GRIDLOCK_ERR_BUFFER_TOO_SMALL : GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
}

GridLockStatus GRIDLOCK_CALL MarksAndRegistersStore::cbSetRegister(void* hostCtx,
                                                                   char regChar,
                                                                   const char* contentUtf8) noexcept {
  try {
    uint32_t ownerId = 0u;
    auto* self = resolveMarksStore(hostCtx, &ownerId);
    if (!self || !isValidRegisterChar(regChar) || !contentUtf8) return GRIDLOCK_ERR_INVALID_ARG;
    if (regChar == '_') return GRIDLOCK_OK;

    const QString text = QString::fromUtf8(contentUtf8);
    {
      std::lock_guard<std::mutex> lock(self->m_mutex);
      self->m_registers[regChar] = RegisterEntry{ownerId, text};
    }
    emit self->registerUpdated(regChar);
    return GRIDLOCK_OK;
  } catch (...) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
}

}  // namespace gridlock::core::plugins
