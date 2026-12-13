// Polymorphic lifecycle interface implemented by every GridLock v2.0 plugin
// host subsystem.

#pragma once

#include <cstdint>

#include <QString>

namespace gridlock::core::plugins {

// Uniform per-plugin load, unload, and global reset contract for
// `PluginHostBridge` subsystems.
//
// `PluginHostBridge` invokes `onPluginUnloading()` across every registered
// subsystem before `QLibrary::unload()` runs so no dangling plugin callback
// pointers or buffers survive plugin teardown.
class IPluginSubsystem {
 public:
  // Virtual destructor for polymorphic subsystem ownership.
  virtual ~IPluginSubsystem() = default;

  // Invoked after `pluginId` completes `gridlock_plugin_init` validation.
  virtual void onPluginLoaded(uint32_t numericPluginId, const QString& pluginId) {
    (void)numericPluginId;
    (void)pluginId;
  }

  // Purges all registrations, buffers, extmarks, keymaps, timers, or hooks
  // owned by `numericPluginId` / `pluginId`.
  virtual void onPluginUnloading(uint32_t numericPluginId, const QString& pluginId) = 0;

  // Convenience overload purging resources by `numericPluginId` alone.
  void onPluginUnloading(uint32_t numericPluginId) {
    onPluginUnloading(numericPluginId, QString());
  }

  // Resets all state across every plugin during full bridge teardown or reload.
  virtual void clearAll() = 0;
};

}  // namespace gridlock::core::plugins
