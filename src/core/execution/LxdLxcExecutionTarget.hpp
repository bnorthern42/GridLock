/**
 * @file LxdLxcExecutionTarget.hpp
 * @brief LXD (`lxc exec` / `lxc file push`) and LXC (`lxc-attach`) execution target provider.
 */

#pragma once

#include "IExecutionTargetProvider.hpp"

namespace gridlock::core::execution {

/// @brief Built-in execution target for LXD and LXC system containers.
class LxdLxcExecutionTarget final : public IExecutionTargetProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("lxd_lxc"); }
  [[nodiscard]] QString displayName() const override {
    return QStringLiteral("LXD / LXC Container");
  }

  [[nodiscard]] TargetAvailabilityResult checkAvailability(
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const override;

  [[nodiscard]] TargetAvailabilityResult checkAvailabilityForMode(
      const QString& mode,
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const;

  [[nodiscard]] ExecutionCommandSpec beforeLaunchCommand(
      const LaunchConfiguration& cfg,
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const override;

  [[nodiscard]] ExecutionCommandSpec buildCommand(
      const LaunchConfiguration& cfg,
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const override;

  [[nodiscard]] ExecutionDebugAttachSpec debugAttachSpec(
      const LaunchConfiguration& cfg,
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const override;

  [[nodiscard]] QHash<QString, QString> serialize(const ExecutionTargetConfig& cfg) const override;
  void deserialize(const QHash<QString, QString>& map, ExecutionTargetConfig& cfg) const override;
};

}  // namespace gridlock::core::execution
