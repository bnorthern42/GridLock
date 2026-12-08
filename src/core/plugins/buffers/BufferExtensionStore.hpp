/**
 * @file BufferExtensionStore.hpp
 * @brief Implements `gridlock_buf_api_t` directly over `BufferEngine` (`PieceTable`) and `AnchorStore`.
 */

#pragma once

#include "../IPluginSubsystem.hpp"
#include "core/editor/BufferEngine.hpp"
#include "gridlock/plugin_buf_api.h"

#include <QHash>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QThread>
#include <QVector>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gridlock::core::plugins {

/**
 * @struct ExtmarkRecord
 * @brief Host-owned extmark tracked natively by `AnchorStore` in UTF-8 byte offsets.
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
  std::vector<core::editor::VirtualLine> virtLines;
};

/**
 * @class BufferExtensionStore
 * @brief Binds `gl.buf` and `gl.marks` directly to live `SourceCodeView` `BufferEngine`s (or
 *        headless `BufferEngine`s for virtual scratch buffers) using native UTF-8 byte offsets
 *        and `AnchorStore` tracking.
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
  /** @brief Returns `[startZeroBased, endZeroBased)` lines directly as UTF-8 bytes from `PieceTable`. */
  [[nodiscard]] std::string linesSliceUtf8(uint64_t bufId,
                                           int32_t startZeroBased,
                                           int32_t endZeroBased) const;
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
  void bufferEngineAboutToRebind(uint64_t bufferId);
  void bufferEngineRebound(uint64_t bufferId);

 private:
  struct BufferEntry {
    BufferEntry();
    BufferEntry(BufferEntry&&) noexcept = default;
    BufferEntry& operator=(BufferEntry&&) noexcept = default;
    BufferEntry(const BufferEntry&) = delete;
    BufferEntry& operator=(const BufferEntry&) = delete;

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
    [[nodiscard]] bool isReadOnly() const noexcept { return (flags & GRIDLOCK_BUF_FLAG_READONLY) != 0u; }
  };

  // Native UTF-8 BufferEngine / PieceTable / AnchorStore helpers (BufferExtensionStoreOps.cpp).
  static size_t lineColToByteOffset(const core::editor::BufferEngine& eng,
                                    uint32_t lineOneBased,
                                    uint32_t colZeroBased);
  static void bindEntryEngine(BufferEntry& entry, core::editor::BufferEngine* liveEngine);
  static void unbindEntryEngine(BufferEntry& entry, core::editor::BufferEngine* liveEngine);
  static void setEntryFullTextUtf8(BufferEntry& entry, const std::string& utf8);
  static std::string sliceEntryLinesUtf8(const core::editor::BufferEngine& eng,
                                         int32_t startZeroBased,
                                         int32_t endZeroBased);
  static void replaceEntryLinesUtf8(core::editor::BufferEngine& eng,
                                    int32_t startZeroBased,
                                    int32_t endZeroBased,
                                    const char* const* linesUtf8,
                                    size_t lineCount);
  static void getEntrySelectionUtf8(const core::editor::BufferEngine& eng,
                                    uint32_t& outStartLine,
                                    uint32_t& outStartCol,
                                    uint32_t& outEndLine,
                                    uint32_t& outEndCol,
                                    std::string* outUtf8 = nullptr);
  static void resolveExtmarkPosition(const core::editor::BufferEngine& eng, ExtmarkRecord& rec);
  static void reanchorEntryExtmarks(BufferEntry& entry);
  static void upsertEntryExtmark(BufferEntry& entry, ExtmarkRecord rec);
  static bool removeEntryExtmark(BufferEntry& entry, uint32_t nsId, uint32_t extmarkId);
  static bool updateEntryExtmarkGravity(BufferEntry& entry,
                                        uint32_t nsId,
                                        uint32_t extmarkId,
                                        core::editor::Gravity gravity);
  static void clearEntryNamespace(BufferEntry& entry, uint32_t nsId);
  static void purgeEntryPluginExtmarks(BufferEntry& entry, uint32_t pluginId);
  static QVector<ExtmarkRecord> queryEntryExtmarks(const BufferEntry& entry,
                                                   uint32_t startLineOneBased,
                                                   uint32_t endLineOneBased);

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
  static GridLockStatus GRIDLOCK_CALL cbSetExtmarkVirtLines(void* hostCtx,
                                                            gridlock_buf_id_t bufId,
                                                            uint32_t nsId,
                                                            uint32_t extmarkId,
                                                            const gridlock_virt_line_t* lines,
                                                            size_t lineCount) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetExtmarkVirtLines(void* hostCtx,
                                                            gridlock_buf_id_t bufId,
                                                            uint32_t nsId,
                                                            uint32_t extmarkId,
                                                            char* outJsonUtf8,
                                                            size_t cap,
                                                            size_t* outLen) noexcept;

  static QString normalizeUriOrPath(const QString& raw);

  [[nodiscard]] bool needsOwnerThreadMarshal(gridlock_buf_id_t bufId) const {
    if (QThread::currentThread() == thread()) return false;
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (bufId == GRIDLOCK_INVALID_BUF_ID) {
      for (const auto& [id, entry] : m_buffers) {
        (void)id;
        if (entry.boundEngine != nullptr) return true;
      }
      return false;
    }
    const auto it = m_buffers.find(bufId);
    return it != m_buffers.end() && it->second.boundEngine != nullptr;
  }

  template <typename Fn>
  auto runOnOwnerThreadIfBound(gridlock_buf_id_t bufId,
                               const std::atomic<bool>* shuttingDown,
                               Fn&& fn) const -> decltype(fn()) {
    using Ret = decltype(fn());
    if (shuttingDown != nullptr && shuttingDown->load(std::memory_order_acquire)) {
      if constexpr (std::is_same_v<Ret, GridLockStatus>) return GRIDLOCK_ERR_UNSUPPORTED;
      else if constexpr (std::is_void_v<Ret>) return;
      else return Ret{};
    }
    if (!needsOwnerThreadMarshal(bufId)) return fn();
    QPointer<const BufferExtensionStore> guard(this);
    if constexpr (std::is_void_v<Ret>) {
      QMetaObject::invokeMethod(
          const_cast<BufferExtensionStore*>(this),
          [&]() {
            if (!guard || (shuttingDown != nullptr && shuttingDown->load(std::memory_order_acquire))) return;
            fn();
          },
          Qt::BlockingQueuedConnection);
      return;
    } else {
      Ret out{};
      if constexpr (std::is_same_v<Ret, GridLockStatus>) out = GRIDLOCK_ERR_UNSUPPORTED;
      const bool ok = QMetaObject::invokeMethod(
          const_cast<BufferExtensionStore*>(this),
          [&]() {
            if (!guard || (shuttingDown != nullptr && shuttingDown->load(std::memory_order_acquire))) return;
            out = fn();
          },
          Qt::BlockingQueuedConnection);
      if (!ok) {
        if constexpr (std::is_same_v<Ret, GridLockStatus>) return GRIDLOCK_ERR_UNSUPPORTED;
        return Ret{};
      }
      return out;
    }
  }

  gridlock_buf_api_t m_vtable = {};
  mutable std::recursive_mutex m_mutex;
  std::atomic<uint64_t> m_applyingPluginBufId{GRIDLOCK_INVALID_BUF_ID};
  uint64_t m_nextBufferId = 1u;
  uint32_t m_nextNamespaceId = 1u;
  uint32_t m_nextExtmarkId = 1u;
  uint64_t m_activeBufferId = GRIDLOCK_INVALID_BUF_ID;
  std::unordered_map<uint64_t, BufferEntry> m_buffers;
  QHash<QString, uint64_t> m_uriToId;
  QHash<QString, uint32_t> m_namespacesByName;
};

}  // namespace gridlock::core::plugins
