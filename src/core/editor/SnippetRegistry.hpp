/**
 * @file SnippetRegistry.hpp
 * @brief Curated built-in C/C++/Fortran/HPC/Lua live templates and `~/.config/gridlock/snippets/` loader.
 */

#pragma once

#include <QString>
#include <QVector>

namespace gridlock::core::editor {

struct SnippetTemplate {
  QString prefix;
  QString label;
  QString description;
  QString body;
  QString language;  ///< `"cpp"`, `"fortran"`, `"lua"`, or `"all"`.
};

class SnippetRegistry {
 public:
  /// @brief Returns built-in snippets for `language` (`"cpp"`, `"fortran"`, `"lua"`).
  [[nodiscard]] static QVector<SnippetTemplate> builtInSnippets(const QString& language);

  /// @brief Loads optional JSON user snippets from `directoryPath` (defaults to `~/.config/gridlock/snippets`).
  [[nodiscard]] static QVector<SnippetTemplate> loadUserSnippets(
      const QString& language,
      const QString& directoryPath = QString());

  /// @brief Returns built-in + user snippets matching `prefix` for `filePath`'s detected language.
  [[nodiscard]] static QVector<SnippetTemplate> matchingSnippetsForFile(
      const QString& filePath,
      const QString& prefix,
      const QString& userSnippetsDir = QString());

  /// @brief Maps a file extension to `"cpp"`, `"fortran"`, `"lua"`, or empty string.
  [[nodiscard]] static QString languageKeyForFile(const QString& filePath);
};

}  // namespace gridlock::core::editor
