#pragma once

/**
 * @file SourceFileDialogFilters.hpp
 * @brief Shared QFileDialog filter builder for opening source, build, config, plugin, and text files.
 */

#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::core::utils {

/// @brief Named file-dialog filter category paired with its deduplicated glob/filename patterns.
struct SourceFilterGroup {
  QString label;
  QStringList patterns;
};

/// @brief Builds Qt QFileDialog filter strings covering all built-in and plugin-registered languages.
class SourceFileDialogFilters {
 public:
  /// @brief Returns ordered per-language/category filter groups (built-in + ABI v2.2 plugin languages).
  [[nodiscard]] static QVector<SourceFilterGroup> buildFilterGroups();

  /// @brief Returns a Qt `;;`-delimited filter string starting with `All Supported Source Files (...)`
  ///        and ending with `All Files (*)`.
  [[nodiscard]] static QString buildOpenSourceFileFilter();

  /// @brief Returns the normalized lowercase set of all built-in and plugin-registered file extensions (without `.`).
  [[nodiscard]] static QSet<QString> supportedExtensions();

  /// @brief Returns the set of built-in and plugin-registered exact filenames (e.g., `Makefile`, `BUILD`, `WORKSPACE`).
  [[nodiscard]] static QSet<QString> supportedExactFileNames();
};

}  // namespace gridlock::core::utils
