/**
 * @file BufferExtensionStore.hpp
 * @brief Implements `gridlock_buf_api_t` directly over `BufferEngine` and `AnchorStore`.
 */

#pragma once

#include "../IPluginSubsystem.hpp"
#include "VirtualBufferModel.hpp"
#include "gridlock/plugin_buf_api.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

namespace gridlock::core::plugins {

/**
 * @class BufferExtensionStore
 * @brief Owns `VirtualBufferModel` entries bound to live `SourceCodeView` `BufferEngine`s or
 *        headless `BufferEngine`s, exposing `gridlock_buf_api_t` and shared `AnchorStore` helpers.
 */
class BufferExtensionStore : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit BufferExtensionStore(QObject* parent = nullptr);
  ~BufferExtensionStore() override = default;

  const gridlock_buf_api_t* vtable() const noexcept { return &m_vtable; }

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  uint64_t registerOrUpdateFileBuffer(const QString& canonicalOrAbsPath, const QString& text);
  void bindBufferEngine(uint64_t bufId, core::editor::BufferEngine* engine);
  void unbindBufferEngine(uint64_t bufId, core::editor::BufferEngine* engine);
  [[nodiscard]] bool isBoundToEngine(uint64_t bufId) const;
  [[nodiscard]] bool isApplyingPluginEdit(uint64_t bufId) const noexcept {
    return bufId != GRIDLOCK_INVALID_BUF_ID &&
           m_applyingPluginBufId.load(std::memory_order_acquire) == bufId;
  }

  void syncHostBufferText(uint64_t bufId, const QString& text);
  void syncHostCursorAndSelection(uint64_t bufId,
                                  uint32_t cursorLine,
                                  uint32_t cursorCol,
                                  bool hasSel,
                                  uint32_t selStartLine,
                                  uint32_t selStartCol,
                                  uint32_t selEndLine,
                                  uint32_t selEndCol);
  void notifyHostTabClosed(uint64_t bufId);
  void setActiveBufferId(uint64_t bufId);
  uint64_t activeBufferId() const;

  uint64_t findBuffer(const QString& pathOrUri) const;
  uint32_t lineCount(uint64_t bufId) const;
  uint64_t bufferRevision(uint64_t bufId) const;
  QString fullText(uint64_t bufId) const;
  bool isVirtualBuffer(uint64_t bufId) const;
  bool isReadOnlyBuffer(uint64_t bufId) const;
  QString uriForBuffer(uint64_t bufId) const;
  QString titleForBuffer(uint64_t bufId) const;
  QVector<uint64_t> virtualBufferIds() const;
  QVector<ExtmarkRecord> extmarksInRange(uint64_t bufId,
                                         uint32_t startLineOneBased,
                                         uint32_t endLineOneBased) const;
  bool updateExtmarkGravity(uint64_t bufId,
                            uint32_t nsId,
                            uint32_t extmarkId,
                            core::editor::Gravity gravity);

  // --- Shared AnchorStore helpers for MarksAndRegistersStore & PluginDiagnosticsStore ---
  core::editor::AnchorId createBufferAnchor(
      uint64_t bufId,
      uint32_t lineOneBased,
      uint32_t colZeroBased,
      core::editor::Gravity gravity = core::editor::Gravity::Right);
  std::optional<std::pair<uint32_t, uint32_t>> resolveBufferAnchor(
      uint64_t bufId,
      core::editor::AnchorId anchorId) const;
  void removeBufferAnchor(uint64_t bufId, core::editor::AnchorId anchorId);

 signals:
  void virtualBufferOpened(uint64_t bufferId,
                           const QString& uri,
                           const QString& title,
                           bool readOnly,
                           bool focusTab);
  void bufferClosed(uint64_t bufferId, const QString& uri);
  void bufferLinesChanged(uint64_t bufferId, const QString& fullText);
  void bufferCursorRequested(uint64_t bufferId, uint32_t lineOneBased, uint32_t colZeroBased);
  void bufferSelectionRequested(uint64_t bufferId,
                                uint32_t startLine,
                                uint32_t startCol,
                                uint32_t endLine,
                                uint32_t endCol);
  void bufferExtmarksChanged(uint64_t bufferId);
  void bufferEngineRebound(uint64_t bufferId);

 private:
  static GridLockStatus GRIDLOCK_CALL cbOpenVirtual(void* hostCtx,
                                                    const char* uriUtf8,
                                                    const char* titleUtf8,
                                                    uint32_t flags,
                                                    gridlock_buf_id_t* outBufId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbCloseBuffer(void* hostCtx, gridlock_buf_id_t bufId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbFindBuffer(void* hostCtx,
                                                   const char* pathOrUriUtf8,
                                                   gridlock_buf_id_t* outBufId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetActiveBuffer(void* hostCtx,
                                                        gridlock_buf_id_t* outBufId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetLineCount(void* hostCtx,
                                                     gridlock_buf_id_t bufId,
                                                     uint32_t* outCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetLines(void* hostCtx,
                                                 gridlock_buf_id_t bufId,
                                                 int32_t startLine,
                                                 int32_t endLine,
                                                 char* outUtf8,
                                                 size_t cap,
                                                 size_t* outLen) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetLines(void* hostCtx,
                                                 gridlock_buf_id_t bufId,
                                                 int32_t startLine,
                                                 int32_t endLine,
                                                 const char* const* linesUtf8,
                                                 size_t lineCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetCursor(void* hostCtx,
                                                  gridlock_buf_id_t bufId,
                                                  uint32_t* outLine,
                                                  uint32_t* outCol) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetCursor(void* hostCtx,
                                                  gridlock_buf_id_t bufId,
                                                  uint32_t line,
                                                  uint32_t col) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetSelection(void* hostCtx,
                                                     gridlock_buf_id_t bufId,
                                                     uint32_t* outStartLine,
                                                     uint32_t* outStartCol,
                                                     uint32_t* outEndLine,
                                                     uint32_t* outEndCol,
                                                     char* outUtf8,
                                                     size_t cap,
                                                     size_t* outLen) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetSelection(void* hostCtx,
                                                     gridlock_buf_id_t bufId,
                                                     uint32_t startLine,
                                                     uint32_t startCol,
                                                     uint32_t endLine,
                                                     uint32_t endCol) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbCreateNamespace(void* hostCtx,
                                                        const char* nameUtf8,
                                                        uint32_t* outNsId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetExtmark(void* hostCtx,
                                                   gridlock_buf_id_t bufId,
                                                   uint32_t nsId,
                                                   const gridlock_extmark_desc_t* desc,
                                                   uint32_t* outExtmarkId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbDelExtmark(void* hostCtx,
                                                   gridlock_buf_id_t bufId,
                                                   uint32_t nsId,
                                                   uint32_t extmarkId) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbClearNamespace(void* hostCtx,
                                                       gridlock_buf_id_t bufId,
                                                       uint32_t nsId) noexcept;

  static QString normalizeUriOrPath(const QString& raw);

  gridlock_buf_api_t m_vtable{};
  mutable std::recursive_mutex m_mutex;
  std::atomic<uint64_t> m_applyingPluginBufId{GRIDLOCK_INVALID_BUF_ID};
  uint64_t m_nextBufferId = 1u;
  uint32_t m_nextNamespaceId = 1u;
  uint32_t m_nextExtmarkId = 1u;
  uint64_t m_activeBufferId = GRIDLOCK_INVALID_BUF_ID;
  std::unordered_map<uint64_t, VirtualBufferModel> m_buffers;
  QHash<QString, uint64_t> m_uriToId;
  QHash<QString, uint32_t> m_namespacesByName;
};

}  // namespace gridlock::core::plugins
