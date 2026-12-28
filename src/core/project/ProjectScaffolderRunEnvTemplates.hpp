/// @file ProjectScaffolderRunEnvTemplates.hpp
/// @brief Validation, starter manifest generation, and LaunchConfiguration synthesis for
///        Docker, Podman, LXD/LXC, and QEMU VM project run environments.

#pragma once

#include "ProjectScaffolder.hpp"
#include "../managers/LaunchConfigManager.hpp"

#include <QList>

namespace gridlock::core::detail {

/// @brief Validates run-environment-specific fields on `spec` (container image, LXD instance, QEMU ports/path).
[[nodiscard]] bool validateRunEnvironmentSpec(const ProjectScaffoldSpec& spec,
                                              QString* errorOut = nullptr,
                                              QString* warningOut = nullptr);

/// @brief Synthesizes starter files for `spec.runEnvironment` (Dockerfile/Containerfile, compose, LXD, QEMU).
[[nodiscard]] QList<ScaffoldedFilePreview> buildRunEnvironmentFiles(const ProjectScaffoldSpec& spec,
                                                                    const QString& targetId,
                                                                    const QString& relBin);

/// @brief Appends a preview summary of the persisted `[[launch_config]]` execution target for `.gridlock/settings.toml`.
[[nodiscard]] QString buildRunEnvironmentSettingsPreview(const ProjectScaffoldSpec& spec,
                                                         const QString& targetId);

/// @brief Builds the default `LaunchConfiguration` persisted into `.gridlock/settings.toml` for non-local targets.
[[nodiscard]] LaunchConfiguration buildRunEnvironmentLaunchConfig(const ProjectScaffoldSpec& spec,
                                                                    const QString& targetId,
                                                                    const QString& relBin,
                                                                    const QString& resolvedRoot,
                                                                    const QString& resolvedHostBin);

}  // namespace gridlock::core::detail
