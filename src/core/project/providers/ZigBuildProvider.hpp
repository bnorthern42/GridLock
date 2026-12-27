#pragma once

/**
 * @file ZigBuildProvider.hpp
 * @brief Built-in Zig (`build.zig`, `build.zig.zon`, standalone `.zig`) build provider.
 */

#include "IBuildSystemProvider.hpp"

namespace gridlock::core {

/// @brief Zig build provider (`build.zig`, `build.zig.zon`) + standalone `.zig` provider.
class ZigBuildProvider final : public IBuildSystemProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("zig"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("Zig"); }
  [[nodiscard]] BuildToolKind legacyToolKind() const override { return BuildToolKind::Zig; }
  [[nodiscard]] int precedence() const override { return 80; }
  [[nodiscard]] QStringList manifestMarkers() const override {
    return {QStringLiteral("build.zig"), QStringLiteral("build.zig.zon")};
  }
  [[nodiscard]] QStringList ignoredBuildDirs() const override {
    return {QStringLiteral("zig-out"), QStringLiteral("zig-cache"), QStringLiteral(".zig-cache")};
  }
  [[nodiscard]] QStringList outputBinaryDirs() const override {
    return {QStringLiteral("zig-out/bin")};
  }

  [[nodiscard]] BuildDetectionMatch detect(const QString& dir,
                                           const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QString resolveBuildDirectory(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const override;
  [[nodiscard]] QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
  std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const override;
};

}  // namespace gridlock::core
