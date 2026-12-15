/// @file BufferExtensionStore.hpp
/// @brief Implements `gridlock_buf_api_t` directly over `BufferEngine` (`PieceTable`) and `AnchorStore`.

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

/// @brief Host-owned extmark tracked natively by `AnchorStore` in UTF-8 byte offsets.
struct ExtmarkRecord {
  /// @brief Unique extmark ID within `namespaceId` and buffer.
  uint32_t extmarkId = 0u;
  /// @brief Namespace ID returned by `buf->create_namespace`.
  uint32_t namespaceId = 0u;
  /// @brief Numeric plugin ID that created this extmark (used for unload cleanup).
  uint32_t ownerPluginId = 0u;
  /// @brief Resolved 1-based line number refreshed from `anchorId`.
  uint32_t line = 1u;
  /// @brief Resolved 0-based UTF-8 column offset refreshed from `anchorId`.
  uint32_t col = 0u;
  /// @brief Underlying `AnchorStore` handle that drifts automatically across edits.
  core::editor::AnchorId anchorId = core::editor::kInvalidAnchorId;
  /// @brief Insertion gravity controlling anchor movement on edits at the exact offset.
  core::editor::Gravity gravity = core::editor::Gravity::Right;
  /// @brief Optional gutter sign glyph text (up to 2 cells).
  QString signText;
  /// @brief Semantic highlight token for `signText`.
  QString signHlToken;
  /// @brief Optional inline virtual text rendered at `virtTextPos`.
  QString virtText;
  /// @brief Semantic highlight token for `virtText`.
  QString virtTextHlToken;
  /// @brief Virtual text placement (`GRIDLOCK_VIRT_TEXT_EOL`, `OVERLAY`, or `INLINE`).
  int32_t virtTextPos = GRIDLOCK_VIRT_TEXT_EOL;
  /// @brief Optional full-line background highlight token.
  QString lineHlToken;
  /// @brief Optional multi-line virtual text blocks anchored above or below `line`.
  std::vector<core::editor::VirtualLine> virtLines;
};

/// @brief Plugin-contributed inline inlay hint pill stored per buffer and tagged by owning plugin.
struct PluginInlayHintRecord {
  uint64_t hintId = 0u;
  uint32_t ownerPluginId = 0u;
  uint32_t kind = GRIDLOCK_INLAY_HINT_TYPE;
  uint64_t lineOneBased = 1u;
  uint64_t columnZeroBased = 0u;
  QString label;
  QString tooltip;
  bool paddingLeft = false;
  bool paddingRight = false;
};

/// @brief Binds `gridlock_buf_api_t` (`gl.buf` and `gl.marks`) directly to live `SourceCodeView` `BufferEngine` instances or headless scratch engines using native UTF-8 byte offsets and `AnchorStore` tracking.
/// @par Thread Marshaling & Feedback Guard
/// Calls originating off the store's owning Qt thread on buffers bound to a live `BufferEngine` are
/// marshaled via `Qt::BlockingQueuedConnection` inside `runOnOwnerThreadIfBound()`, with
/// `shuttingDown` checks to avoid deadlocks during plugin teardown. `m_applyingPluginBufId` prevents
/// feedback loops when plugin text mutations emit host `BufferEngine` change notifications.
class BufferExtensionStore : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Constructs the store and initializes the C99 `gridlock_buf_api_t` vtable.
  /// @param parent Optional Qt parent object.
  explicit BufferExtensionStore(QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~BufferExtensionStore() override = default;

  /// @brief Returns the immutable C99 `gridlock_buf_api_t` vtable pointer.
  /// @returns Pointer to the `gridlock_buf_api_t` dispatch table.
  const gridlock_buf_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Closes virtual buffers and purges extmarks owned by `numericPluginId`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Removes all registered buffers, namespaces, and extmarks.
  void clearAll() override;

  /// @brief Registers `canonicalOrAbsPath` as a host file buffer (or refreshes its unbound fallback text) and returns its stable `gridlock_buf_id_t`.
  /// @param canonicalOrAbsPath Normalized file path or virtual URI.
  /// @param text Initial or refreshed buffer content.
  /// @returns Stable buffer handle identifier.
  uint64_t registerOrUpdateFileBuffer(const QString& canonicalOrAbsPath, const QString& text);

  /// @brief Attaches a live `SourceCodeView` `BufferEngine` to `bufId` and re-anchors existing extmarks onto its `AnchorStore`.
  /// @param bufId Target buffer handle.
  /// @param engine Live `BufferEngine` owned by the editor tab.
  void bindBufferEngine(uint64_t bufId, core::editor::BufferEngine* engine);

  /// @brief Detaches `engine` from `bufId`, snapshotting text back into the owned fallback engine if it matches the currently bound pointer.
  /// @param bufId Target buffer handle.
  /// @param engine Previously bound `BufferEngine` pointer.
  void unbindBufferEngine(uint64_t bufId, core::editor::BufferEngine* engine);

  /// @brief Returns true when `bufId` is currently attached to a live `BufferEngine`.
  /// @param bufId Target buffer handle.
  /// @returns True if bound to a live editor engine.
  [[nodiscard]] bool isBoundToEngine(uint64_t bufId) const;

  /// @brief Returns true while the store is applying a plugin-initiated edit to `bufId` so editor change observers can avoid re-broadcasting redundant syncs.
  /// @param bufId Target buffer handle.
  /// @returns True during a plugin-originated mutation on `bufId`.
  [[nodiscard]] bool isApplyingPluginEdit(uint64_t bufId) const noexcept {
    return bufId != GRIDLOCK_INVALID_BUF_ID &&
           m_applyingPluginBufId.load(std::memory_order_acquire) == bufId;
  }

  /// @brief Synchronizes host-side `text` into an unbound buffer entry.
  /// @param bufId Target buffer handle.
  /// @param text Full updated buffer text.
  void syncHostBufferText(uint64_t bufId, const QString& text);

  /// @brief Synchronizes host cursor and selection coordinates for an unbound buffer.
  /// @param bufId Target buffer handle.
  /// @param cursorLine 1-based cursor line.
  /// @param cursorCol 0-based UTF-8 cursor column.
  /// @param hasSel True if a selection is active.
  /// @param selStartLine 1-based selection start line.
  /// @param selStartCol 0-based selection start column.
  /// @param selEndLine 1-based selection end line.
  /// @param selEndCol 0-based selection end column.
  void syncHostCursorAndSelection(uint64_t bufId,
                                  uint32_t cursorLine,
                                  uint32_t cursorCol,
                                  bool hasSel,
                                  uint32_t selStartLine,
                                  uint32_t selStartCol,
                                  uint32_t selEndLine,
                                  uint32_t selEndCol);

  /// @brief Notifies the store that the host closed the tab backed by `bufId`.
  /// @param bufId Target buffer handle.
  void notifyHostTabClosed(uint64_t bufId);

  /// @brief Updates the currently focused editor buffer ID returned by `buf->get_active_buffer`.
  /// @param bufId Active buffer handle (`GRIDLOCK_INVALID_BUF_ID` if none).
  void setActiveBufferId(uint64_t bufId);

  /// @brief Returns the active editor buffer ID, or `GRIDLOCK_INVALID_BUF_ID` if none.
  /// @returns Active buffer handle.
  uint64_t activeBufferId() const;

  /// @brief Looks up a buffer ID by normalized filesystem path or virtual URI.
  /// @param pathOrUri Filesystem path or virtual URI.
  /// @returns Matching buffer handle or `GRIDLOCK_INVALID_BUF_ID`.
  uint64_t findBuffer(const QString& pathOrUri) const;

  /// @brief Returns the 1-based line count of `bufId`, or `0` if unknown.
  /// @param bufId Target buffer handle.
  /// @returns Total line count.
  uint32_t lineCount(uint64_t bufId) const;

  /// @brief Returns the monotonic document revision counter of `bufId`.
  /// @param bufId Target buffer handle.
  /// @returns Revision counter.
  uint64_t bufferRevision(uint64_t bufId) const;

  /// @brief Returns the full decoded text of `bufId` as a `QString`.
  /// @param bufId Target buffer handle.
  /// @returns Full document text.
  QString fullText(uint64_t bufId) const;

  /// @brief Returns `[startZeroBased, endZeroBased)` lines directly as UTF-8 bytes from `PieceTable` (`endZeroBased == -1` slices to EOF).
  /// @param bufId Target buffer handle.
  /// @param startZeroBased Inclusive 0-based start line index.
  /// @param endZeroBased Exclusive 0-based end line index (`-1` for EOF).
  /// @returns Newline-joined UTF-8 slice.
  [[nodiscard]] std::string linesSliceUtf8(uint64_t bufId,
                                           int32_t startZeroBased,
                                           int32_t endZeroBased) const;

  /// @brief Returns true when `bufId` is a plugin-created virtual scratch buffer.
  /// @param bufId Target buffer handle.
  /// @returns True if virtual.
  bool isVirtualBuffer(uint64_t bufId) const;

  /// @brief Returns true when `bufId` carries `GRIDLOCK_BUF_FLAG_READONLY`.
  /// @param bufId Target buffer handle.
  /// @returns True if read-only.
  bool isReadOnlyBuffer(uint64_t bufId) const;

  /// @brief Returns the normalized path or virtual URI for `bufId`.
  /// @param bufId Target buffer handle.
  /// @returns Path or virtual URI string.
  QString uriForBuffer(uint64_t bufId) const;

  /// @brief Returns the display tab title for `bufId`.
  /// @param bufId Target buffer handle.
  /// @returns Display title string.
  QString titleForBuffer(uint64_t bufId) const;

  /// @brief Returns the IDs of all open virtual buffers.
  /// @returns Vector of virtual buffer handles.
  QVector<uint64_t> virtualBufferIds() const;

  /// @brief Returns all extmarks on `bufId` whose resolved 1-based line falls within `[startLineOneBased, endLineOneBased]`.
  /// @param bufId Target buffer handle.
  /// @param startLineOneBased Inclusive 1-based start line.
  /// @param endLineOneBased Inclusive 1-based end line.
  /// @returns Resolved extmark records in range.
  QVector<ExtmarkRecord> extmarksInRange(uint64_t bufId,
                                         uint32_t startLineOneBased,
                                         uint32_t endLineOneBased) const;

  /// @brief Updates the insertion gravity of an existing extmark and re-registers its underlying `AnchorStore` handle.
  /// @param bufId Target buffer handle.
  /// @param nsId Extmark namespace ID.
  /// @param extmarkId Extmark identifier.
  /// @param gravity New insertion gravity.
  /// @returns True if the extmark was found and updated.
  bool updateExtmarkGravity(uint64_t bufId,
                            uint32_t nsId,
                            uint32_t extmarkId,
                            core::editor::Gravity gravity);

  /// @brief Creates a tracked `AnchorStore` anchor on `bufId` at 1-based `lineOneBased` and 0-based UTF-8 `colZeroBased` for sibling subsystems.
  /// @param bufId Target buffer handle.
  /// @param lineOneBased 1-based line number.
  /// @param colZeroBased 0-based UTF-8 column offset.
  /// @param gravity Anchor insertion gravity.
  /// @returns Created `AnchorId` or `kInvalidAnchorId` on failure.
  core::editor::AnchorId createBufferAnchor(
      uint64_t bufId,
      uint32_t lineOneBased,
      uint32_t colZeroBased,
      core::editor::Gravity gravity = core::editor::Gravity::Right);

  /// @brief Resolves `anchorId` on `bufId` to `(1-based line, 0-based UTF-8 column)`, or `std::nullopt` if the buffer or anchor no longer exists.
  /// @param bufId Target buffer handle.
  /// @param anchorId Anchor handle returned by `createBufferAnchor()`.
  /// @returns Resolved `(line, col)` pair if valid.
  std::optional<std::pair<uint32_t, uint32_t>> resolveBufferAnchor(
      uint64_t bufId,
      core::editor::AnchorId anchorId) const;

  /// @brief Removes a previously created anchor from `bufId`'s `AnchorStore`.
  /// @param bufId Target buffer handle.
  /// @param anchorId Anchor handle to release.
  void removeBufferAnchor(uint64_t bufId, core::editor::AnchorId anchorId);

  /// @brief Returns all plugin-contributed inlay hints currently attached to `bufId`.
  [[nodiscard]] QVector<PluginInlayHintRecord> inlayHintsForBuffer(uint64_t bufId) const;

 signals:
  /// @brief Emitted when a plugin opens a new virtual buffer tab.
  void virtualBufferOpened(uint64_t bufferId,
                           const QString& uri,
                           const QString& title,
                           bool readOnly,
                           bool focusTab);
  /// @brief Emitted when a buffer is closed through `buf->close_buffer`.
  void bufferClosed(uint64_t bufferId, const QString& uri);
  /// @brief Emitted when a plugin mutates lines on an unbound buffer.
  void bufferLinesChanged(uint64_t bufferId, const QString& fullText);
  /// @brief Emitted when a plugin requests moving the host cursor on `bufferId`.
  void bufferCursorRequested(uint64_t bufferId, uint32_t lineOneBased, uint32_t colZeroBased);
  /// @brief Emitted when a plugin requests setting the host selection range on `bufferId`.
  void bufferSelectionRequested(uint64_t bufferId,
                                uint32_t startLine,
                                uint32_t startCol,
                                uint32_t endLine,
                                uint32_t endCol);
  /// @brief Emitted whenever extmarks or virtual lines change on `bufferId`.
  void bufferExtmarksChanged(uint64_t bufferId);
  /// @brief Emitted whenever plugin inlay hints change on `bufferId`.
  void bufferInlayHintsChanged(uint64_t bufferId);
  /// @brief Emitted when a plugin requests folding or unfolding a 1-based line range.
  void foldStateRequested(uint64_t bufferId, uint64_t startLine, uint64_t endLine, bool folded);
  /// @brief Emitted when a plugin requests toggling the enclosing fold at a 1-based line.
  void foldToggleRequested(uint64_t bufferId, uint64_t lineOneBased);
  /// @brief Emitted when a plugin requests inserting/expanding a snippet template.
  void snippetInsertRequested(uint64_t bufferId, uint64_t lineOneBased, uint64_t colZeroBased, const QString& snippet);
  /// @brief Emitted when a plugin requests formatting a 1-based line range (`0, 0` = whole buffer).
  void formatBufferRequested(uint64_t bufferId, uint64_t startLine, uint64_t endLine);
  /// @brief Emitted immediately before `bufferId` switches its bound `BufferEngine`.
  void bufferEngineAboutToRebind(uint64_t bufferId);
  /// @brief Emitted after `bufferId` binds or unbinds its `BufferEngine`.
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
    QVector<PluginInlayHintRecord> inlayHints;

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
  static GridLockStatus GRIDLOCK_CALL cbSetFoldState(void* hostCtx,
                                                     uint64_t bufId,
                                                     uint64_t startLine,
                                                     uint64_t endLine,
                                                     bool folded) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbToggleFoldAt(void* hostCtx,
                                                     uint64_t bufId,
                                                     uint64_t line) noexcept;
  static uint64_t GRIDLOCK_CALL cbAddInlayHint(void* hostCtx,
                                               uint64_t bufId,
                                               const gridlock_inlay_hint_desc_t* desc) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbClearInlayHints(void* hostCtx,
                                                        uint64_t bufId,
                                                        uint64_t hintIdOrZero) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbInsertSnippet(void* hostCtx,
                                                      uint64_t bufId,
                                                      uint64_t line,
                                                      uint64_t col,
                                                      const char* snippetUtf8) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbFormatBuffer(void* hostCtx,
                                                     uint64_t bufId,
                                                     uint64_t startLine,
                                                     uint64_t endLine) noexcept;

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
  uint64_t m_nextInlayHintId = 1u;
  uint32_t m_nextNamespaceId = 1u;
  uint32_t m_nextExtmarkId = 1u;
  uint64_t m_activeBufferId = GRIDLOCK_INVALID_BUF_ID;
  std::unordered_map<uint64_t, BufferEntry> m_buffers;
  QHash<QString, uint64_t> m_uriToId;
  QHash<QString, uint32_t> m_namespacesByName;
};

}  // namespace gridlock::core::plugins
