#pragma once

/**
 * @file OdinBuildProvider.hpp
 * @brief Built-in Odin (`ols.json`, package directories, standalone `.odin`) build provider.
 */

#include "IBuildSystemProvider.hpp"

namespace gridlock::core {

/// @brief Odin package/file provider (`ols.json`, `*.odin`); yields to same-dir native build systems.
class OdinBuildProvider final : public IBuildSystemProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("odin"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("Odin"); }
  [[nodiscard]] BuildToolKind legacyToolKind() const override { return BuildToolKind::Odin; }
  [[nodiscard]] int precedence() const override { return 70; }
  [[nodiscard]] QStringList manifestMarkers() const override {
    return {QStringLiteral("ols.json")};
  }

  [[nodiscard]] BuildDetectionMatch detect(const QString& dir,
                                           const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
  std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const override;
};

}  // namespace gridlock::core
