#pragma once

/**
 * @file GenericScriptBuildProvider.hpp
 * @brief Opt-in, trust-gated, argv-only build provider configured explicitly via
 *        `[build.generic]` in `.gridlock/workspace.toml` (precedence 950).
 */

#include "IBuildSystemProvider.hpp"

#include <QString>
#include <QStringList>

namespace gridlock::core {

/// @brief Structured configuration parsed from `[build.generic]` in `.gridlock/workspace.toml`.
struct GenericBuildConfig {
  bool present = false;
  QString program;
  QStringList buildArgs;
  QStringList configureArgs;
  QStringList testArgs;
  QStringList cleanArgs;
  QStringList outputDirs;
  QString workingDir;
};

/// @brief Opt-in generic script/tool build provider (`generic_script`, precedence 950).
///        Never auto-detects arbitrary shell scripts; requires explicit `[build.generic]`
///        configuration in `.gridlock/workspace.toml` and workspace trust.
class GenericScriptBuildProvider final : public IBuildSystemProvider {
 public:
  QString id() const override { return QStringLiteral("generic_script"); }
  QString displayName() const override { return QStringLiteral("Generic Script"); }
  BuildToolKind legacyToolKind() const override { return BuildToolKind::Custom; }
  int precedence() const override { return 950; }
  QStringList manifestMarkers() const override { return {}; }
  QStringList ignoredBuildDirs() const override { return {}; }
  bool requiresWorkspaceTrust() const override { return true; }
  bool supportsReconfigure() const override { return false; }

  BuildDetectionMatch detect(const QString& dir, const ProjectFileSnapshot& snapshot) const override;
  QVector<BuildCommandSpec> configureSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
  std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const override;

  /// @brief Parses `[build.generic]` from raw TOML text without touching disk or spawning subprocesses.
  [[nodiscard]] static GenericBuildConfig parseConfigText(const QString& tomlText,
                                                          QString* errorOut = nullptr);

  /// @brief Loads `[build.generic]` from `<workspaceRoot>/.gridlock/workspace.toml`.
  [[nodiscard]] static GenericBuildConfig loadConfig(const QString& workspaceRoot,
                                                     QString* errorOut = nullptr);

  /// @brief Atomically writes `[build.generic]` into `<workspaceRoot>/.gridlock/workspace.toml`,
  ///        preserving all unrelated tables and keys.
  [[nodiscard]] static bool saveConfig(const QString& workspaceRoot,
                                       const GenericBuildConfig& cfg,
                                       QString* errorOut = nullptr);

  /// @brief Validates `program`, argv strings (no NUL/newline), and path containment inside `workspaceRoot`.
  [[nodiscard]] static bool validateConfig(const GenericBuildConfig& cfg,
                                           const QString& workspaceRoot,
                                           QString* resolvedWorkingDirOut = nullptr,
                                           QStringList* resolvedOutputDirsOut = nullptr,
                                           QString* errorOut = nullptr);
};

}  // namespace gridlock::core
