// Named command catalog shared by `KeymapTrieEngine` and
// `CommandPaletteDialog`.

#pragma once

#include "../IPluginSubsystem.hpp"
#include "gridlock/plugin_keymap_api.h"

#include <cstdint>
#include <mutex>

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

namespace gridlock::core::plugins {

// Metadata and C99 callback descriptor for a registered v2.0 plugin command.
struct RegisteredPluginCommand {
  // Numeric plugin ID that registered this command.
  uint32_t ownerPluginId = 0u;
  // String plugin identifier.
  QString pluginIdStr;
  // Human-readable plugin name displayed as palette source metadata.
  QString pluginDisplayName;
  // Unique command identifier (for example `"myplugin.inspect_mesh"`).
  QString commandId;
  // Display title shown in the Command Palette.
  QString title;
  // Optional one-line description shown in palette results.
  QString description;
  // When true, omitted from user-facing menus and palette listings while
  // remaining invokable by keymaps or scripts.
  bool hiddenFromMenu = false;
  // C99 callback executed when the command is invoked.
  gridlock_command_fn_t callback = nullptr;
  // Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
};

// Alias for `RegisteredPluginCommand`.
using PluginCommandEntry = RegisteredPluginCommand;

// Thread-safe registry of v2.0 plugin commands surfaced in
// `CommandPaletteDialog` and invoked by `KeymapTrieEngine`.
//
// `invokeCommand()` copies the callback descriptor under `m_mutex` and releases
// the lock before executing the plugin callback so commands can register or
// invoke other commands re-entrantly without deadlocking.
class CommandRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  // Constructs an empty command registry owned by `parent`.
  explicit CommandRegistry(QObject* parent = nullptr);

  // Default virtual destructor.
  ~CommandRegistry() override = default;

  // Removes all commands registered by `numericPluginId`.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  // Clears all registered commands and emits `commandsChanged()`.
  void clearAll() override;

  // Registers or replaces a plugin command described by `desc`.
  GridLockStatus registerCommand(uint32_t ownerPluginId,
                                 const QString& pluginIdStr,
                                 const gridlock_command_desc_t* desc);

  // Removes `commandId` owned by `ownerPluginId`.
  GridLockStatus unregisterCommand(uint32_t ownerPluginId, const QString& commandId);

  // Executes `commandId` with optional UTF-8 `args`, returning
  // `GRIDLOCK_ERR_NOT_FOUND` if unregistered.
  GridLockStatus invokeCommand(const QString& commandId, const QString& args = QString());

  // Alias for `invokeCommand(commandId, args)`.
  GridLockStatus executeCommand(const QString& commandId, const QString& args = QString()) {
    return invokeCommand(commandId, args);
  }

  // Updates `pluginIdStr` and `pluginDisplayName` on all commands owned by
  // `numericPluginId` after plugin descriptor metadata is finalized.
  void updatePluginIdentity(uint32_t numericPluginId,
                            const QString& pluginIdStr,
                            const QString& pluginDisplayName);

  // Returns a thread-safe snapshot of all registered plugin commands.
  QVector<RegisteredPluginCommand> commands() const;

  // Returns true when `commandId` is currently registered.
  bool hasCommand(const QString& commandId) const;

 signals:
  // Emitted whenever commands are registered, unregistered, or cleared.
  void commandsChanged();

 private:
  mutable std::mutex m_mutex;
  QVector<RegisteredPluginCommand> m_commands;
};

}  // namespace gridlock::core::plugins
