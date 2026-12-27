#pragma once

/**
 * @file ProjectBuildFileResolver.hpp
 * @brief Dynamic build-file dialog filter generation and project-root resolution
 *        backed by `BuildSystemRegistry` (including C99 ABI v2.2 plugin build providers).
 */

#include "providers/BuildSystemRegistry.hpp"

#include <QString>

namespace gridlock::core {

/// @brief Outcome of resolving a user-selected build file to its owning project root.
struct BuildFileProjectResolution {
  bool ok = false;
  QString projectRoot;
  QString matchedProviderId;
  QString buildFilePath;
  QString errorMessage;
};

/// @brief Pure helper generating QFileDialog build-file filters and resolving build files to project roots.
class ProjectBuildFileResolver {
 public:
  /// @brief Builds a Qt `;;`-separated file dialog filter string covering all registered providers,
  ///        GridLock `.gridlock/workspace.toml`, and `All Files (*)`.
  [[nodiscard]] static QString buildProjectFileNameFilter(
      const BuildSystemRegistry& registry = BuildSystemRegistry::instance());

  /// @brief Returns true if @p filePath matches a registered build-system marker or `.gridlock/workspace.toml`.
  [[nodiscard]] static bool isKnownBuildFileName(
      const QString& filePath,
      const BuildSystemRegistry& registry = BuildSystemRegistry::instance());

  /// @brief Validates @p filePath and resolves its owning canonical project root without modifying trust state.
  [[nodiscard]] static BuildFileProjectResolution resolveProjectFromBuildFile(
      const QString& filePath,
      const BuildSystemRegistry& registry = BuildSystemRegistry::instance());
};

}  // namespace gridlock::core
