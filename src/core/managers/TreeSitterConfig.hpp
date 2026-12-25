/**
 * @file TreeSitterConfig.hpp
 * @brief Schema and effective-policy helpers for `[treesitter]` and `[treesitter.languages.<id>]`.
 */

#pragma once

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace gridlock::core {

/** @brief Effective syntax highlighting engine selected for a buffer. */
enum class TreeSitterHighlightMode : uint8_t {
  TreeSitter = 0,
  LexicalFallback = 1,
  Plain = 2,
};

/** @brief Per-language `[treesitter.languages.<id>]` configuration entry. */
struct TreeSitterLanguageConfig {
  QString id;
  bool enabled = true;
  bool highlight = true;
  std::optional<bool> injections;
  std::optional<bool> folds;
  std::optional<bool> indents;
  QStringList extensions;
  QString grammarPath;
  QString queryDir;

  bool operator==(const TreeSitterLanguageConfig&) const = default;
};

/** @brief Global `[treesitter]` configuration with sparse per-language overrides. */
struct TreeSitterConfig {
  bool enabled = true;
  bool highlight = true;
  bool injections = true;
  bool folds = true;
  bool indents = false;
  int maxFileSizeKb = 1024;
  QString onMissingGrammar = QStringLiteral("fallback");
  bool preferLspSemantic = true;
  QStringList grammarDirs;
  QMap<QString, TreeSitterLanguageConfig> languageOverrides;

  bool operator==(const TreeSitterConfig&) const = default;

  /** @brief Returns built-in language defaults for all supported language IDs. */
  [[nodiscard]] static QVector<TreeSitterLanguageConfig> builtInLanguages();

  /** @brief Normalizes a language identifier to trimmed lowercase. */
  [[nodiscard]] static QString normalizeLanguageId(const QString& raw);

  /** @brief Normalizes extensions to trimmed, deduplicated lowercase with a leading `.`. */
  [[nodiscard]] static QStringList normalizeExtensions(const QStringList& raw);

  /** @brief Normalizes `on_missing_grammar` to `"fallback"` or `"plain"`. */
  [[nodiscard]] static QString normalizeOnMissingGrammar(const QString& raw);

  /** @brief Returns the built-in default entry for @p langId, if known. */
  [[nodiscard]] static std::optional<TreeSitterLanguageConfig> builtInLanguage(const QString& langId);

  /** @brief Returns true when @p candidate matches the built-in default for its language ID. */
  [[nodiscard]] static bool matchesBuiltInDefault(const TreeSitterLanguageConfig& candidate);

  /** @brief Returns the effective merged config for @p langId (built-in default overlaid by any user override). */
  [[nodiscard]] TreeSitterLanguageConfig effectiveLanguageConfig(const QString& langId) const;

  /** @brief Returns true when Tree-sitter parsing is enabled globally and for @p langId. */
  [[nodiscard]] bool effectiveParsingEnabled(const QString& langId) const;

  /** @brief Returns true when Tree-sitter highlighting is enabled globally and for @p langId. */
  [[nodiscard]] bool effectiveHighlightEnabled(const QString& langId) const;

  /** @brief Returns true when embedded language injections are enabled for @p langId. */
  [[nodiscard]] bool effectiveInjectionsEnabled(const QString& langId) const;

  /** @brief Returns true when AST code folding is enabled for @p langId. */
  [[nodiscard]] bool effectiveFoldsEnabled(const QString& langId) const;

  /** @brief Returns true when Tree-sitter auto-indent is enabled for @p langId. */
  [[nodiscard]] bool effectiveIndentsEnabled(const QString& langId) const;

  /** @brief Returns true when @p byteLength exceeds `maxFileSizeKb * 1024`. */
  [[nodiscard]] bool exceedsMaxFileSize(size_t byteLength) const noexcept;

  /**
   * @brief Resolves whether a buffer uses Tree-sitter, built-in lexical fallback, or plain text.
   *
   * - Explicit highlight disable (`!highlight || !lang.highlight`) returns `Plain` while leaving
   *   `effectiveParsingEnabled` / `effectiveFoldsEnabled` intact.
   * - Missing/disabled grammar or `byteLength > maxFileSizeKb * 1024` follows `onMissingGrammar`
   *   (`"fallback"` -> `LexicalFallback`, `"plain"` -> `Plain`).
   */
  [[nodiscard]] TreeSitterHighlightMode resolveHighlightMode(const QString& langId,
                                                             size_t byteLength,
                                                             bool grammarAvailable) const;

  /** @brief Resolves a canonical language ID from @p filePath using user-overridden extensions first, then built-ins. */
  [[nodiscard]] QString languageIdForPath(const QString& filePath) const;
};

}  // namespace gridlock::core
