#pragma once

/**
 * @file PolyglotBuildProviders.hpp
 * @brief Built-in providers for Cargo (Rust), Odin, and Zig backed by `PolyglotBuildDetector`
 *        and `PolyglotBuildRunner` with full trust gates and async tool probes.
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
