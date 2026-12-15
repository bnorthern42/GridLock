/**
 * @file HeaderSourceSwitcher.hpp
 * @brief Fast C/C++ header/source companion resolver (`clangd` `textDocument/switchSourceHeader`
 *        with deterministic workspace `include/` <-> `src/` and open-tab fallback).
 */

#pragma once

#include <QString>
#include <QStringList>

namespace gridlock::services::editor {

class HeaderSourceSwitcher {
 public:
  /// @brief Returns true if `filePath` has a recognized C/C++ header extension.
  [[nodiscard]] static bool isHeaderFile(const QString& filePath);

  /// @brief Returns true if `filePath` has a recognized C/C++ source extension.
  [[nodiscard]] static bool isSourceFile(const QString& filePath);

  /**
   * @brief Resolves the companion header or source file for `filePath`.
   * @param filePath Active C/C++ source or header path.
   * @param workspaceRoot Optional workspace root directory for `include/` <-> `src/` mirror scans.
   * @param openFilePaths Currently open editor tab paths (checked before filesystem scans).
   * @param queryClangd When true and `clangd` is running, queries `textDocument/switchSourceHeader` first.
   * @return Canonical/absolute companion path, or empty string if none exists.
   */
  [[nodiscard]] static QString resolveCompanion(const QString& filePath,
                                                const QString& workspaceRoot = QString(),
                                                const QStringList& openFilePaths = {},
                                                bool queryClangd = true);
};

}  // namespace gridlock::services::editor
