#pragma once

/**
 * @file CargoBuildProvider.hpp
 * @brief Built-in Rust/Cargo (`Cargo.toml`, `rust-toolchain*`, standalone `.rs`) build provider.
 */

#include "IBuildSystemProvider.hpp"

namespace gridlock::core {

/// @brief Rust Cargo workspace/crate (`Cargo.toml`, `rust-toolchain*`) + standalone `.rs` provider.
class CargoBuildProvider final : public IBuildSystemProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("cargo"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("Cargo"); }
  [[nodiscard]] BuildToolKind legacyToolKind() const override { return BuildToolKind::Cargo; }
  [[nodiscard]] int precedence() const override { return 60; }
  [[nodiscard]] QStringList manifestMarkers() const override {
    return {QStringLiteral("Cargo.toml"), QStringLiteral("rust-toolchain.toml"),
            QStringLiteral("rust-toolchain")};
  }
  [[nodiscard]] QStringList ignoredBuildDirs() const override {
    return {QStringLiteral("target")};
  }
  [[nodiscard]] QStringList outputBinaryDirs() const override {
    return {QStringLiteral("target/debug"), QStringLiteral("target/release")};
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
