/**
 * @file VirtualBufferModel.cpp
 * @brief `BufferEngine`-backed line slicing, cursor/selection access, and `AnchorStore` extmarks.
 */

#include "VirtualBufferModel.hpp"

#include <algorithm>
#include <string>

namespace gridlock::core::plugins {

namespace {
[[nodiscard]] size_t lineColToByteOffset(const core::editor::BufferEngine& eng,
                                         uint32_t lineOneBased,
                                         uint32_t colZeroBased) {
  const size_t maxLn = (eng.line_count() > 0) ? (eng.line_count() - 1) : 0;
  const size_t ln = std::min(static_cast<size_t>(lineOneBased > 0 ? lineOneBased - 1 : 0), maxLn);
  const auto lr = eng.line_range(ln);
  const size_t col = std::min<size_t>(colZeroBased, lr.content_length());
  return lr.start_byte + col;
}
}  // namespace

VirtualBufferModel::VirtualBufferModel()
    : ownedEngine(std::make_unique<core::editor::BufferEngine>()) {}

void VirtualBufferModel::bindEngine(core::editor::BufferEngine* liveEngine) {
  if (liveEngine == nullptr || liveEngine == boundEngine) return;
  for (auto& rec : extmarks) {
    resolveExtmarkPosition(rec);
    if (rec.anchorId != core::editor::kInvalidAnchorId) {
      (void)engine().remove_anchor(rec.anchorId);
      rec.anchorId = core::editor::kInvalidAnchorId;
    }
  }
  if (boundEngine == nullptr && liveEngine->empty() && !ownedEngine->empty()) {
    liveEngine->load_text(ownedEngine->text());
  }
  boundEngine = liveEngine;
  reanchorAllExtmarks();
}

void VirtualBufferModel::unbindEngine(core::editor::BufferEngine* liveEngine) {
  if (boundEngine == nullptr || (liveEngine != nullptr && liveEngine != boundEngine)) return;
  for (auto& rec : extmarks) {
    resolveExtmarkPosition(rec);
    if (rec.anchorId != core::editor::kInvalidAnchorId) {
      (void)boundEngine->remove_anchor(rec.anchorId);
      rec.anchorId = core::editor::kInvalidAnchorId;
    }
  }
  ownedEngine->load_text(boundEngine->text());
  boundEngine = nullptr;
  reanchorAllExtmarks();
}

uint32_t VirtualBufferModel::lineCount() const noexcept {
  return static_cast<uint32_t>(std::max<size_t>(1, engine().line_count()));
}

QString VirtualBufferModel::fullText() const {
  const std::string utf8 = engine().text();
  return QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size()));
}

void VirtualBufferModel::setFullText(const QString& text) {
  for (auto& rec : extmarks) {
    resolveExtmarkPosition(rec);
    if (rec.anchorId != core::editor::kInvalidAnchorId) {
      (void)engine().remove_anchor(rec.anchorId);
      rec.anchorId = core::editor::kInvalidAnchorId;
    }
  }
  engine().load_text(text.toStdString());
  reanchorAllExtmarks();
}

QString VirtualBufferModel::linesSlice(int32_t startZeroBased, int32_t endZeroBased) const {
  const auto& eng = engine();
  const int32_t n = static_cast<int32_t>(eng.line_count());
  if (n <= 0) return QString();
  const int32_t s = std::clamp(startZeroBased < 0 ? (n + startZeroBased + 1) : startZeroBased, 0, n);
  const int32_t e = (endZeroBased < 0)
                        ? std::clamp(n + endZeroBased + 1, 0, n)
                        : std::clamp(endZeroBased, 0, n);
  if (s >= e) return QString();
  QStringList slice;
  slice.reserve(e - s);
  for (int32_t i = s; i < e; ++i) {
    const std::string ln = eng.line_text(static_cast<size_t>(i));
    slice.append(QString::fromUtf8(ln.data(), static_cast<qsizetype>(ln.size())));
  }
  return slice.join(QLatin1Char('\n'));
}

void VirtualBufferModel::replaceLinesSlice(int32_t startZeroBased,
                                           int32_t endZeroBased,
                                           const QStringList& replacement) {
  auto& eng = engine();
  const int32_t n = static_cast<int32_t>(eng.line_count());
  const int32_t s = std::clamp(startZeroBased < 0 ? (n + startZeroBased + 1) : startZeroBased, 0, n);
  const int32_t e = (endZeroBased < 0)
                        ? std::clamp(n + endZeroBased + 1, 0, n)
                        : std::clamp(endZeroBased, s, n);
  const std::string joined = replacement.join(QLatin1Char('\n')).toStdString();

  if (s == 0 && e == n) {
    eng.replace_range(0, eng.byte_length(), joined);
    return;
  }
  if (e < n) {
    const size_t startByte = eng.line_range(static_cast<size_t>(s)).start_byte;
    const size_t endByte = eng.line_range(static_cast<size_t>(e)).start_byte;
    if (replacement.isEmpty()) {
      eng.replace_range(startByte, endByte - startByte, "");
    } else {
      eng.replace_range(startByte, endByte - startByte, joined + "\n");
    }
    return;
  }
  if (s < n) {
    if (replacement.isEmpty()) {
      const size_t prevEnd = eng.line_range(static_cast<size_t>(s - 1)).end_byte;
      eng.replace_range(prevEnd, eng.byte_length() - prevEnd, "");
    } else {
      const size_t startByte = eng.line_range(static_cast<size_t>(s)).start_byte;
      eng.replace_range(startByte, eng.byte_length() - startByte, joined);
    }
    return;
  }
  if (!replacement.isEmpty()) {
    eng.replace_range(eng.byte_length(), 0, "\n" + joined);
  }
}

void VirtualBufferModel::getCursor(uint32_t& outLine, uint32_t& outCol) const {
  const auto& eng = engine();
  const auto pt = eng.offset_to_point(eng.selections().primary().active_byte);
  outLine = static_cast<uint32_t>(pt.line + 1);
  outCol = static_cast<uint32_t>(pt.column);
}

void VirtualBufferModel::setCursor(uint32_t lineOneBased, uint32_t colZeroBased) {
  auto& eng = engine();
  eng.set_cursor(lineColToByteOffset(eng, lineOneBased, colZeroBased));
}

void VirtualBufferModel::getSelection(uint32_t& outStartLine,
                                      uint32_t& outStartCol,
                                      uint32_t& outEndLine,
                                      uint32_t& outEndCol,
                                      QString* outText) const {
  const auto& eng = engine();
  const auto primary = eng.selections().primary();
  const auto sPt = eng.offset_to_point(primary.start_byte());
  const auto ePt = eng.offset_to_point(primary.end_byte());
  outStartLine = static_cast<uint32_t>(sPt.line + 1);
  outStartCol = static_cast<uint32_t>(sPt.column);
  outEndLine = static_cast<uint32_t>(ePt.line + 1);
  outEndCol = static_cast<uint32_t>(ePt.column);
  if (outText != nullptr) {
    if (primary.is_caret()) {
      outText->clear();
    } else {
      const std::string sub = eng.slice(primary.start_byte(), primary.end_byte() - primary.start_byte());
      *outText = QString::fromUtf8(sub.data(), static_cast<qsizetype>(sub.size()));
    }
  }
}

void VirtualBufferModel::setSelection(uint32_t startLine,
                                      uint32_t startCol,
                                      uint32_t endLine,
                                      uint32_t endCol) {
  auto& eng = engine();
  const size_t sOff = lineColToByteOffset(eng, startLine, startCol);
  const size_t eOff = lineColToByteOffset(eng, std::max(startLine, endLine), endCol);
  eng.set_selection({sOff, std::max(sOff, eOff)});
}

void VirtualBufferModel::resolveExtmarkPosition(ExtmarkRecord& rec) const {
  if (rec.anchorId == core::editor::kInvalidAnchorId) return;
  const auto& eng = engine();
  if (const auto off = eng.anchor_offset(rec.anchorId); off.has_value()) {
    const auto pt = eng.offset_to_point(*off);
    rec.line = static_cast<uint32_t>(pt.line + 1);
    rec.col = static_cast<uint32_t>(pt.column);
  }
}

void VirtualBufferModel::reanchorAllExtmarks() {
  auto& eng = engine();
  for (auto& rec : extmarks) {
    if (rec.line > 0u && static_cast<size_t>(rec.line - 1u) < eng.line_count()) {
      rec.anchorId = eng.create_anchor(lineColToByteOffset(eng, rec.line, rec.col), rec.gravity);
    } else {
      rec.anchorId = core::editor::kInvalidAnchorId;
    }
  }
}

void VirtualBufferModel::upsertExtmark(ExtmarkRecord rec) {
  (void)removeExtmark(rec.namespaceId, rec.extmarkId);
  auto& eng = engine();
  rec.line = std::max(1u, rec.line);
  if (static_cast<size_t>(rec.line - 1u) < eng.line_count()) {
    rec.anchorId = eng.create_anchor(lineColToByteOffset(eng, rec.line, rec.col), rec.gravity);
  } else {
    rec.anchorId = core::editor::kInvalidAnchorId;
  }
  extmarks.push_back(std::move(rec));
}

bool VirtualBufferModel::removeExtmark(uint32_t nsId, uint32_t extmarkId) {
  bool removedAny = false;
  auto& eng = engine();
  for (auto it = extmarks.begin(); it != extmarks.end();) {
    if (it->namespaceId == nsId && it->extmarkId == extmarkId) {
      if (it->anchorId != core::editor::kInvalidAnchorId) (void)eng.remove_anchor(it->anchorId);
      it = extmarks.erase(it);
      removedAny = true;
    } else {
      ++it;
    }
  }
  return removedAny;
}

bool VirtualBufferModel::updateExtmarkGravity(uint32_t nsId,
                                              uint32_t extmarkId,
                                              core::editor::Gravity gravity) {
  auto& eng = engine();
  for (auto& rec : extmarks) {
    if (rec.namespaceId == nsId && rec.extmarkId == extmarkId) {
      resolveExtmarkPosition(rec);
      if (rec.anchorId != core::editor::kInvalidAnchorId) (void)eng.remove_anchor(rec.anchorId);
      rec.gravity = gravity;
      rec.anchorId = eng.create_anchor(lineColToByteOffset(eng, rec.line, rec.col), gravity);
      return true;
    }
  }
  return false;
}

void VirtualBufferModel::clearNamespace(uint32_t nsId) {
  auto& eng = engine();
  for (auto it = extmarks.begin(); it != extmarks.end();) {
    if (it->namespaceId == nsId) {
      if (it->anchorId != core::editor::kInvalidAnchorId) (void)eng.remove_anchor(it->anchorId);
      it = extmarks.erase(it);
    } else {
      ++it;
    }
  }
}

void VirtualBufferModel::purgePluginExtmarks(uint32_t pluginId) {
  if (pluginId == 0u) return;
  auto& eng = engine();
  for (auto it = extmarks.begin(); it != extmarks.end();) {
    if (it->ownerPluginId == pluginId) {
      if (it->anchorId != core::editor::kInvalidAnchorId) (void)eng.remove_anchor(it->anchorId);
      it = extmarks.erase(it);
    } else {
      ++it;
    }
  }
}

QVector<ExtmarkRecord> VirtualBufferModel::queryRange(uint32_t startLineOneBased,
                                                      uint32_t endLineOneBased) const {
  QVector<ExtmarkRecord> out;
  if (endLineOneBased < startLineOneBased || extmarks.empty()) return out;
  for (ExtmarkRecord rec : extmarks) {
    resolveExtmarkPosition(rec);
    if (rec.line >= startLineOneBased && rec.line <= endLineOneBased) out.append(std::move(rec));
  }
  std::sort(out.begin(), out.end(), [](const ExtmarkRecord& a, const ExtmarkRecord& b) {
    if (a.line != b.line) return a.line < b.line;
    if (a.col != b.col) return a.col < b.col;
    return a.extmarkId < b.extmarkId;
  });
  return out;
}

}  // namespace gridlock::core::plugins
