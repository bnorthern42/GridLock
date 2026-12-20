/// @file CommandRegistry.hpp
/// @brief Named command catalog shared by `KeymapTrieEngine` and `CommandPaletteDialog`.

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

/// @brief Metadata and C99 callback descriptor for a registered v2.0 plugin command.
struct RegisteredPluginCommand {
  /// @brief Numeric plugin ID that registered this command.
  uint32_t ownerPluginId = 0u;
  /// @brief String plugin identifier.
  QString pluginIdStr;
  /// @brief Human-readable plugin name displayed as palette source metadata.
  QString pluginDisplayName;
  /// @brief Unique command identifier (for example `"myplugin.inspect_mesh"`).
  QString commandId;
  /// @brief Display title shown in the Command Palette.
  QString title;
  /// @brief Optional one-line description shown in palette results.
  QString description;
  /// @brief Optional target menu path (for example `"VCS"`, `"Tools"`, `"VCS/Custom"`); empty defaults to `Tools -> Plugins`.
  QString menuPath;
  /// @brief Optional Font Awesome 7 / QtAwesome glyph codepoint (`0` = default host icon).
  uint32_t faIconCode = 0u;
  /// @brief When true, renders as a horizontal separator bar (`QMenu::addSeparator()`) in the target menu.
  bool isSeparator = false;
  /// @brief When true, omitted from user-facing menus and palette listings while remaining invokable by keymaps or scripts.
  bool hiddenFromMenu = false;
  /// @brief C99 callback executed when the command is invoked.
  gridlock_command_fn_t callback = nullptr;
  /// @brief Opaque plugin-owned context pointer forwarded to `callback`.
  void* pluginCtx = nullptr;
};

/// @brief Alias for `RegisteredPluginCommand`.
using PluginCommandEntry = RegisteredPluginCommand;

/// @brief Thread-safe registry of v2.0 plugin commands surfaced in `CommandPaletteDialog` and invoked by `KeymapTrieEngine`.
/// @par Re-Entrancy
/// `invokeCommand()` copies the callback descriptor under `m_mutex` and releases the lock before
/// executing the plugin callback so commands can register or invoke other commands re-entrantly
/// without deadlocking.
class CommandRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  /// @brief Constructs an empty command registry owned by `parent`.
  /// @param parent Optional Qt parent object.
  explicit CommandRegistry(QObject* parent = nullptr);

  /// @brief Default virtual destructor.
  ~CommandRegistry() override = default;

  /// @brief Removes all commands registered by `numericPluginId`.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;

  /// @brief Clears all registered commands and emits `commandsChanged()`.
  void clearAll() override;

  /// @brief Registers or replaces a plugin command described by `desc`.
  /// @param ownerPluginId Numeric plugin ID of the registering plugin.
  /// @param pluginIdStr Canonical string ID of the registering plugin.
  /// @param desc C99 command registration descriptor.
  /// @returns `GRIDLOCK_OK` on success, or an error status if `desc` is invalid.
  GridLockStatus registerCommand(uint32_t ownerPluginId,
                                 const QString& pluginIdStr,
                                 const gridlock_command_desc_t* desc);

  /// @brief Removes `commandId` owned by `ownerPluginId`.
  /// @param ownerPluginId Numeric plugin ID of the owning plugin.
  /// @param commandId Unique command identifier to unregister.
  /// @returns `GRIDLOCK_OK` on removal, or `GRIDLOCK_ERR_NOT_FOUND` if absent.
  GridLockStatus unregisterCommand(uint32_t ownerPluginId, const QString& commandId);

  /// @brief Executes `commandId` with optional UTF-8 `args`.
  /// @param commandId Registered command identifier to execute.
  /// @param args Optional argument payload forwarded to the command callback.
  /// @returns `GRIDLOCK_OK` on success, or `GRIDLOCK_ERR_NOT_FOUND` if unregistered.
  GridLockStatus invokeCommand(const QString& commandId, const QString& args = QString());

  /// @brief Alias for `invokeCommand(commandId, args)`.
  /// @param commandId Registered command identifier to execute.
  /// @param args Optional argument payload forwarded to the command callback.
  /// @returns `GRIDLOCK_OK` on success, or `GRIDLOCK_ERR_NOT_FOUND` if unregistered.
  GridLockStatus executeCommand(const QString& commandId, const QString& args = QString()) {
    return invokeCommand(commandId, args);
  }

  /// @brief Updates `pluginIdStr` and `pluginDisplayName` on all commands owned by `numericPluginId` after plugin descriptor metadata is finalized.
  /// @param numericPluginId Numeric plugin identifier.
  /// @param pluginIdStr Finalized canonical plugin ID string.
  /// @param pluginDisplayName Human-readable plugin display name.
  void updatePluginIdentity(uint32_t numericPluginId,
                            const QString& pluginIdStr,
                            const QString& pluginDisplayName);

  /// @brief Returns a thread-safe snapshot of all registered plugin commands.
  /// @returns Copy of the registered command vector.
  QVector<RegisteredPluginCommand> commands() const;

  /// @brief Returns true when `commandId` is currently registered.
  /// @param commandId Command identifier to look up.
  /// @returns True if registered.
  bool hasCommand(const QString& commandId) const;

 signals:
  /// @brief Emitted whenever commands are registered, unregistered, or cleared.
  void commandsChanged();

 private:
  mutable std::mutex m_mutex;
  QVector<RegisteredPluginCommand> m_commands;
};

}  // namespace gridlock::core::plugins
