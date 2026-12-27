/**
 * @file LocalExecutionTarget.cpp
 * @brief Implementation of the default Local Host execution target provider.
 */

#include "LocalExecutionTarget.hpp"

#include "ExecutionTargetSecurity.hpp"
#include "../managers/LaunchConfigManager.hpp"

namespace gridlock::core::execution {

TargetAvailabilityResult LocalExecutionTarget::checkAvailability(
    const QString&, process::IProcessRunner*) const {
  return TargetAvailabilityResult{true, false, QStringLiteral("local"),
                                  QStringLiteral("Local host execution is ready.")};
}

ExecutionCommandSpec LocalExecutionTarget::buildCommand(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner*) const {
  ExecutionCommandSpec spec;
  const QString bin = cfg.targetBinary.trimmed();
  if (bin.isEmpty()) {
    spec.errorMessage = QStringLiteral("Target binary path is empty.");
    return spec;
  }
  QString err;
  QStringList progArgs;
  if (!parseSafeArgvTokens(cfg.programArgs, &progArgs, false, &err)) {
    spec.errorMessage = err;
    return spec;
  }
  spec.valid = true;
  spec.program = bin;
  spec.args = std::move(progArgs);
  spec.workingDir = cfg.workingDirectory.trimmed().isEmpty() ? workspaceRoot : cfg.workingDirectory.trimmed();
  for (auto it = cfg.environmentMap.constBegin(); it != cfg.environmentMap.constEnd(); ++it) {
    spec.extraEnv.insert(it.key(), it.value());
  }
  spec.requiresWorkspaceTrust = false;
  return spec;
}

ExecutionDebugAttachSpec LocalExecutionTarget::debugAttachSpec(
    const LaunchConfiguration& cfg,
    const QString& workspaceRoot,
    process::IProcessRunner* runner) const {
  ExecutionDebugAttachSpec spec;
  spec.launchServerCommand = buildCommand(cfg, workspaceRoot, runner);
  spec.valid = spec.launchServerCommand.valid;
  spec.usesRemoteDebugServer = false;
  spec.debugServerKind = QStringLiteral("none");
  spec.errorMessage = spec.launchServerCommand.errorMessage;
  return spec;
}

QHash<QString, QString> LocalExecutionTarget::serialize(const ExecutionTargetConfig&) const {
  return {};
}

void LocalExecutionTarget::deserialize(const QHash<QString, QString>&, ExecutionTargetConfig&) const {}

}  // namespace gridlock::core::execution
