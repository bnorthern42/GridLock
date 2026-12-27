/**
 * @file ContainerExecutionTarget.hpp
 * @brief Docker / Podman container execution target provider with auto-detection,
 *        Dockerfile Before Launch build support, and safe argv-only command construction.
 */

#pragma once

#include "IExecutionTargetProvider.hpp"

namespace gridlock::core::execution {

/// @brief Built-in execution target for Docker and Podman containers.
class ContainerExecutionTarget final : public IExecutionTargetProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("container"); }
  [[nodiscard]] QString displayName() const override {
    return QStringLiteral("Container (Docker / Podman)");
  }

  [[nodiscard]] TargetAvailabilityResult checkAvailability(
      const QString& workspaceRoot,
      process::IProcessRunner* runner = nullptr) const override;

  [[nodiscard]] TargetAvailabilityResult checkAvailabilityForRuntime(
      const QString& requestedRuntime,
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

 private:
  [[nodiscard]] QString resolveRuntimeProgram(const QString& requestedRuntime,
                                              const QString& workspaceRoot,
                                              process::IProcessRunner* runner) const;
};

}  // namespace gridlock::core::execution
