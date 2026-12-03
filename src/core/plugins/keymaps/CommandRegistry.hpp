/**
 * @file CommandRegistry.hpp
 * @brief Named command catalog shared by `KeymapTrieEngine` and `CommandPaletteDialog`.
 */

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

/**
 * @struct RegisteredPluginCommand
 * @brief Metadata and C99 callback descriptor for a registered v2.0 plugin command.
 */
struct RegisteredPluginCommand {
  uint32_t ownerPluginId = 0u;
  QString pluginIdStr;
  QString pluginDisplayName;
  QString commandId;
  QString title;
  QString description;
  bool hiddenFromMenu = false;
  gridlock_command_fn_t callback = nullptr;
  void* pluginCtx = nullptr;
};

using PluginCommandEntry = RegisteredPluginCommand;

/**
 * @class CommandRegistry
 * @brief Thread-safe registry of v2.0 plugin commands surfaced in `CommandPaletteDialog`.
 */
class CommandRegistry : public QObject, public IPluginSubsystem {
  Q_OBJECT

 public:
  explicit CommandRegistry(QObject* parent = nullptr);
  ~CommandRegistry() override = default;

  void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) override;
  void clearAll() override;

  GridLockStatus registerCommand(uint32_t ownerPluginId,
                                 const QString& pluginIdStr,
                                 const gridlock_command_desc_t* desc);
  GridLockStatus unregisterCommand(uint32_t ownerPluginId, const QString& commandId);
  GridLockStatus invokeCommand(const QString& commandId, const QString& args = QString());
  GridLockStatus executeCommand(const QString& commandId, const QString& args = QString()) {
    return invokeCommand(commandId, args);
  }
  void updatePluginIdentity(uint32_t numericPluginId,
                            const QString& pluginIdStr,
                            const QString& pluginDisplayName);

  QVector<RegisteredPluginCommand> commands() const;
  bool hasCommand(const QString& commandId) const;

 signals:
  void commandsChanged();

 private:
  mutable std::mutex m_mutex;
  QVector<RegisteredPluginCommand> m_commands;
};

}  // namespace gridlock::core::plugins
