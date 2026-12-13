// Implements `gridlock_marks_regs_api_t` (named registers and cross-file buffer
// marks) with automatic `IPluginSubsystem` unload cleanup.

#pragma once

#include "../IPluginSubsystem.hpp"
#include "core/editor/EditorTypes.hpp"
#include "gridlock/plugin_api.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>

#include <QObject>
#include <QString>

namespace gridlock::core::plugins {

class BufferExtensionStore;

// Persistent mark record anchored into a buffer's `AnchorStore` so line and
// column coordinates drift accurately across intervening edits.
struct PluginMarkRecord {
  // Numeric plugin ID that owns this mark.
  uint32_t ownerPluginId = 0u;
  // Single ASCII mark register key (`a`–`z`, `A`–`Z`, or `0`–`9`).
  char markChar = '\0';
  // Target buffer handle returned by `BufferExtensionStore`.
  uint64_t bufferId = GRIDLOCK_INVALID_BUF_ID;
  // Last resolved 1-based line number.
  uint32_t line = 1u;
  // Last resolved 0-based UTF-8 column offset.
  uint32_t col = 0u;
  // `AnchorStore` handle tracking live buffer edits.
  core::editor::AnchorId anchorId = core::editor::kInvalidAnchorId;
  // Anchor insertion gravity when text is inserted at the exact mark offset.
  core::editor::Gravity gravity = core::editor::Gravity::Right;
  // Cached file path or virtual URI of `bufferId`.
  QString fileOrUri;
};

// Thread-safe storage for `AnchorStore`-backed buffer marks and named Vim/Emacs
// text registers (`gridlock_marks_regs_api_t`).
//
// Coordinates with `BufferExtensionStore` around `BufferEngine` rebinds via
// `prepareRebindBufferAnchors()` and `rebindBufferAnchors()` so marks survive
// editor tab attachment and detachment without losing position.
class MarksAndRegistersStore : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  // Constructs the store wired to `bufferStore` for live anchor tracking and
  // populates the C99 `gridlock_marks_regs_api_t` vtable.
  explicit MarksAndRegistersStore(BufferExtensionStore* bufferStore, QObject* parent = nullptr);

  // Default virtual destructor.
  ~MarksAndRegistersStore() override = default;

  // Returns the immutable C99 `gridlock_marks_regs_api_t` vtable pointer.
  const gridlock_marks_regs_api_t* vtable() const noexcept { return &m_vtable; }

  // Removes marks (and their `AnchorStore` handles) and registers owned by
  // `numericPluginId`.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  // Clears all marks and registers across every plugin.
  void clearAll() override;

  // Returns the resolved `PluginMarkRecord` for `markChar`, or `std::nullopt`
  // if unset.
  std::optional<PluginMarkRecord> mark(char markChar) const;

  // Returns the UTF-8 content stored in register `regChar`, or `std::nullopt`
  // if unset.
  std::optional<QString> registerValue(char regChar) const;

  // Updates the insertion gravity of `markChar` and re-anchors it on its
  // buffer.
  bool setMarkGravity(char markChar, core::editor::Gravity gravity);

  // Snapshots resolved line/column coordinates for all marks on `bufId` before
  // its `BufferEngine` rebinds.
  void prepareRebindBufferAnchors(uint64_t bufId);

  // Re-creates `AnchorStore` handles on `bufId`'s newly bound `BufferEngine`
  // from the snapshotted coordinates.
  void rebindBufferAnchors(uint64_t bufId);

 signals:
  // Emitted when `markChar` is created or moved.
  void markUpdated(char markChar);
  // Emitted when `markChar` is deleted or purged on unload.
  void markRemoved(char markChar);
  // Emitted when register `regChar` is written.
  void registerUpdated(char regChar);
  // Emitted when register `regChar` is cleared or purged on unload.
  void registerRemoved(char regChar);

 private:
  struct RegisterEntry {
    uint32_t ownerPluginId = 0u;
    QString content;
  };

  static bool isValidMarkChar(char ch) noexcept;
  static bool isValidRegisterChar(char ch) noexcept;

  static GridLockStatus GRIDLOCK_CALL cbSetMark(void* hostCtx,
                                                char markChar,
                                                gridlock_buf_id_t bufId,
                                                uint32_t line,
                                                uint32_t col) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetMark(void* hostCtx,
                                                char markChar,
                                                gridlock_mark_info_t* outMark) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbDelMark(void* hostCtx, char markChar) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbGetRegister(void* hostCtx,
                                                    char regChar,
                                                    char* outUtf8,
                                                    size_t cap,
                                                    size_t* outLen) noexcept;
  static GridLockStatus GRIDLOCK_CALL cbSetRegister(void* hostCtx,
                                                    char regChar,
                                                    const char* contentUtf8) noexcept;

  BufferExtensionStore* m_bufferStore = nullptr;
  gridlock_marks_regs_api_t m_vtable = {};
  mutable std::mutex m_mutex;
  std::unordered_map<char, PluginMarkRecord> m_marks;
  std::unordered_map<char, RegisterEntry> m_registers;
};

}  // namespace gridlock::core::plugins
