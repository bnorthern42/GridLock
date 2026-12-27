#pragma once

/**
 * @file LaunchConfigTemplates.hpp
 * @brief Dynamic Run/Debug configuration template catalog populated from `BuildSystemRegistry`.
 */

#include "LaunchConfigManager.hpp"

#include <QString>
#include <QVector>

namespace gridlock::core {

class BuildSystemRegistry;

/// @brief Declarative launch configuration template shown in the Run / Debug Configurations `+` picker.
struct LaunchConfigTemplate {
  /// @brief Stable template key (`"native_cpp"`, `"make_autotools"`, `"cargo"`, `"odin"`, `"zig"`, `"fpm"`, `"generic_script"`, `"attach_remote"`, or a plugin provider ID).
  QString templateId;
  /// @brief Canonical provider ID persisted on `LaunchConfiguration::providerId`.
  QString providerId;
  /// @brief User-facing display name in the template picker and provider combo.
  QString displayName;
  /// @brief Grouping header used to categorize configurations in the left sidebar.
  QString groupName;
  /// @brief Default configuration name used when adding a new profile from this template.
  QString defaultConfigName;
  /// @brief True when HPC/MPI instrumentation controls are relevant for this configuration type.
  bool supportsHpcSection = true;
  /// @brief True when newly created configurations default to a `Build` before-launch step.
  bool defaultBuildBeforeLaunch = true;
  /// @brief True when dynamically contributed by a non-builtin/plugin `IBuildSystemProvider`.
  bool isPluginProvider = false;
};

/// @brief Builds the ordered list of configuration templates dynamically from @p registry.
[[nodiscard]] QVector<LaunchConfigTemplate> buildLaunchConfigTemplates(
    const BuildSystemRegistry& registry,
    bool includeGenericScript = true);

/// @brief Creates a pre-populated `LaunchConfiguration` from @p tmpl for @p workspacePath.
[[nodiscard]] LaunchConfiguration createConfigurationFromTemplate(
    const LaunchConfigTemplate& tmpl,
    const QString& workspacePath,
    const QString& uniqueId);

/// @brief Returns the human-readable sidebar group label for @p providerId.
[[nodiscard]] QString templateGroupForProviderId(const QString& providerId);

/// @brief Returns a compact display badge for @p providerId (e.g. `"Odin"`, `"Cargo"`, `"Make"`, `"C/C++"`).
[[nodiscard]] QString providerDisplayBadge(const QString& providerId);

/// @brief Returns true when @p providerId uses the Cargo/Odin/Zig toolchain settings panel.
[[nodiscard]] bool isToolchainProviderId(const QString& providerId);

/// @brief Returns true when @p providerId uses the GNU Make / Autotools settings panel.
[[nodiscard]] bool isMakeAutotoolsProviderId(const QString& providerId);

/// @brief Detects the best matching provider ID for @p workspacePath / @p targetPath, optionally narrowed by @p familyHint (`"toolchain"` or `"make_autotools"`).
[[nodiscard]] QString detectPreferredProviderForWorkspace(
    const QString& workspacePath,
    const QString& targetPath = QString(),
    const QString& familyHint = QString());

}  // namespace gridlock::core
