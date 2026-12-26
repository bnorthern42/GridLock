#pragma once

/**
 * @file NativeBuildProviders.hpp
 * @brief Built-in providers for Meson, Bazel, CMake, Autotools, GNU Make, and SingleFileMPI.
 */

#include "IBuildSystemProvider.hpp"

namespace gridlock::core {

/// @brief Meson + Ninja build provider (`meson.build` with `project(` root walk).
class MesonBuildProvider final : public IBuildSystemProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("meson"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("Meson"); }
  [[nodiscard]] BuildToolKind legacyToolKind() const override { return BuildToolKind::Meson; }
  [[nodiscard]] int precedence() const override { return 10; }
  [[nodiscard]] QStringList manifestMarkers() const override {
    return {QStringLiteral("meson.build"), QStringLiteral("meson_options.txt")};
  }
  [[nodiscard]] QStringList ignoredBuildDirs() const override {
    return {QStringLiteral("builddir"), QStringLiteral("build_meson"), QStringLiteral("meson-private")};
  }
  [[nodiscard]] QStringList outputBinaryDirs() const override {
    return {QStringLiteral("build_meson"), QStringLiteral("builddir"), QStringLiteral("build")};
  }
  [[nodiscard]] QStringList compileCommandsDirs() const override {
    return {QStringLiteral("builddir"), QStringLiteral("build_meson"), QStringLiteral("build")};
  }
  [[nodiscard]] bool supportsReconfigure() const override { return true; }

  [[nodiscard]] static QString findMesonProjectRoot(const QString& startPath,
                                                    const ProjectFileSnapshot& snapshot);

  [[nodiscard]] BuildDetectionMatch detect(const QString& dir,
                                           const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QString resolveRoot(const QString& startPath,
                                    const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QString resolveBuildDirectory(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const override;
  [[nodiscard]] bool isBuildDirectoryConfigured(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const override;
  [[nodiscard]] QVector<BuildCommandSpec> configureSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
};

/// @brief Real Bazel build provider (`MODULE.bazel`, `WORKSPACE`, `WORKSPACE.bazel`, `BUILD.bazel`, `BUILD`).
class BazelBuildProvider final : public IBuildSystemProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("bazel"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("Bazel"); }
  [[nodiscard]] BuildToolKind legacyToolKind() const override { return BuildToolKind::Bazel; }
  [[nodiscard]] int precedence() const override { return 20; }
  [[nodiscard]] QStringList manifestMarkers() const override {
    return {QStringLiteral("MODULE.bazel"), QStringLiteral("WORKSPACE.bazel"),
            QStringLiteral("WORKSPACE"), QStringLiteral("BUILD.bazel"), QStringLiteral("BUILD")};
  }
  [[nodiscard]] QStringList ignoredBuildDirs() const override {
    return {QStringLiteral("bazel-bin"), QStringLiteral("bazel-out"), QStringLiteral("bazel-testlogs")};
  }
  [[nodiscard]] QStringList ignoredBuildDirPrefixes() const override {
    return {QStringLiteral("bazel-")};
  }
  [[nodiscard]] QStringList outputBinaryDirs() const override {
    return {QStringLiteral("bazel-bin")};
  }
  [[nodiscard]] QStringList compileCommandsDirs() const override {
    return {QStringLiteral(".")};
  }

  [[nodiscard]] static QString resolveBazelExecutable();
  [[nodiscard]] static QStringList profileFlags(BuildProfile profile);

  [[nodiscard]] BuildDetectionMatch detect(const QString& dir,
                                           const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QString resolveRoot(const QString& startPath,
                                    const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QString resolveBuildDirectory(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const override;
  [[nodiscard]] QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildTargetInfo> discoverTargets(const BuildContext& ctx) const override;
  std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const override;
};

/// @brief CMake build provider (`CMakeLists.txt`, exports `CMAKE_EXPORT_COMPILE_COMMANDS=ON`).
class CMakeBuildProvider final : public IBuildSystemProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("cmake"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("CMake"); }
  [[nodiscard]] BuildToolKind legacyToolKind() const override { return BuildToolKind::CMake; }
  [[nodiscard]] int precedence() const override { return 30; }
  [[nodiscard]] QStringList manifestMarkers() const override {
    return {QStringLiteral("CMakeLists.txt")};
  }
  [[nodiscard]] QStringList ignoredBuildDirs() const override {
    return {QStringLiteral("build"), QStringLiteral("build_cmake"), QStringLiteral("build-cmake"),
            QStringLiteral("CMakeFiles")};
  }
  [[nodiscard]] QStringList ignoredBuildDirPrefixes() const override {
    return {QStringLiteral("build-"), QStringLiteral("build_")};
  }
  [[nodiscard]] QStringList outputBinaryDirs() const override {
    return {QStringLiteral("build_cmake"), QStringLiteral("build-cmake"), QStringLiteral("build")};
  }
  [[nodiscard]] QStringList compileCommandsDirs() const override {
    return {QStringLiteral("build"), QStringLiteral("build_cmake"), QStringLiteral("build-cmake")};
  }
  [[nodiscard]] bool supportsReconfigure() const override { return true; }

  [[nodiscard]] BuildDetectionMatch detect(const QString& dir,
                                           const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QString resolveBuildDirectory(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const override;
  [[nodiscard]] bool isBuildDirectoryConfigured(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const override;
  [[nodiscard]] QVector<BuildCommandSpec> configureSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
};

/// @brief GNU Autotools build provider (`configure.ac`, `configure.in`, `config.status`), distinct from Plain Make.
class AutotoolsBuildProvider final : public IBuildSystemProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("autotools"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("Autotools"); }
  [[nodiscard]] BuildToolKind legacyToolKind() const override { return BuildToolKind::Autotools; }
  [[nodiscard]] int precedence() const override { return 40; }
  [[nodiscard]] QStringList manifestMarkers() const override {
    return {QStringLiteral("configure.ac"), QStringLiteral("configure.in"),
            QStringLiteral("config.status"), QStringLiteral("Makefile.am"),
            QStringLiteral("Makefile.in"), QStringLiteral("aclocal.m4")};
  }
  [[nodiscard]] QStringList ignoredBuildDirs() const override {
    return {QStringLiteral("build-autotools"), QStringLiteral("autom4te.cache")};
  }
  [[nodiscard]] QStringList outputBinaryDirs() const override {
    return {QStringLiteral("build-autotools"), QStringLiteral("build")};
  }
  [[nodiscard]] QStringList compileCommandsDirs() const override {
    return {QStringLiteral("build-autotools"), QStringLiteral("build"), QStringLiteral(".")};
  }
  [[nodiscard]] bool supportsReconfigure() const override { return true; }

  [[nodiscard]] BuildDetectionMatch detect(const QString& dir,
                                           const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QString resolveBuildDirectory(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const override;
  [[nodiscard]] bool isBuildDirectoryConfigured(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const override;
  [[nodiscard]] QVector<BuildCommandSpec> configureSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
};

/// @brief Plain GNU Make build provider (`GNUmakefile`, `makefile`, `Makefile`).
class MakeBuildProvider final : public IBuildSystemProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("make"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("Make"); }
  [[nodiscard]] BuildToolKind legacyToolKind() const override { return BuildToolKind::Make; }
  [[nodiscard]] int precedence() const override { return 50; }
  [[nodiscard]] QStringList manifestMarkers() const override {
    return {QStringLiteral("GNUmakefile"), QStringLiteral("makefile"), QStringLiteral("Makefile")};
  }
  [[nodiscard]] QStringList outputBinaryDirs() const override {
    return {QStringLiteral("bin"), QStringLiteral("build")};
  }
  [[nodiscard]] QStringList compileCommandsDirs() const override {
    return {QStringLiteral(".")};
  }

  [[nodiscard]] BuildDetectionMatch detect(const QString& dir,
                                           const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QString resolveBuildDirectory(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const override;
  [[nodiscard]] QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override;
};

/// @brief Single-file C/C++/Fortran/Assembly compiler fallback (strictly refuses `.rs`/`.zig`/`.odin`).
class SingleFileMpiBuildProvider final : public IBuildSystemProvider {
 public:
  [[nodiscard]] QString id() const override { return QStringLiteral("single_file_mpi"); }
  [[nodiscard]] QString displayName() const override { return QStringLiteral("SingleFileMPI"); }
  [[nodiscard]] BuildToolKind legacyToolKind() const override { return BuildToolKind::SingleFileMPI; }
  [[nodiscard]] int precedence() const override { return 900; }
  [[nodiscard]] QStringList manifestMarkers() const override { return {}; }
  [[nodiscard]] bool isProjectBuildSystem() const override { return false; }

  [[nodiscard]] static QString findSiblingCompilableSource(const QString& targetPath);

  [[nodiscard]] BuildDetectionMatch detect(const QString& dir,
                                           const ProjectFileSnapshot& snapshot) const override;
  [[nodiscard]] QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override;
  [[nodiscard]] QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override;
};

}  // namespace gridlock::core
