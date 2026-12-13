/// @file MarksAndRegistersStore.hpp
/// @brief Implements `gridlock_marks_regs_api_t` (named registers and cross-file buffer marks) with automatic `IPluginSubsystem` unload cleanup.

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

/// @brief Persistent mark record anchored into a buffer's `AnchorStore` so line and column coordinates drift accurately across intervening edits.
struct PluginMarkRecord {
  /// @brief Numeric plugin ID that owns this mark.
  uint32_t ownerPluginId = 0u;
  /// @brief Single ASCII mark register key (`a`-`z`, `A`-`Z`, or `0`-`9`).
  char markChar = '\0';
  /// @brief Target buffer handle returned by `BufferExtensionStore`.
  uint64_t bufferId = GRIDLOCK_INVALID_BUF_ID;
  /// @brief Last resolved 1-based line number.
  uint32_t line = 1u;
  /// @brief Last resolved 0-based UTF-8 column offset.
  uint32_t col = 0u;
  /// @brief `AnchorStore` handle tracking live buffer edits.
  core::editor::AnchorId anchorId = core::editor::kInvalidAnchorId;
  /// @brief Anchor insertion gravity when text is inserted at the exact mark offset.
  core::editor::Gravity gravity = core::editor::Gravity::Right;
  /// @brief Cached file path or virtual URI of `bufferId`.
  QString fileOrUri;
};

/// @brief Thread-safe storage for `AnchorStore`-backed buffer marks and named Vim/Emacs text registers (`gridlock_marks_regs_api_t`).
/// @par Buffer Rebind Coordination
/// Coordinates with `BufferExtensionStore` around `BufferEngine` rebinds via
/// `prepareRebindBufferAnchors()` and `rebindBufferAnchors()` so marks survive editor tab
/// attachment and detachment without losing position.
class MarksAndRegistersStore : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Constructs the store wired to `bufferStore` for live anchor tracking and populates the C99 `gridlock_marks_regs_api_t` vtable.
  /// @param bufferStore Buffer extension store owning `AnchorStore` instances.
  /// @param parent Optional Qt parent object.
  explicit MarksAndRegistersStore(BufferExtensionStore* bufferStore, QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~MarksAndRegistersStore() override = default;

  /// @brief Returns the immutable C99 `gridlock_marks_regs_api_t` vtable pointer.
  /// @returns Pointer to the `gridlock_marks_regs_api_t` dispatch table.
  const gridlock_marks_regs_api_t* vtable() const noexcept { return &m_vtable; }

  /// @brief Removes marks (and their `AnchorStore` handles) and registers owned by `numericPluginId`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Clears all marks and registers across every plugin.
  void clearAll() override;

  /// @brief Returns the resolved `PluginMarkRecord` for `markChar`, or `std::nullopt` if unset.
  /// @param markChar ASCII mark key (`a`-`z`, `A`-`Z`, or `0`-`9`).
  /// @returns Resolved mark record if present.
  std::optional<PluginMarkRecord> mark(char markChar) const;

  /// @brief Returns the UTF-8 content stored in register `regChar`, or `std::nullopt` if unset.
  /// @param regChar ASCII register key.
  /// @returns Stored register text if present.
  std::optional<QString> registerValue(char regChar) const;

  /// @brief Updates the insertion gravity of `markChar` and re-anchors it on its buffer.
  /// @param markChar ASCII mark key to update.
  /// @param gravity New anchor insertion gravity (`Left` or `Right`).
  /// @returns True if the mark existed and was updated.
  bool setMarkGravity(char markChar, core::editor::Gravity gravity);

  /// @brief Snapshots resolved line/column coordinates for all marks on `bufId` before its `BufferEngine` rebinds.
  /// @param bufId Target buffer handle.
  void prepareRebindBufferAnchors(uint64_t bufId);

  /// @brief Re-creates `AnchorStore` handles on `bufId`'s newly bound `BufferEngine` from the snapshotted coordinates.
  /// @param bufId Target buffer handle.
  void rebindBufferAnchors(uint64_t bufId);

 signals:
  /// @brief Emitted when `markChar` is created or moved.
  /// @param markChar Updated mark register key.
  void markUpdated(char markChar);

  /// @brief Emitted when `markChar` is deleted or purged on unload.
  /// @param markChar Removed mark register key.
  void markRemoved(char markChar);

  /// @brief Emitted when register `regChar` is written.
  /// @param regChar Updated register key.
  void registerUpdated(char regChar);

  /// @brief Emitted when register `regChar` is cleared or purged on unload.
  /// @param regChar Cleared register key.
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
