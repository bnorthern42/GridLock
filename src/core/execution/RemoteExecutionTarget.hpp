/**
 * @file RemoteExecutionTarget.hpp
 * @brief Remote SSH / gdbserver / lldb-server execution target provider with safe argv-only
 *        SCP/rsync deployment and trust-gated SSH connection testing.
 */

#pragma once

#include "IExecutionTargetProvider.hpp"

namespace gridlock::core::execution {

/// @brief Built-in execution target for Remote SSH hosts (key/agent auth only, zero plaintext passwords).
class RemoteExecutionTarget final : public IExecutionTargetProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("remote"); }
  [[nodiscard]] QString displayName() const override {
    return QStringLiteral("Remote (SSH / gdbserver)");
  }

  [[nodiscard]] TargetAvailabilityResult checkAvailability(
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const override;

  /// @brief Builds a non-interactive SSH connectivity test command (`ssh -o BatchMode=yes ... -- host true`).
  [[nodiscard]] ExecutionCommandSpec buildTestConnectionCommand(
      const RemoteTargetSettings& settings,
      const QString& workspaceRoot) const;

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
