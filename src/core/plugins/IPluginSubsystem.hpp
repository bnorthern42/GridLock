/// @file IPluginSubsystem.hpp
/// @brief Polymorphic lifecycle interface implemented by every GridLock v2.0 plugin host subsystem.

#pragma once

#include <cstdint>

#include <QString>

namespace gridlock::core::plugins {

/// @brief Uniform per-plugin load, unload, and global reset contract for `PluginHostBridge` subsystems.
/// @par Teardown Invariant
/// `PluginHostBridge` invokes `onPluginUnloading()` across every registered subsystem before
/// `QLibrary::unload()` runs so no dangling plugin callback pointers or buffers survive plugin teardown.
class IPluginSubsystem {
 public:
  /// @brief Virtual destructor for polymorphic subsystem ownership.
  virtual ~IPluginSubsystem() = default;

  /// @brief Invoked after `pluginId` completes `gridlock_plugin_init` validation.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  virtual void onPluginLoaded(uint32_t numericPluginId, const QString& pluginId) {
    (void)numericPluginId;
    (void)pluginId;
  }

  /// @brief Purges all registrations, buffers, extmarks, keymaps, timers, or hooks owned by a plugin.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  /// @param pluginId Canonical UTF-8 plugin identifier string.
  virtual void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) = 0;

  /// @brief Convenience overload purging resources by `numericPluginId` alone.
  /// @param numericPluginId Host-assigned numeric plugin identifier.
  void onPluginUnloading(uint32_t numericPluginId) {
    onPluginUnloading(numericPluginId, QString());
  }

  /// @brief Resets all state across every plugin during full bridge teardown or reload.
  virtual void clearAll() = 0;
};

}  // namespace gridlock::core::plugins
