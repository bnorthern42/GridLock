#pragma once

/**
 * @file IBuildSystemProvider.hpp
 * @brief Declarative build-system provider interface, fake-filesystem snapshot abstraction,
 *        detection match metadata, and structured build context types.
 */

#include "../BuildProfileManager.hpp"
#include "../../process/IProcessRunner.hpp"

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <limits>
#include <memory>

namespace gridlock::core {

/// @brief Filesystem snapshot supporting both real-disk queries and pure in-memory virtual trees for unit tests.
class ProjectFileSnapshot {
 public:
  ProjectFileSnapshot() = default;

  /// @brief Constructs a disk-backed snapshot rooted at `workspaceRoot` targeting `targetPath`.
  [[nodiscard]] static ProjectFileSnapshot fromDisk(const QString& targetPath,
                                                    const QString& workspaceRoot = QString());

  /// @brief Constructs a pure in-memory virtual snapshot with zero disk I/O.
  /// @param workspaceRoot Virtual workspace root (e.g. `"/ws"`).
  /// @param targetPath Virtual target file or directory path (relative to `workspaceRoot` or absolute).
  /// @param relativeFiles Relative (or absolute) file paths present in the virtual tree.
  /// @param contents Optional map from normalized path (or relative path) to file text contents.
  [[nodiscard]] static ProjectFileSnapshot fromVirtualFiles(
      const QString& workspaceRoot,
      const QString& targetPath,
      const QStringList& relativeFiles,
      const QHash<QString, QString>& contents = {});

  [[nodiscard]] bool isVirtual() const noexcept { return m_isVirtual; }
  [[nodiscard]] const QString& workspaceRoot() const noexcept { return m_workspaceRoot; }
  [[nodiscard]] const QString& targetPath() const noexcept { return m_targetPath; }

  /// @brief Normalizes a path consistently (canonical on disk when present, clean virtual path otherwise).
  [[nodiscard]] QString normalizePath(const QString& path) const;

  /// @brief Returns true if `path` exists as either a file or a directory.
  [[nodiscard]] bool exists(const QString& path) const;
  /// @brief Returns true if `path` exists and is a regular file.
  [[nodiscard]] bool isFile(const QString& path) const;
  /// @brief Returns true if `path` exists and is a directory.
  [[nodiscard]] bool isDir(const QString& path) const;
  /// @brief Returns true if regular file `fileName` exists directly inside `dirPath`.
  [[nodiscard]] bool dirHasFile(const QString& dirPath, const QString& fileName) const;
  /// @brief Returns true if any regular file directly inside `dirPath` ends with `.extLower`.
  [[nodiscard]] bool dirHasExtension(const QString& dirPath, const QString& extLower) const;
  /// @brief Reads up to `maxBytes` of UTF-8 text from `filePath` (or returns empty if unreadable).
  [[nodiscard]] QString readHeadText(const QString& filePath, qsizetype maxBytes = 65536) const;

  /// @brief Returns the leaf directory for `path` (`path` itself if dir, parent dir if file).
  [[nodiscard]] QString leafDirectory(const QString& path) const;

  /// @brief Returns normalized ancestor directories ordered innermost -> outermost, bounded by `boundRoot` when inside it.
  [[nodiscard]] QStringList ancestorChain(const QString& startPath,
                                          const QString& boundRoot = QString()) const;

 private:
  bool m_isVirtual = false;
  QString m_workspaceRoot;
  QString m_targetPath;
  QSet<QString> m_files;
  QSet<QString> m_dirs;
  QHash<QString, QString> m_fileContents;
};

/// @brief Structured result of probing a directory against an `IBuildSystemProvider`.
struct BuildDetectionMatch {
  bool matched = false;
  QString providerId;
  QString displayName;
  BuildToolKind toolKind = BuildToolKind::SingleFileMPI;
  QString projectRoot;
  QString manifestPath;
  /// @brief Directory hops from the target leaf directory (`0` = same dir, `INT_MAX` = fallback).
  int distanceFromTarget = (std::numeric_limits<int>::max)();
  /// @brief Provider precedence tie-breaker at equal distance (lower value wins).
  int precedence = 999;
  /// @brief True for single-file / standalone fallbacks that yield to any manifest-backed project.
  bool isFallback = false;
};

/// @brief Immutable inputs for synthesizing build/configure/clean/test steps and discovering targets.
struct BuildContext {
  QString targetPath;
  QString workspaceRoot;
  QString projectRoot;
  QString configuredBuildDir;
  BuildProfile profile = BuildProfile::Debug;
  bool reconfigure = false;
  bool fallbackIfUnconfigured = false;
  QString buildSystemOverride;
  QString goalOrTarget;
  process::IProcessRunner* processRunner = nullptr;
  QString* errorOut = nullptr;
};

/// @brief Discovered buildable or runnable target reported by a provider.
struct BuildTargetInfo {
  QString name;
  QString kind;
  QString path;
};

/// @brief Result of an asynchronous external toolchain availability/version probe.
struct ToolProbeResult {
  bool ok = false;
  bool available = false;
  QString providerId;
  QString toolName;
  QString toolPath;
  QString versionText;
  bool versionWarning = false;
  QString message;
};

/// @brief Polymorphic build-system provider contract consumed by `BuildSystemRegistry`.
class IBuildSystemProvider {
 public:
  virtual ~IBuildSystemProvider() = default;

  // --- Declarative metadata ---

  /// @brief Unique stable lowercase identifier (e.g. `"meson"`, `"bazel"`, `"cmake"`, `"autotools"`, `"just"`).
  [[nodiscard]] virtual QString id() const = 0;

  /// @brief User-facing display label (e.g. `"Meson"`, `"Bazel"`, `"CMake"`, `"Autotools"`).
  [[nodiscard]] virtual QString displayName() const = 0;

  /// @brief Corresponding legacy `BuildToolKind` enum value (`Custom` for dynamically registered providers).
  [[nodiscard]] virtual BuildToolKind legacyToolKind() const { return BuildToolKind::Custom; }

  /// @brief Same-directory precedence rank (lower number wins when two manifests live in the same directory).
  [[nodiscard]] virtual int precedence() const = 0;

  /// @brief Exact filenames that mark a project managed by this provider (e.g. `"CMakeLists.txt"`).
  [[nodiscard]] virtual QStringList manifestMarkers() const = 0;

  /// @brief Exact build-artifact directory names to skip in file indexing/search (e.g. `"builddir"`, `"target"`).
  [[nodiscard]] virtual QStringList ignoredBuildDirs() const { return {}; }

  /// @brief Directory name prefixes to skip in file indexing/search (e.g. `"bazel-"`, `"build-"`).
  [[nodiscard]] virtual QStringList ignoredBuildDirPrefixes() const { return {}; }

  /// @brief Workspace-relative candidate directories scanned for compiled output executables.
  [[nodiscard]] virtual QStringList outputBinaryDirs() const { return {}; }

  /// @brief Workspace-relative candidate directories scanned for `compile_commands.json`.
  [[nodiscard]] virtual QStringList compileCommandsDirs() const { return {}; }

  /// @brief True when executing configure/build/clean/test commands requires workspace trust.
  [[nodiscard]] virtual bool requiresWorkspaceTrust() const { return true; }

  /// @brief True when this provider supports an explicit reconfigure step (Meson, CMake, Autotools).
  [[nodiscard]] virtual bool supportsReconfigure() const { return false; }

  /// @brief True for manifest-backed project build systems; false for single-file compilation fallbacks.
  [[nodiscard]] virtual bool isProjectBuildSystem() const { return true; }

  // --- Detection & root resolution ---

  /// @brief Inspects a single directory `dir` using `snapshot` without spawning subprocesses.
  [[nodiscard]] virtual BuildDetectionMatch detect(const QString& dir,
                                                   const ProjectFileSnapshot& snapshot) const = 0;

  /// @brief Resolves the owning project root starting at `startPath` using `snapshot`.
  [[nodiscard]] virtual QString resolveRoot(const QString& startPath,
                                            const ProjectFileSnapshot& snapshot) const;

  /// @brief Resolves the build directory path for `projectRoot` and optional user `configuredBuildDir`.
  [[nodiscard]] virtual QString resolveBuildDirectory(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const;

  /// @brief Returns true when the resolved build directory already contains configured state.
  [[nodiscard]] virtual bool isBuildDirectoryConfigured(
      const QString& projectRoot,
      const QString& configuredBuildDir = QString()) const {
    Q_UNUSED(projectRoot);
    Q_UNUSED(configuredBuildDir);
    return false;
  }

  // --- Structured shell-free command synthesis ---

  /// @brief Synthesizes zero or more configure/reconfigure steps (never `/bin/sh -c`).
  [[nodiscard]] virtual QVector<BuildCommandSpec> configureSteps(const BuildContext& ctx) const {
    Q_UNUSED(ctx);
    return {};
  }

  /// @brief Synthesizes one or more structured build steps (never `/bin/sh -c`).
  [[nodiscard]] virtual QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const = 0;

  /// @brief Synthesizes one or more structured clean steps (never `/bin/sh -c`).
  [[nodiscard]] virtual QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const = 0;

  /// @brief Synthesizes zero or more structured test steps (never `/bin/sh -c`).
  [[nodiscard]] virtual QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const {
    Q_UNUSED(ctx);
    return {};
  }

  /// @brief Optional target discovery (pure static/filesystem unless `ctx.processRunner` is provided and trusted).
  [[nodiscard]] virtual QVector<BuildTargetInfo> discoverTargets(const BuildContext& ctx) const {
    Q_UNUSED(ctx);
    return {};
  }

  /// @brief Optional asynchronous external tool probe using `IProcessRunner`.
  virtual std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const;
};

}  // namespace gridlock::core
