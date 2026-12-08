/**
 * @file MarksAndRegistersStore.hpp
 * @brief Implements `gridlock_marks_regs_api_t` (named registers and cross-file buffer marks)
 *        with automatic `IPluginSubsystem` unload cleanup.
 */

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

struct PluginMarkRecord {
  uint32_t ownerPluginId = 0u;
  char markChar = '\0';
  uint64_t bufferId = GRIDLOCK_INVALID_BUF_ID;
  uint32_t line = 1u;
  uint32_t col = 0u;
  core::editor::AnchorId anchorId = core::editor::kInvalidAnchorId;
  core::editor::Gravity gravity = core::editor::Gravity::Right;
  QString fileOrUri;
};

/**
 * @class MarksAndRegistersStore
 * @brief Thread-safe storage for `AnchorStore`-backed buffer marks and named registers.
 */
class MarksAndRegistersStore : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit MarksAndRegistersStore(BufferExtensionStore* bufferStore, QObject* parent = nullptr);
  ~MarksAndRegistersStore() override = default;

  const gridlock_marks_regs_api_t* vtable() const noexcept { return &m_vtable; }

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  std::optional<PluginMarkRecord> mark(char markChar) const;
  std::optional<QString> registerValue(char regChar) const;
  bool setMarkGravity(char markChar, core::editor::Gravity gravity);
  void prepareRebindBufferAnchors(uint64_t bufId);
  void rebindBufferAnchors(uint64_t bufId);

 signals:
  void markUpdated(char markChar);
  void markRemoved(char markChar);
  void registerUpdated(char regChar);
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
