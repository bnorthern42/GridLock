#pragma once

/**
 * @file ProjectLanguageDetector.hpp
 * @brief Deterministic folder-first project language detection, filename extension resolution,
 *        and language-appropriate starter templates for ProjectExplorerWidget file creation.
 */

#include <QByteArray>
#include <QFileInfo>
#include <QString>

#include <cstdint>

namespace gridlock::ui {

/**
 * @enum ExplorerProjectLanguage
 * @brief Primary programming language detected for a Project Explorer directory subtree.
 */
enum class ExplorerProjectLanguage : uint8_t {
  Unknown = 0,
  Odin,
  Zig,
  Rust,
  Fortran,
  C,
  Cpp,
};

/**
 * @struct DetectedProjectLanguage
 * @brief Resolved built-in or ABI v2.2 plugin-registered language identity for a directory subtree.
 */
struct DetectedProjectLanguage {
  ExplorerProjectLanguage builtin = ExplorerProjectLanguage::Unknown;
  QString languageId;
  QString displayName;
  QString primaryExtension;

  [[nodiscard]] bool isKnown() const noexcept {
    return builtin != ExplorerProjectLanguage::Unknown || !languageId.isEmpty();
  }
};

/**
 * @brief Detects the dominant project language for @p targetPath by walking upward up to @p workspaceRoot.
 *
 * At each directory level (nearest decisive level wins):
 * 1. Strong project manifests (`ols.json`, `build.zig`/`build.zig.zon`, `Cargo.toml`, `fpm.toml`).
 * 2. Direct source file extensions in that directory (ignoring build/cache directories).
 * 3. Generic build manifests (`CMakeLists.txt`, `meson.build`, `Makefile`, `BUILD.bazel`,
 *    `compile_commands.json`) paired with shallow child source inspection as a weak fallback.
 */
[[nodiscard]] ExplorerProjectLanguage detectDirectoryLanguage(const QString& targetPath,
                                                              const QString& workspaceRoot = QString());

/**
 * @brief Detects the dominant built-in or plugin-registered language for @p targetPath.
 */
[[nodiscard]] DetectedProjectLanguage detectDirectoryLanguageInfo(
    const QString& targetPath,
    const QString& workspaceRoot = QString());

/**
 * @brief Resolves a user-entered filename against an optional @p defaultExtension.
 *
 * Honors explicit extensions verbatim (never double-appending e.g. `ffi.c.odin`) and preserves
 * dotfiles (e.g. `.editorconfig`, `.gitignore`). Appends @p defaultExtension only when non-empty
 * and the entered base name has no extension.
 */
[[nodiscard]] QString resolveNewFileName(const QString& rawInput, const QString& defaultExtension);

/**
 * @brief Generates a minimal, syntactically valid starter stub for @p targetInfo based on its extension.
 */
[[nodiscard]] QByteArray starterTemplateForFile(const QFileInfo& targetInfo);

}  // namespace gridlock::ui
