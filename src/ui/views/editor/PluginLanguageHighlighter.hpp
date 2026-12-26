/**
 * @file PluginLanguageHighlighter.hpp
 * @brief Theme-mapped semantic token formatting and embedded language-injection composition
 *        for ABI v2.2 plugin highlight providers (works identically when `GRIDLOCK_HAS_TREESITTER=0`).
 */

#pragma once

#include "services/editor/TreeSitterService.hpp"
#include "core/plugins/language/LanguageProviderRegistry.hpp"

#include <QColor>
#include <QList>
#include <QTextCharFormat>
#include <QTextLayout>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace gridlock::services::editor {

/**
 * @class PluginLanguageHighlighter
 * @brief Converts ABI v2.2 `PluginDocumentDataResult` semantic spans and nested language
 *        injections into theme-derived per-line `QTextLayout::FormatRange` vectors.
 */
class PluginLanguageHighlighter {
 public:
  /**
   * @brief Resolves a generic `gridlock_semantic_token_e` + `gridlock_span_style_flags_e`
   *        into a `QTextCharFormat` using only theme-derived palette colors (zero hardcoded hex).
   */
  [[nodiscard]] static QTextCharFormat formatForSemanticToken(
      uint16_t tokenKind,
      uint16_t styleFlags,
      const SyntaxPalette& palette,
      const QColor& defaultForeground);

  /**
   * @brief Lexes an embedded language snippet using `TreeSitterLexer` (plus lightweight built-in
   *        lexers for common injection aliases such as `python`, `sh`, `json`, `cmake`, `sql`),
   *        working identically whether `GRIDLOCK_HAS_TREESITTER` is `0` or `1`.
   */
  [[nodiscard]] static std::vector<std::vector<HighlightSpan>> lexEmbeddedSnippet(
      std::string_view snippetUtf8,
      std::string_view langId);

  /**
   * @brief Composes per-line `QTextLayout::FormatRange` spans for `utf8Text` from validated
   *        plugin `result`, layering nested language injections strictly inside each
   *        injection's `[startByte, endByte)` range when `enableInjections` is true.
   */
  [[nodiscard]] static std::vector<QList<QTextLayout::FormatRange>> buildLineFormats(
      std::string_view utf8Text,
      const core::plugins::PluginDocumentDataResult& result,
      const SyntaxPalette& palette,
      const QColor& defaultForeground,
      bool enableInjections = true);
};

/**
 * @class PluginLanguageAstOutlineAdapter
 * @brief Bridges an ABI v2.2 `core::plugins::LanguageProviderRegistry` into
 *        `LanguageAstOutlineRegistry` via `ILanguageAstOutlineProvider` without coupling
 *        `gridlock_editor_services` to `gridlock_plugins`.
 */
class PluginLanguageAstOutlineAdapter final : public ILanguageAstOutlineProvider {
 public:
  explicit PluginLanguageAstOutlineAdapter(
      const core::plugins::LanguageProviderRegistry* registry) noexcept
      : m_registry(registry) {}

  [[nodiscard]] std::vector<std::string_view> languageIds() const override { return {}; }
  [[nodiscard]] bool matches(std::string_view filePath,
                             std::string_view languageId) const override;
  [[nodiscard]] std::vector<core::editor::AstSymbol> extractSymbols(
      const core::editor::PieceTable& table,
      std::string_view utf8Text,
      std::string_view languageId,
      std::string_view filePath = {}) const override;
  [[nodiscard]] std::vector<core::editor::FoldSpan> extractFoldSpans(
      const core::editor::PieceTable& table,
      std::string_view utf8Text,
      std::string_view languageId,
      std::string_view filePath = {}) const override;

 private:
  const core::plugins::LanguageProviderRegistry* m_registry = nullptr;
};

}  // namespace gridlock::services::editor
