#pragma once

/**
 * @file BuildSystemRegistry.hpp
 * @brief Single composition root for declarative `IBuildSystemProvider` registration,
 *        nearest-manifest-first detection, root resolution, and unified directory lists.
 */

#include "IBuildSystemProvider.hpp"

#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>
#include <mutex>

namespace gridlock::core {

/// @brief Thread-safe registry of all built-in and dynamically registered build-system providers.
class BuildSystemRegistry {
 public:
  /// @brief Returns the global singleton registry populated with all 9 built-in providers.
  static BuildSystemRegistry& instance();

  /// @brief Registers or replaces a provider by its canonical lowercase `id()`.
  bool registerProvider(std::shared_ptr<IBuildSystemProvider> provider);

  /// @brief Removes a registered provider by `id()`. Returns true if an entry was removed.
  bool unregisterProvider(const QString& id);

  /// @brief Looks up a provider by case-insensitive `id()` (or common alias such as `"zig_build"`).
  [[nodiscard]] std::shared_ptr<IBuildSystemProvider> providerById(const QString& id) const;

  /// @brief Looks up a built-in provider matching legacy `BuildToolKind`.
  [[nodiscard]] std::shared_ptr<IBuildSystemProvider> providerForToolKind(BuildToolKind kind) const;

  /// @brief Returns all registered providers sorted by ascending `precedence()`.
  [[nodiscard]] QVector<std::shared_ptr<IBuildSystemProvider>> providers() const;

  // --- Unified declarative directory & manifest queries ---

  /// @brief Deduplicated union of `manifestMarkers()` across all registered providers.
  [[nodiscard]] QStringList allManifestMarkers() const;

  /// @brief Deduplicated union of `ignoredBuildDirs()` across all registered providers.
  [[nodiscard]] QStringList allIgnoredBuildDirs() const;

  /// @brief Deduplicated union of `ignoredBuildDirPrefixes()` across all registered providers.
  [[nodiscard]] QStringList allIgnoredBuildDirPrefixes() const;

  /// @brief Returns true if `dirName` matches any registered provider's ignored build dir or prefix.
  [[nodiscard]] bool isIgnoredBuildDirName(QStringView dirName) const;

  /// @brief Deduplicated union of `outputBinaryDirs()` across all registered providers.
  [[nodiscard]] QStringList allOutputBinaryDirs() const;

  /// @brief Deduplicated `compile_commands.json` candidate directories, placing `customBuildDir` first when set.
  [[nodiscard]] QStringList allCompileCommandsDirs(const QString& customBuildDir = QString()) const;

  // --- Detection & nearest-root resolution ---

  /// @brief Detects the best matching build-system provider on disk for `targetPath` bounded by `workspaceRoot`.
  ///        Compares nearest owning manifest distance BEFORE global provider precedence.
  [[nodiscard]] BuildDetectionMatch detectBest(const QString& targetPath,
                                               const QString& workspaceRoot = QString(),
                                               const QString& overrideId = QString()) const;

  /// @brief Detects the best matching build-system provider against a real or virtual `ProjectFileSnapshot`.
  [[nodiscard]] BuildDetectionMatch detectBest(const ProjectFileSnapshot& snapshot,
                                               const QString& overrideId = QString()) const;

  /// @brief Detects all matching build-system providers (including environment overlays such as Spack)
  ///        ordered by ascending manifest distance then ascending provider precedence.
  [[nodiscard]] QVector<BuildDetectionMatch> detectAll(const QString& targetPath,
                                                       const QString& workspaceRoot = QString()) const;

  /// @brief Detects all matching build-system providers against a real or virtual `ProjectFileSnapshot`.
  [[nodiscard]] QVector<BuildDetectionMatch> detectAll(const ProjectFileSnapshot& snapshot) const;

  /// @brief Resolves the nearest owning project root for `startPath` bounded by `workspaceRoot`.
  [[nodiscard]] QString resolveNearestRoot(const QString& startPath,
                                           const QString& workspaceRoot = QString(),
                                           const QString& overrideId = QString()) const;

  /// @brief Resolves the nearest owning project root against a real or virtual `ProjectFileSnapshot`.
  [[nodiscard]] QString resolveNearestRoot(const ProjectFileSnapshot& snapshot,
                                           const QString& overrideId = QString()) const;

 private:
  BuildSystemRegistry();
  void registerBuiltInsLocked();

  mutable std::mutex m_mutex;
  QVector<std::shared_ptr<IBuildSystemProvider>> m_providers;
};

}  // namespace gridlock::core
