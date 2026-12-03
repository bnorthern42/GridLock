/**
 * @file VirtualBufferModel.cpp
 * @brief Line slice manipulation, selection extraction, and O(log L) extmark storage.
 */

#include "VirtualBufferModel.hpp"

#include <algorithm>

namespace gridlock::core::plugins {

void VirtualBufferModel::setFullText(const QString& text) {
  lines = text.isEmpty() ? QStringList{QString()} : text.split(QLatin1Char('\n'));
  clampCursorAndSelection();
}

QString VirtualBufferModel::linesSlice(int32_t startZeroBased, int32_t endZeroBased) const {
  if (lines.isEmpty()) return QString();
  const int32_t n = static_cast<int32_t>(lines.size());
  const int32_t s = std::clamp(startZeroBased < 0 ? (n + startZeroBased + 1) : startZeroBased, 0, n);
  const int32_t e = (endZeroBased < 0)
                        ? std::clamp(n + endZeroBased + 1, 0, n)
                        : std::clamp(endZeroBased, 0, n);
  if (s >= e) return QString();
  QStringList slice;
  slice.reserve(e - s);
  for (int32_t i = s; i < e; ++i) slice.append(lines.at(i));
  return slice.join(QLatin1Char('\n'));
}

void VirtualBufferModel::replaceLinesSlice(int32_t startZeroBased,
                                           int32_t endZeroBased,
                                           const QStringList& replacement) {
  const int32_t n = static_cast<int32_t>(lines.size());
  const int32_t s = std::clamp(startZeroBased < 0 ? (n + startZeroBased + 1) : startZeroBased, 0, n);
  const int32_t e = (endZeroBased < 0)
                        ? std::clamp(n + endZeroBased + 1, 0, n)
                        : std::clamp(endZeroBased, s, n);
  QStringList updated;
  updated.reserve(s + replacement.size() + (n - e));
  for (int32_t i = 0; i < s; ++i) updated.append(lines.at(i));
  updated.append(replacement);
  for (int32_t i = e; i < n; ++i) updated.append(lines.at(i));
  if (updated.isEmpty()) updated.append(QString());
  lines = std::move(updated);
  clampCursorAndSelection();
}

void VirtualBufferModel::clampCursorAndSelection() {
  const uint32_t maxLine = lineCount();
  cursorLine = std::clamp(cursorLine, 1u, maxLine);
  const uint32_t maxCol = lines.isEmpty() ? 0u : static_cast<uint32_t>(lines.at(static_cast<int>(cursorLine - 1u)).size());
  cursorCol = std::min(cursorCol, maxCol);
  if (hasSelection) {
    selStartLine = std::clamp(selStartLine, 1u, maxLine);
    selEndLine = std::clamp(selEndLine, selStartLine, maxLine);
    const uint32_t maxSc = lines.isEmpty() ? 0u : static_cast<uint32_t>(lines.at(static_cast<int>(selStartLine - 1u)).size());
    const uint32_t maxEc = lines.isEmpty() ? 0u : static_cast<uint32_t>(lines.at(static_cast<int>(selEndLine - 1u)).size());
    selStartCol = std::min(selStartCol, maxSc);
    selEndCol = std::min(selEndCol, maxEc);
  }
}

QString VirtualBufferModel::selectedText() const {
  if (!hasSelection || lines.isEmpty()) return QString();
  const int sIdx = std::clamp(static_cast<int>(selStartLine) - 1, 0, static_cast<int>(lines.size()) - 1);
  const int eIdx = std::clamp(static_cast<int>(selEndLine) - 1, sIdx, static_cast<int>(lines.size()) - 1);
  if (sIdx == eIdx) {
    const QString& ln = lines.at(sIdx);
    const int sc = std::clamp(static_cast<int>(selStartCol), 0, static_cast<int>(ln.size()));
    const int ec = std::clamp(static_cast<int>(selEndCol), sc, static_cast<int>(ln.size()));
    return ln.mid(sc, ec - sc);
  }
  QStringList parts;
  parts.append(lines.at(sIdx).mid(std::min<int>(static_cast<int>(selStartCol), lines.at(sIdx).size())));
  for (int i = sIdx + 1; i < eIdx; ++i) parts.append(lines.at(i));
  parts.append(lines.at(eIdx).left(std::min<int>(static_cast<int>(selEndCol), lines.at(eIdx).size())));
  return parts.join(QLatin1Char('\n'));
}

void VirtualBufferModel::upsertExtmark(const ExtmarkRecord& rec) {
  (void)removeExtmark(rec.namespaceId, rec.extmarkId);
  extmarksByLine[std::max(1u, rec.line)].push_back(rec);
}

bool VirtualBufferModel::removeExtmark(uint32_t nsId, uint32_t extmarkId) {
  bool removedAny = false;
  for (auto it = extmarksByLine.begin(); it != extmarksByLine.end();) {
    const size_t erased = std::erase_if(it->second, [&](const ExtmarkRecord& r) {
      return r.namespaceId == nsId && r.extmarkId == extmarkId;
    });
    if (erased > 0u) removedAny = true;
    if (it->second.empty()) it = extmarksByLine.erase(it);
    else ++it;
  }
  return removedAny;
}

void VirtualBufferModel::clearNamespace(uint32_t nsId) {
  for (auto it = extmarksByLine.begin(); it != extmarksByLine.end();) {
    std::erase_if(it->second, [&](const ExtmarkRecord& r) { return r.namespaceId == nsId; });
    if (it->second.empty()) it = extmarksByLine.erase(it);
    else ++it;
  }
}

void VirtualBufferModel::purgePluginExtmarks(uint32_t pluginId) {
  if (pluginId == 0u) return;
  for (auto it = extmarksByLine.begin(); it != extmarksByLine.end();) {
    std::erase_if(it->second, [&](const ExtmarkRecord& r) { return r.ownerPluginId == pluginId; });
    if (it->second.empty()) it = extmarksByLine.erase(it);
    else ++it;
  }
}

QVector<ExtmarkRecord> VirtualBufferModel::queryRange(uint32_t startLineOneBased,
                                                      uint32_t endLineOneBased) const {
  QVector<ExtmarkRecord> out;
  if (endLineOneBased < startLineOneBased || extmarksByLine.empty()) return out;
  auto it = extmarksByLine.lower_bound(startLineOneBased);
  const auto endIt = extmarksByLine.upper_bound(endLineOneBased);
  for (; it != endIt; ++it) {
    for (const ExtmarkRecord& r : it->second) out.append(r);
  }
  return out;
}

}  // namespace gridlock::core::plugins
