/**
 * @file LocalExecutionTarget.hpp
 * @brief Default Local Host execution target provider.
 */

#pragma once

#include "IExecutionTargetProvider.hpp"

namespace gridlock::core::execution {

/// @brief Built-in execution target running binaries directly on the local host.
class LocalExecutionTarget final : public IExecutionTargetProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("local"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("Local Host"); }

  [[nodiscard]] TargetAvailabilityResult checkAvailability(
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
