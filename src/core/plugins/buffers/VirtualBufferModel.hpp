/**
 * @file VirtualBufferModel.hpp
 * @brief In-memory virtual/file buffer state and O(log L) line-keyed extmark container.
 */

#pragma once

#include "gridlock/plugin_buf_api.h"

#include <cstdint>
#include <map>
#include <vector>

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::plugins {

/**
 * @struct ExtmarkRecord
 * @brief Host-owned extmark attached to a 1-based line inside a namespaced buffer.
 */
struct ExtmarkRecord {
  uint32_t extmarkId = 0u;
  uint32_t namespaceId = 0u;
  uint32_t ownerPluginId = 0u;
  uint32_t line = 1u;
  uint32_t col = 0u;
  QString signText;
  QString signHlToken;
  QString virtText;
  QString virtTextHlToken;
  int32_t virtTextPos = GRIDLOCK_VIRT_TEXT_EOL;
  QString lineHlToken;
};

/**
 * @class VirtualBufferModel
 * @brief Stores buffer lines, cursor/selection coordinates, and `std::map<uint32_t, std::vector<ExtmarkRecord>>` extmarks.
 */
class VirtualBufferModel {
 public:
  uint64_t bufferId = GRIDLOCK_INVALID_BUF_ID;
  uint32_t ownerPluginId = 0u;
  QString uri;
  QString title;
  uint32_t flags = GRIDLOCK_BUF_FLAG_NONE;
  bool isVirtual = false;

  QStringList lines;
  uint32_t cursorLine = 1u;
  uint32_t cursorCol = 0u;
  bool hasSelection = false;
  uint32_t selStartLine = 1u;
  uint32_t selStartCol = 0u;
  uint32_t selEndLine = 1u;
  uint32_t selEndCol = 0u;

  std::map<uint32_t, std::vector<ExtmarkRecord>> extmarksByLine;

  bool isReadOnly() const noexcept { return (flags & GRIDLOCK_BUF_FLAG_READONLY) != 0u; }

  uint32_t lineCount() const noexcept {
    return lines.isEmpty() ? 1u : static_cast<uint32_t>(lines.size());
  }

  QString fullText() const { return lines.join(QLatin1Char('\n')); }
  void setFullText(const QString& text);

  QString linesSlice(int32_t startZeroBased, int32_t endZeroBased) const;
  void replaceLinesSlice(int32_t startZeroBased, int32_t endZeroBased, const QStringList& replacement);

  void clampCursorAndSelection();
  QString selectedText() const;

  void upsertExtmark(const ExtmarkRecord& rec);
  bool removeExtmark(uint32_t nsId, uint32_t extmarkId);
  void clearNamespace(uint32_t nsId);
  void purgePluginExtmarks(uint32_t pluginId);
  QVector<ExtmarkRecord> queryRange(uint32_t startLineOneBased, uint32_t endLineOneBased) const;
};

}  // namespace gridlock::core::plugins
