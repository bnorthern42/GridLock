/**
 * @file IPluginSubsystem.hpp
 * @brief Polymorphic lifecycle interface implemented by every GridLock v2.0 plugin host subsystem.
 */

#pragma once

#include <cstdint>

#include <QString>

namespace gridlock::core::plugins {

/**
 * @class IPluginSubsystem
 * @brief Uniform per-plugin load, unload, and global reset contract for `PluginHostBridge` subsystems.
 */
class IPluginSubsystem {
 public:
  virtual ~IPluginSubsystem() = default;

  /** @brief Invoked after @p pluginId completes `gridlock_plugin_init` validation. */
  virtual void onPluginLoaded(uint32_t numericPluginId, const QString& pluginId) {
    (void)numericPluginId;
    (void)pluginId;
  }

  /** @brief Purges all registrations, buffers, extmarks, keymaps, timers, or hooks owned by @p numericPluginId. */
  virtual void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) = 0;

  /** @brief Convenience overload purging by numeric plugin ID alone. */
  void onPluginUnloading(uint32_t numericPluginId) {
    onPluginUnloading(numericPluginId, QString());
  }

  /** @brief Resets all state across every plugin (invoked on full bridge reset/teardown). */
  virtual void clearAll() = 0;
};

}  // namespace gridlock::core::plugins
