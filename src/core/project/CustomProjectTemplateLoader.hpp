/**
 * @file CustomProjectTemplateLoader.hpp
 * @brief Global TOML and optional sandboxed Lua custom project template loader and renderer.
 *
 * Loads user-defined project templates strictly from `<ConfigManager::configDirectory()>/templates/`
 * (never from arbitrary opened workspace directories). Supports TOML (`*.toml`) in all builds and
 * sandboxed Lua (`*.lua`) when compiled with `GRIDLOCK_HAS_LUA=1`.
 */

#pragma once

#include "ProjectScaffolder.hpp"

#include <QList>
#include <QString>
#include <QStringList>

namespace gridlock::core {

/// @brief Serialization format of a user-defined global project template.
enum class CustomTemplateFormat {
  Toml,
  Lua,
};

/// @brief Single static file entry declared inside a custom template.
struct CustomTemplateFileEntry {
  QString relativePath;
  QString content;
  QString sourcePath;
  bool executable = false;
};

/// @brief Parsed metadata and file entries for a user-defined project template.
struct CustomProjectTemplate {
  QString id;
  QString name;
  QString description;
  QString category = QStringLiteral("Custom");
  QString language;
  QString entryFile;
  QString defaultBinary;
  CustomTemplateFormat format = CustomTemplateFormat::Toml;
  QString sourceFilePath;
  QList<CustomTemplateFileEntry> staticFiles;
  bool hasLuaGenerator = false;
};

/// @brief Outcome of scanning `<global-config-dir>/templates/`.
struct CustomTemplateLoadReport {
  QList<CustomProjectTemplate> templates;
  QStringList warnings;
};

/// @brief Context passed into placeholder substitution and Lua `generate(ctx)` callbacks.
struct CustomTemplateRenderContext {
  QString projectName;
  QString targetId;
  QString projectDir;
  QString entryFile;
};

/// @brief Stateless loader, validator, and renderer for user-defined TOML/Lua project templates.
class CustomProjectTemplateLoader {
 public:
  /** @brief Returns `<ConfigManager::configDirectory()>/templates`. */
  [[nodiscard]] static QString globalTemplatesDirectory();

  /** @brief Returns true when @p rawId matches a reserved built-in template key. */
  [[nodiscard]] static bool isReservedBuiltInId(const QString& rawId);

  /**
   * @brief Validates that @p rawRelativePath is a safe project-relative output path
   *        (rejects empty, absolute, drive-letter, NUL-byte, and `..` traversal paths).
   */
  [[nodiscard]] static bool validateSafeRelativeOutputPath(const QString& rawRelativePath,
                                                           QString* errorOut = nullptr);

  /**
   * @brief Substitutes `{{project_name}}`, `{{target_id}}`, `{{project_dir}}`, and `{{entry_file}}`
   *        in @p input without executing shell commands.
   */
  [[nodiscard]] static QString substitutePlaceholders(const QString& input,
                                                      const CustomTemplateRenderContext& ctx);

  /**
   * @brief Scans @p templatesDir (default: `globalTemplatesDirectory()`) for `*.toml` and `*.lua`
   *        templates in deterministic alphabetical order.
   *
   * Duplicate-ID precedence rule:
   * - Built-in template IDs are reserved; custom templates colliding with a built-in ID are skipped
   *   with a non-fatal warning.
   * - Among custom templates, the first-loaded template (sorted by filename) wins; later duplicates
   *   are skipped with a non-fatal warning.
   */
  [[nodiscard]] static CustomTemplateLoadReport loadTemplatesFromDirectory(
      const QString& templatesDir = QString());

  /** @brief Finds a custom template by @p id inside @p templatesDir (default: global dir). */
  [[nodiscard]] static bool findTemplateById(const QString& id,
                                             CustomProjectTemplate* outTemplate,
                                             const QString& templatesDir = QString(),
                                             QString* warningOut = nullptr);

  /**
   * @brief Renders @p tmpl into validated `ScaffoldedFilePreview` entries using @p ctx.
   *        Returns false and writes @p errorOut if any path fails traversal validation or if
   *        a Lua generator errors.
   */
  [[nodiscard]] static bool renderTemplateFiles(const CustomProjectTemplate& tmpl,
                                                const CustomTemplateRenderContext& ctx,
                                                QList<ScaffoldedFilePreview>* outFiles,
                                                QString* errorOut = nullptr);
};

}  // namespace gridlock::core
