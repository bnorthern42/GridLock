#pragma once

/**
 * @file EcosystemBuildProviders.hpp
 * @brief Built-in `IBuildSystemProvider` implementations for Xmake, FPM (Fortran),
 *        Ninja, and Spack environment overlays.
 */

#include "IBuildSystemProvider.hpp"

namespace gridlock::core {

/// @brief Xmake build provider (`xmake.lua`, precedence 35).
class XmakeBuildProvider final : public IBuildSystemProvider {
 public:
  QString id() const override { return QStringLiteral("xmake"); }
  QString displayName() const override { return QStringLiteral("Xmake"); }
  BuildToolKind legacyToolKind() const override { return BuildToolKind::Custom; }
  int precedence() const override { return 35; }
  QStringList manifestMarkers() const override { return {QStringLiteral("xmake.lua")}; }
  QStringList ignoredBuildDirs() const override { return {QStringLiteral(".xmake"), QStringLiteral("build")}; }
  QStringList outputBinaryDirs() const override { return {QStringLiteral("build")}; }
  QStringList compileCommandsDirs() const override { return {QStringLiteral(".vscode"), QStringLiteral(".")}; }
  bool requiresWorkspaceTrust() const override { return true; }
  bool supportsReconfigure() const override { return true; }

  BuildDetectionMatch detect(const QString& dir, const ProjectFileSnapshot& snapshot) const override;
  bool isBuildDirectoryConfigured(const QString& projectRoot,
                                  const QString& configuredBuildDir = QString()) const override;
  QVector<BuildCommandSpec> configureSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
  std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const override;

  /// @brief Synthesizes a trust-gated `xmake project -k compile_commands --lsp=clangd` step.
  [[nodiscard]] static BuildCommandSpec compileCommandsStep(const BuildContext& ctx);
};

/// @brief Fortran Package Manager (`fpm.toml`, precedence 36).
class FpmBuildProvider final : public IBuildSystemProvider {
 public:
  QString id() const override { return QStringLiteral("fpm"); }
  QString displayName() const override { return QStringLiteral("FPM"); }
  BuildToolKind legacyToolKind() const override { return BuildToolKind::Custom; }
  int precedence() const override { return 36; }
  QStringList manifestMarkers() const override { return {QStringLiteral("fpm.toml")}; }
  QStringList ignoredBuildDirs() const override { return {QStringLiteral("build")}; }
  QStringList outputBinaryDirs() const override { return {QStringLiteral("build")}; }
  bool requiresWorkspaceTrust() const override { return true; }

  BuildDetectionMatch detect(const QString& dir, const ProjectFileSnapshot& snapshot) const override;
  QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
  std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const override;
};

/// @brief Standalone Ninja build provider (`build.ninja`, precedence 95 - strictly lower than generators).
class NinjaBuildProvider final : public IBuildSystemProvider {
 public:
  QString id() const override { return QStringLiteral("ninja"); }
  QString displayName() const override { return QStringLiteral("Ninja"); }
  BuildToolKind legacyToolKind() const override { return BuildToolKind::Custom; }
  int precedence() const override { return 95; }
  QStringList manifestMarkers() const override { return {QStringLiteral("build.ninja")}; }
  QStringList ignoredBuildDirs() const override { return {}; }
  bool requiresWorkspaceTrust() const override { return true; }

  BuildDetectionMatch detect(const QString& dir, const ProjectFileSnapshot& snapshot) const override;
  QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const override;

  /// @brief Synthesizes an explicit trust-gated `ninja [-C <dir>] -t compdb` step.
  [[nodiscard]] static BuildCommandSpec compdbStep(const BuildContext& ctx);
};

/// @brief Spack environment overlay build provider (`spack.yaml`, `spack.lock`, precedence 110).
class SpackBuildProvider final : public IBuildSystemProvider {
 public:
  QString id() const override { return QStringLiteral("spack"); }
  QString displayName() const override { return QStringLiteral("Spack"); }
  BuildToolKind legacyToolKind() const override { return BuildToolKind::Custom; }
  int precedence() const override { return 110; }
  QStringList manifestMarkers() const override {
    return {QStringLiteral("spack.yaml"), QStringLiteral("spack.lock")};
  }
  QStringList ignoredBuildDirs() const override { return {QStringLiteral(".spack-env")}; }
  QStringList outputBinaryDirs() const override { return {QStringLiteral(".spack-env/view/bin")}; }
  bool requiresWorkspaceTrust() const override { return true; }
  bool supportsReconfigure() const override { return true; }

  BuildDetectionMatch detect(const QString& dir, const ProjectFileSnapshot& snapshot) const override;
  bool isBuildDirectoryConfigured(const QString& projectRoot,
                                  const QString& configuredBuildDir = QString()) const override;
  QVector<BuildCommandSpec> configureSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
  std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const override;

  /// @brief Resolves the `spack` executable honoring `ConfigManager::slurmSettings().spackRoot`.
  [[nodiscard]] static QString resolveSpackExecutable();
};

}  // namespace gridlock::core
