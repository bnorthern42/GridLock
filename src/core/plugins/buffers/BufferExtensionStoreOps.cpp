/**
 * @file BufferExtensionStoreOps.cpp
 * @brief Native UTF-8 `BufferEngine` (`PieceTable`) and `AnchorStore` operations for `BufferExtensionStore`.
 */

#include "BufferExtensionStore.hpp"

#include "../PluginHostBridge.hpp"

#include <algorithm>
#include <cstring>

namespace gridlock::core::plugins {

BufferExtensionStore::BufferEntry::BufferEntry()
    : ownedEngine(std::make_unique<core::editor::BufferEngine>()) {}

size_t BufferExtensionStore::lineColToByteOffset(const core::editor::BufferEngine& eng,
                                                 uint32_t lineOneBased,
                                                 uint32_t colZeroBased) {
  const size_t maxLn = (eng.line_count() > 0) ? (eng.line_count() - 1) : 0;
  const size_t ln = (std::min)(static_cast<size_t>(lineOneBased > 0 ? lineOneBased - 1 : 0), maxLn);
  const auto lr = eng.line_range(ln);
  return lr.start_byte + std::min<size_t>(colZeroBased, lr.content_length());
}

void BufferExtensionStore::bindEntryEngine(BufferEntry& entry, core::editor::BufferEngine* liveEngine) {
  if (liveEngine == nullptr || liveEngine == entry.boundEngine) return;
  for (auto& rec : entry.extmarks) {
    resolveExtmarkPosition(entry.engine(), rec);
    if (rec.anchorId != core::editor::kInvalidAnchorId) {
      (void)entry.engine().remove_anchor(rec.anchorId);
      rec.anchorId = core::editor::kInvalidAnchorId;
    }
  }
  if (entry.boundEngine == nullptr && liveEngine->empty() && !entry.ownedEngine->empty()) {
    liveEngine->load_text(entry.ownedEngine->text());
  }
  entry.boundEngine = liveEngine;
  reanchorEntryExtmarks(entry);
}

void BufferExtensionStore::unbindEntryEngine(BufferEntry& entry, core::editor::BufferEngine* liveEngine) {
  if (entry.boundEngine == nullptr || (liveEngine != nullptr && liveEngine != entry.boundEngine)) return;
  for (auto& rec : entry.extmarks) {
    resolveExtmarkPosition(*entry.boundEngine, rec);
    if (rec.anchorId != core::editor::kInvalidAnchorId) {
      (void)entry.boundEngine->remove_anchor(rec.anchorId);
      rec.anchorId = core::editor::kInvalidAnchorId;
    }
  }
  entry.ownedEngine->load_text(entry.boundEngine->text());
  entry.boundEngine = nullptr;
  reanchorEntryExtmarks(entry);
}

void BufferExtensionStore::setEntryFullTextUtf8(BufferEntry& entry, const std::string& utf8) {
  for (auto& rec : entry.extmarks) {
    resolveExtmarkPosition(entry.engine(), rec);
    if (rec.anchorId != core::editor::kInvalidAnchorId) {
      (void)entry.engine().remove_anchor(rec.anchorId);
      rec.anchorId = core::editor::kInvalidAnchorId;
    }
  }
  entry.engine().load_text(utf8);
  reanchorEntryExtmarks(entry);
}

std::string BufferExtensionStore::sliceEntryLinesUtf8(const core::editor::BufferEngine& eng,
                                                      int32_t startZeroBased,
                                                      int32_t endZeroBased) {
  const int32_t n = static_cast<int32_t>(eng.line_count());
  if (n <= 0) return {};
  const int32_t s = std::clamp(startZeroBased < 0 ? (n + startZeroBased + 1) : startZeroBased, 0, n);
  const int32_t e = (endZeroBased < 0)
                        ? std::clamp(n + endZeroBased + 1, 0, n)
                        : std::clamp(endZeroBased, 0, n);
  if (s >= e) return {};

  const size_t startByte = eng.line_range(static_cast<size_t>(s)).start_byte;
  const size_t endByte = eng.line_range(static_cast<size_t>(e - 1)).content_end_byte;
  if (endByte <= startByte) return {};
  return eng.slice(startByte, endByte - startByte);
}

void BufferExtensionStore::replaceEntryLinesUtf8(core::editor::BufferEngine& eng,
                                                 int32_t startZeroBased,
                                                 int32_t endZeroBased,
                                                 const char* const* linesUtf8,
                                                 size_t lineCount) {
  const int32_t n = static_cast<int32_t>(eng.line_count());
  const int32_t s = std::clamp(startZeroBased < 0 ? (n + startZeroBased + 1) : startZeroBased, 0, n);
  const int32_t e = (endZeroBased < 0)
                        ? std::clamp(n + endZeroBased + 1, s, n)
                        : std::clamp(endZeroBased, s, n);

  std::string joined;
  for (size_t i = 0u; i < lineCount; ++i) {
    if (i > 0u) joined.push_back('\n');
    if (linesUtf8 != nullptr && linesUtf8[i] != nullptr) {
      joined.append(linesUtf8[i]);
    }
  }

  if (s == 0 && e == n) {
    eng.replace_range(0, eng.byte_length(), joined);
    return;
  }
  if (e < n) {
    const size_t startByte = eng.line_range(static_cast<size_t>(s)).start_byte;
    const size_t endByte = eng.line_range(static_cast<size_t>(e)).start_byte;
    const size_t delLen = (endByte >= startByte) ? (endByte - startByte) : 0u;
    if (lineCount == 0u) {
      eng.replace_range(startByte, delLen, "");
    } else {
      eng.replace_range(startByte, delLen, joined + "\n");
    }
    return;
  }
  if (s < n) {
    if (lineCount == 0u) {
      const size_t prevEnd = eng.line_range(static_cast<size_t>(s - 1)).content_end_byte;
      eng.replace_range(prevEnd, eng.byte_length() - prevEnd, "");
    } else {
      const size_t startByte = eng.line_range(static_cast<size_t>(s)).start_byte;
      eng.replace_range(startByte, eng.byte_length() - startByte, joined);
    }
    return;
  }
  if (lineCount > 0u) {
    eng.replace_range(eng.byte_length(), 0, "\n" + joined);
  }
}

void BufferExtensionStore::getEntrySelectionUtf8(const core::editor::BufferEngine& eng,
                                                 uint32_t& outStartLine,
                                                 uint32_t& outStartCol,
                                                 uint32_t& outEndLine,
                                                 uint32_t& outEndCol,
                                                 std::string* outUtf8) {
  const auto primary = eng.selections().primary();
  const auto sPt = eng.offset_to_point(primary.start_byte());
  const auto ePt = eng.offset_to_point(primary.end_byte());
  outStartLine = static_cast<uint32_t>(sPt.line + 1);
  outStartCol = static_cast<uint32_t>(sPt.column);
  outEndLine = static_cast<uint32_t>(ePt.line + 1);
  outEndCol = static_cast<uint32_t>(ePt.column);
  if (outUtf8 != nullptr) {
    if (primary.is_caret()) {
      outUtf8->clear();
    } else {
      *outUtf8 = eng.slice(primary.start_byte(), primary.end_byte() - primary.start_byte());
    }
  }
}

void BufferExtensionStore::resolveExtmarkPosition(const core::editor::BufferEngine& eng,
                                                  ExtmarkRecord& rec) {
  if (rec.anchorId == core::editor::kInvalidAnchorId) return;
  if (const auto off = eng.anchor_offset(rec.anchorId); off.has_value()) {
    const auto pt = eng.offset_to_point(*off);
    rec.line = static_cast<uint32_t>(pt.line + 1);
    rec.col = static_cast<uint32_t>(pt.column);
  }
}

void BufferExtensionStore::reanchorEntryExtmarks(BufferEntry& entry) {
  auto& eng = entry.engine();
  for (auto& rec : entry.extmarks) {
    if (rec.line > 0u && static_cast<size_t>(rec.line - 1u) < eng.line_count()) {
      rec.anchorId = eng.create_anchor(
          lineColToByteOffset(eng, rec.line, rec.col), rec.gravity,
          core::editor::AnchorCategory::Extmark, rec.extmarkId);
      if (!rec.virtText.isEmpty()) {
        (void)eng.anchors().set_anchor_virtual_text(
            rec.anchorId, rec.virtText.toStdString(), rec.virtTextHlToken.toStdString());
      }
      if (!rec.virtLines.empty()) {
        (void)eng.anchors().set_anchor_virtual_lines(rec.anchorId, rec.virtLines);
      }
    } else {
      rec.anchorId = core::editor::kInvalidAnchorId;
    }
  }
}

void BufferExtensionStore::upsertEntryExtmark(BufferEntry& entry, ExtmarkRecord rec) {
  (void)removeEntryExtmark(entry, rec.namespaceId, rec.extmarkId);
  auto& eng = entry.engine();
  rec.line = (std::max)(1u, rec.line);
  if (static_cast<size_t>(rec.line - 1u) < eng.line_count()) {
    rec.anchorId = eng.create_anchor(
        lineColToByteOffset(eng, rec.line, rec.col), rec.gravity,
        core::editor::AnchorCategory::Extmark, rec.extmarkId);
    if (!rec.virtText.isEmpty()) {
      (void)eng.anchors().set_anchor_virtual_text(
          rec.anchorId, rec.virtText.toStdString(), rec.virtTextHlToken.toStdString());
    }
    if (!rec.virtLines.empty()) {
      (void)eng.anchors().set_anchor_virtual_lines(rec.anchorId, rec.virtLines);
    }
  } else {
    rec.anchorId = core::editor::kInvalidAnchorId;
  }
  entry.extmarks.push_back(std::move(rec));
}

bool BufferExtensionStore::removeEntryExtmark(BufferEntry& entry, uint32_t nsId, uint32_t extmarkId) {
  bool removedAny = false;
  auto& eng = entry.engine();
  for (auto it = entry.extmarks.begin(); it != entry.extmarks.end();) {
    if (it->namespaceId == nsId && it->extmarkId == extmarkId) {
      if (it->anchorId != core::editor::kInvalidAnchorId) (void)eng.remove_anchor(it->anchorId);
      it = entry.extmarks.erase(it);
      removedAny = true;
    } else {
      ++it;
    }
  }
  return removedAny;
}

bool BufferExtensionStore::updateEntryExtmarkGravity(BufferEntry& entry,
                                                     uint32_t nsId,
                                                     uint32_t extmarkId,
                                                     core::editor::Gravity gravity) {
  auto& eng = entry.engine();
  for (auto& rec : entry.extmarks) {
    if (rec.namespaceId == nsId && rec.extmarkId == extmarkId) {
      resolveExtmarkPosition(eng, rec);
      if (rec.anchorId != core::editor::kInvalidAnchorId) (void)eng.remove_anchor(rec.anchorId);
      rec.gravity = gravity;
      rec.anchorId = eng.create_anchor(
          lineColToByteOffset(eng, rec.line, rec.col), gravity,
          core::editor::AnchorCategory::Extmark, rec.extmarkId);
      if (!rec.virtText.isEmpty()) {
        (void)eng.anchors().set_anchor_virtual_text(
            rec.anchorId, rec.virtText.toStdString(), rec.virtTextHlToken.toStdString());
      }
      if (!rec.virtLines.empty()) {
        (void)eng.anchors().set_anchor_virtual_lines(rec.anchorId, rec.virtLines);
      }
      return true;
    }
  }
  return false;
}

void BufferExtensionStore::clearEntryNamespace(BufferEntry& entry, uint32_t nsId) {
  auto& eng = entry.engine();
  for (auto it = entry.extmarks.begin(); it != entry.extmarks.end();) {
    if (it->namespaceId == nsId) {
      if (it->anchorId != core::editor::kInvalidAnchorId) (void)eng.remove_anchor(it->anchorId);
      it = entry.extmarks.erase(it);
    } else {
      ++it;
    }
  }
}

void BufferExtensionStore::purgeEntryPluginExtmarks(BufferEntry& entry, uint32_t pluginId) {
  if (pluginId == 0u) return;
  auto& eng = entry.engine();
  for (auto it = entry.extmarks.begin(); it != entry.extmarks.end();) {
    if (it->ownerPluginId == pluginId) {
      if (it->anchorId != core::editor::kInvalidAnchorId) (void)eng.remove_anchor(it->anchorId);
      it = entry.extmarks.erase(it);
    } else {
      ++it;
    }
  }
}

QVector<ExtmarkRecord> BufferExtensionStore::queryEntryExtmarks(const BufferEntry& entry,
                                                                uint32_t startLineOneBased,
                                                                uint32_t endLineOneBased) {
  QVector<ExtmarkRecord> out;
  if (endLineOneBased < startLineOneBased || entry.extmarks.empty()) return out;
  const auto& eng = entry.engine();
  for (ExtmarkRecord rec : entry.extmarks) {
    resolveExtmarkPosition(eng, rec);
    if (rec.line >= startLineOneBased && rec.line <= endLineOneBased) out.append(std::move(rec));
  }
  std::sort(out.begin(), out.end(), [](const ExtmarkRecord& a, const ExtmarkRecord& b) {
    if (a.line != b.line) return a.line < b.line;
    if (a.col != b.col) return a.col < b.col;
    return a.extmarkId < b.extmarkId;
  });
  return out;
}

QVector<PluginInlayHintRecord> BufferExtensionStore::inlayHintsForBuffer(uint64_t bufId) const {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const auto it = m_buffers.find(bufId);
  return (it != m_buffers.end()) ? it->second.inlayHints : QVector<PluginInlayHintRecord>{};
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbSetFoldState(void* hostCtx,
                                                                  uint64_t bufId,
                                                                  uint64_t startLine,
                                                                  uint64_t endLine,
                                                                  bool folded) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  BufferExtensionStore* self = (ctx && ctx->bridge) ? ctx->bridge->bufferStore() : nullptr;
  if (!self || bufId == GRIDLOCK_INVALID_BUF_ID || startLine == 0u || endLine < startLine) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  {
    std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
    if (self->m_buffers.find(bufId) == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
  }
  emit self->foldStateRequested(bufId, startLine, endLine, folded);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbToggleFoldAt(void* hostCtx,
                                                                  uint64_t bufId,
                                                                  uint64_t line) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  BufferExtensionStore* self = (ctx && ctx->bridge) ? ctx->bridge->bufferStore() : nullptr;
  if (!self || bufId == GRIDLOCK_INVALID_BUF_ID || line == 0u) return GRIDLOCK_ERR_INVALID_ARG;
  {
    std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
    if (self->m_buffers.find(bufId) == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
  }
  emit self->foldToggleRequested(bufId, line);
  return GRIDLOCK_OK;
}

uint64_t GRIDLOCK_CALL BufferExtensionStore::cbAddInlayHint(
    void* hostCtx,
    uint64_t bufId,
    const gridlock_inlay_hint_desc_t* desc) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  BufferExtensionStore* self = (ctx && ctx->bridge) ? ctx->bridge->bufferStore() : nullptr;
  if (!self || bufId == GRIDLOCK_INVALID_BUF_ID || !desc ||
      desc->struct_size < sizeof(gridlock_inlay_hint_desc_t) ||
      desc->line_one_based == 0u || !desc->label_utf8 || desc->label_utf8[0] == '\0') {
    return 0u;
  }

  uint64_t hintId = 0u;
  {
    std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
    const auto it = self->m_buffers.find(bufId);
    if (it == self->m_buffers.end()) return 0u;
    hintId = self->m_nextInlayHintId++;
    PluginInlayHintRecord rec;
    rec.hintId = hintId;
    rec.ownerPluginId = ctx->numericPluginId;
    rec.kind = (desc->kind == GRIDLOCK_INLAY_HINT_PARAMETER) ? GRIDLOCK_INLAY_HINT_PARAMETER
                                                             : GRIDLOCK_INLAY_HINT_TYPE;
    rec.lineOneBased = desc->line_one_based;
    rec.columnZeroBased = desc->column_zero_based;
    rec.label = QString::fromUtf8(desc->label_utf8);
    rec.tooltip = desc->tooltip_utf8 ? QString::fromUtf8(desc->tooltip_utf8) : QString();
    rec.paddingLeft = (desc->padding_left != 0u);
    rec.paddingRight = (desc->padding_right != 0u);
    it->second.inlayHints.append(std::move(rec));
  }
  emit self->bufferInlayHintsChanged(bufId);
  return hintId;
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbClearInlayHints(
    void* hostCtx,
    uint64_t bufId,
    uint64_t hintIdOrZero) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  BufferExtensionStore* self = (ctx && ctx->bridge) ? ctx->bridge->bufferStore() : nullptr;
  if (!self || bufId == GRIDLOCK_INVALID_BUF_ID) return GRIDLOCK_ERR_INVALID_ARG;

  bool changed = false;
  {
    std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
    const auto it = self->m_buffers.find(bufId);
    if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
    const uint32_t ownerId = ctx->numericPluginId;
    const qsizetype before = it->second.inlayHints.size();
    it->second.inlayHints.removeIf([&](const PluginInlayHintRecord& h) {
      if (ownerId != 0u && h.ownerPluginId != ownerId) return false;
      return (hintIdOrZero == 0u) || (h.hintId == hintIdOrZero);
    });
    changed = (it->second.inlayHints.size() != before);
    if (hintIdOrZero != 0u && !changed) return GRIDLOCK_ERR_NOT_FOUND;
  }
  if (changed) emit self->bufferInlayHintsChanged(bufId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbInsertSnippet(
    void* hostCtx,
    uint64_t bufId,
    uint64_t line,
    uint64_t col,
    const char* snippetUtf8) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  BufferExtensionStore* self = (ctx && ctx->bridge) ? ctx->bridge->bufferStore() : nullptr;
  if (!self || bufId == GRIDLOCK_INVALID_BUF_ID || line == 0u || !snippetUtf8) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  {
    std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
    const auto it = self->m_buffers.find(bufId);
    if (it == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
    if (it->second.isReadOnly()) return GRIDLOCK_ERR_READ_ONLY;
  }
  emit self->snippetInsertRequested(bufId, line, col, QString::fromUtf8(snippetUtf8));
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL BufferExtensionStore::cbFormatBuffer(void* hostCtx,
                                                                  uint64_t bufId,
                                                                  uint64_t startLine,
                                                                  uint64_t endLine) noexcept {
  auto* ctx = static_cast<PluginBindingContext*>(hostCtx);
  BufferExtensionStore* self = (ctx && ctx->bridge) ? ctx->bridge->bufferStore() : nullptr;
  if (!self || bufId == GRIDLOCK_INVALID_BUF_ID) return GRIDLOCK_ERR_INVALID_ARG;
  if (endLine > 0u && startLine > endLine) return GRIDLOCK_ERR_INVALID_ARG;
  {
    std::lock_guard<std::recursive_mutex> lock(self->m_mutex);
    if (self->m_buffers.find(bufId) == self->m_buffers.end()) return GRIDLOCK_ERR_NOT_FOUND;
  }
  emit self->formatBufferRequested(bufId, startLine, endLine);
  return GRIDLOCK_OK;
}

}  // namespace gridlock::core::plugins
