/**
 * @file VirtualBufferModel.hpp
 * @brief `BufferEngine`-backed virtual/file buffer state and `AnchorStore`-tracked extmarks.
 */

#pragma once

#include "core/editor/BufferEngine.hpp"
#include "gridlock/plugin_buf_api.h"

#include <cstdint>
#include <memory>
#include <vector>

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::plugins {

/**
 * @struct ExtmarkRecord
 * @brief Host-owned extmark tracked by `AnchorStore` inside a namespaced buffer.
 */
struct ExtmarkRecord {
  uint32_t extmarkId = 0u;
  uint32_t namespaceId = 0u;
  uint32_t ownerPluginId = 0u;
  uint32_t line = 1u;
  uint32_t col = 0u;
  core::editor::AnchorId anchorId = core::editor::kInvalidAnchorId;
  core::editor::Gravity gravity = core::editor::Gravity::Right;
  QString signText;
  QString signHlToken;
  QString virtText;
  QString virtTextHlToken;
  int32_t virtTextPos = GRIDLOCK_VIRT_TEXT_EOL;
  QString lineHlToken;
};

/**
 * @class VirtualBufferModel
 * @brief Wraps either a live `SourceCodeView`-owned `BufferEngine*` or a headless `BufferEngine`,
 *        routing line slices, cursor/selection, and `AnchorStore` extmarks directly through it.
 */
class VirtualBufferModel {
 public:
  VirtualBufferModel();
  VirtualBufferModel(VirtualBufferModel&&) noexcept = default;
  VirtualBufferModel& operator=(VirtualBufferModel&&) noexcept = default;
  VirtualBufferModel(const VirtualBufferModel&) = delete;
  VirtualBufferModel& operator=(const VirtualBufferModel&) = delete;

  uint64_t bufferId = GRIDLOCK_INVALID_BUF_ID;
  uint32_t ownerPluginId = 0u;
  QString uri;
  QString title;
  uint32_t flags = GRIDLOCK_BUF_FLAG_NONE;
  bool isVirtual = false;

  std::unique_ptr<core::editor::BufferEngine> ownedEngine;
  core::editor::BufferEngine* boundEngine = nullptr;
  std::vector<ExtmarkRecord> extmarks;

  [[nodiscard]] core::editor::BufferEngine& engine() noexcept {
    return (boundEngine != nullptr) ? *boundEngine : *ownedEngine;
  }
  [[nodiscard]] const core::editor::BufferEngine& engine() const noexcept {
    return (boundEngine != nullptr) ? *boundEngine : *ownedEngine;
  }
  [[nodiscard]] bool isBound() const noexcept { return boundEngine != nullptr; }

  void bindEngine(core::editor::BufferEngine* liveEngine);
  void unbindEngine(core::editor::BufferEngine* liveEngine);

  [[nodiscard]] bool isReadOnly() const noexcept { return (flags & GRIDLOCK_BUF_FLAG_READONLY) != 0u; }
  [[nodiscard]] uint32_t lineCount() const noexcept;
  [[nodiscard]] uint64_t revision() const noexcept { return engine().revision(); }

  [[nodiscard]] QString fullText() const;
  void setFullText(const QString& text);

  [[nodiscard]] QString linesSlice(int32_t startZeroBased, int32_t endZeroBased) const;
  void replaceLinesSlice(int32_t startZeroBased, int32_t endZeroBased, const QStringList& replacement);

  void getCursor(uint32_t& outLine, uint32_t& outCol) const;
  void setCursor(uint32_t lineOneBased, uint32_t colZeroBased);
  void getSelection(uint32_t& outStartLine,
                    uint32_t& outStartCol,
                    uint32_t& outEndLine,
                    uint32_t& outEndCol,
                    QString* outText = nullptr) const;
  void setSelection(uint32_t startLine, uint32_t startCol, uint32_t endLine, uint32_t endCol);

  void upsertExtmark(ExtmarkRecord rec);
  bool removeExtmark(uint32_t nsId, uint32_t extmarkId);
  bool updateExtmarkGravity(uint32_t nsId, uint32_t extmarkId, core::editor::Gravity gravity);
  void clearNamespace(uint32_t nsId);
  void purgePluginExtmarks(uint32_t pluginId);
  [[nodiscard]] QVector<ExtmarkRecord> queryRange(uint32_t startLineOneBased,
                                                  uint32_t endLineOneBased) const;

 private:
  void resolveExtmarkPosition(ExtmarkRecord& rec) const;
  void reanchorAllExtmarks();
};

}  // namespace gridlock::core::plugins
