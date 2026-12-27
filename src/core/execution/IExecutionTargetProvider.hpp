/**
 * @file IExecutionTargetProvider.hpp
 * @brief Extensible execution target abstraction for Local, Container (Docker/Podman),
 *        LXD/LXC, Remote (SSH/gdbserver), and custom/plugin execution environments.
 */

#pragma once

#include "ExecutionTargetTypes.hpp"

#include <QHash>
#include <QString>

class QWidget;

namespace gridlock::core {
struct LaunchConfiguration;
namespace process {
class IProcessRunner;
}
}  // namespace gridlock::core

namespace gridlock::core::execution {

/**
 * @class IExecutionTargetProvider
 * @brief Polymorphic provider interface for building argv commands, debug server specs,
 *        availability probes, TOML serialization, and optional UI settings widgets.
 */
class IExecutionTargetProvider {
 public:
  virtual ~IExecutionTargetProvider() = default;

  /// @brief Stable lowercase identifier (e.g., `"local"`, `"container"`, `"lxd_lxc"`, `"remote"`).
  [[nodiscard]] virtual QString id() const = 0;

  /// @brief Human-readable display name shown in the `Run On:` selector.
  [[nodiscard]] virtual QString displayName() const = 0;

  /// @brief Probes tool availability via @p runner strictly obeying workspace trust gating.
  [[nodiscard]] virtual TargetAvailabilityResult checkAvailability(
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const = 0;

  /// @brief Convenience predicate delegating to `checkAvailability()`.
  [[nodiscard]] virtual bool isAvailable(const QString& workspaceRoot,
                                         process::IProcessRunner* runner = nullptr) const {
    return checkAvailability(workspaceRoot, runner).available;
  }

  /// @brief Builds an argv-only command specification (zero `/bin/sh` concatenation).
  [[nodiscard]] virtual ExecutionCommandSpec buildCommand(
      const LaunchConfiguration& cfg,
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const = 0;

  /// @brief Builds the debug server launch/attach specification for @p cfg.
  [[nodiscard]] virtual ExecutionDebugAttachSpec debugAttachSpec(
      const LaunchConfiguration& cfg,
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const = 0;

  /// @brief Builds an optional Before Launch preparation command (Dockerfile build, LXD push, SSH deploy).
  [[nodiscard]] virtual ExecutionCommandSpec beforeLaunchCommand(
      const LaunchConfiguration& cfg,
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const {
    (void)cfg;
    (void)workspaceRoot;
    (void)runner;
    return {};
  }

  /// @brief Optional embeddable Qt6 settings widget factory (UI layer may also register factories via registry).
  [[nodiscard]] virtual QWidget* createSettingsWidget(QWidget* parent) const {
    (void)parent;
    return nullptr;
  }

  /// @brief Serializes target-specific fields from @p cfg into a flat string map for `settings.toml`.
  [[nodiscard]] virtual QHash<QString, QString> serialize(
      const ExecutionTargetConfig& cfg) const = 0;

  /// @brief Restores target-specific fields into @p cfg from a `settings.toml` string map.
  virtual void deserialize(const QHash<QString, QString>& map,
                           ExecutionTargetConfig& cfg) const = 0;
};

}  // namespace gridlock::core::execution
