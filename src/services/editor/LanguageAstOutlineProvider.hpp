/**
 * @file LanguageAstOutlineProvider.hpp
 * @brief Polymorphic AST symbol outline, sticky scope, ancestor range, and fold-span provider
 *        interface (`ILanguageAstOutlineProvider`) and thread-safe `LanguageAstOutlineRegistry`.
 */

#pragma once

#include "core/editor/AstOutline.hpp"
#include "core/editor/FoldTree.hpp"
#include "core/editor/PieceTable.hpp"
#include "core/editor/StickyScopeResolver.hpp"

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::services::editor {

/**
 * @class ILanguageAstOutlineProvider
 * @brief Pure-virtual language provider supplying AST symbols, sticky scopes, fold spans,
 *        and byte-offset ancestor chains for `TreeSitterService`.
 */
class ILanguageAstOutlineProvider {
 public:
  virtual ~ILanguageAstOutlineProvider() = default;

  /// @brief Canonical lowercase language IDs owned by this provider (e.g., `{"rust", "rs"}`).
  [[nodiscard]] virtual std::vector<std::string_view> languageIds() const = 0;

  /// @brief Returns true if this provider handles @p filePath or @p languageId.
  [[nodiscard]] virtual bool matches(std::string_view filePath,
                                     std::string_view languageId) const;

  /// @brief Extracts document symbols with 0-based lines and UTF-8 byte spans.
  [[nodiscard]] virtual std::vector<core::editor::AstSymbol> extractSymbols(
      const core::editor::PieceTable& table,
      std::string_view utf8Text,
      std::string_view languageId,
      std::string_view filePath = {}) const = 0;

  /// @brief Extracts enclosing sticky scope line ranges (default empty when unsupported).
  [[nodiscard]] virtual std::vector<core::editor::StickyScopeRange> extractScopes(
      const core::editor::PieceTable& table,
      std::string_view utf8Text,
      std::string_view languageId,
      std::string_view filePath = {}) const {
    (void)table;
    (void)utf8Text;
    (void)languageId;
    (void)filePath;
    return {};
  }

  /// @brief Extracts sorted, depth-annotated 0-based fold spans (default empty when unsupported).
  [[nodiscard]] virtual std::vector<core::editor::FoldSpan> extractFoldSpans(
      const core::editor::PieceTable& table,
      std::string_view utf8Text,
      std::string_view languageId,
      std::string_view filePath = {}) const {
    (void)table;
    (void)utf8Text;
    (void)languageId;
    (void)filePath;
    return {};
  }

  /// @brief Returns strictly monotonically expanding enclosing AST byte ranges at `byteOffset`.
  [[nodiscard]] virtual std::vector<core::editor::AstByteRange> ancestorsAtByteOffset(
      const core::editor::PieceTable& table,
      std::string_view utf8Text,
      size_t byteOffset,
      std::string_view languageId,
      std::string_view filePath = {}) const;
};

/**
 * @class LanguageAstOutlineRegistry
 * @brief Thread-safe registry mapping language IDs and file paths to `ILanguageAstOutlineProvider` instances.
 *
 * Pre-populates built-in adapters for C/C++/Fortran, Rust, Zig, Odin, and Assembly on first access.
 * Newly registered providers (including ABI v2.2 plugin adapters) take precedence over earlier ones
 * for matched extensions or language IDs without modifying `TreeSitterService`.
 */
class LanguageAstOutlineRegistry {
 public:
  /// @brief Returns the process-wide singleton registry pre-populated with built-in language providers.
  static LanguageAstOutlineRegistry& instance();

  LanguageAstOutlineRegistry();
  ~LanguageAstOutlineRegistry() = default;

  /// @brief Registers a provider (takes priority over earlier registrations on overlapping matches).
  void registerProvider(std::shared_ptr<const ILanguageAstOutlineProvider> provider);

  /// @brief Unregisters a previously registered provider instance by pointer identity.
  void unregisterProvider(const ILanguageAstOutlineProvider* provider);

  /// @brief Returns the highest-priority provider matching @p filePath or @p languageId, or `nullptr`.
  [[nodiscard]] std::shared_ptr<const ILanguageAstOutlineProvider> providerFor(
      std::string_view filePath,
      std::string_view languageId) const;

  /// @brief Returns the highest-priority provider matching lowercase @p languageId, or `nullptr`.
  [[nodiscard]] std::shared_ptr<const ILanguageAstOutlineProvider> providerForLanguageId(
      std::string_view languageId) const;

  /// @brief Returns true if any registered provider handles @p languageId.
  [[nodiscard]] bool hasProviderForLanguageId(std::string_view languageId) const;

 private:
  void registerBuiltinProviders();

  mutable std::mutex m_mutex;
  std::vector<std::shared_ptr<const ILanguageAstOutlineProvider>> m_providers;
};

}  // namespace gridlock::services::editor
