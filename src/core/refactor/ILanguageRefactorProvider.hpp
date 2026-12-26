/**
 * @file ILanguageRefactorProvider.hpp
 * @brief Pure language-provider interface composing polymorphic IRefactorAction instances.
 */

#pragma once

#include "RefactorAction.hpp"

#include <QString>
#include <QStringList>
#include <QStringView>

#include <memory>
#include <span>

namespace gridlock::core::refactor {

/**
 * @class ILanguageRefactorProvider
 * @brief Supplies the language identity, file extensions, and polymorphic action set supported
 *        for one language. Providers are pure planners: they never mutate buffers or call back
 *        into editors or language servers.
 */
class ILanguageRefactorProvider {
 public:
  virtual ~ILanguageRefactorProvider() = default;

  ILanguageRefactorProvider(const ILanguageRefactorProvider&) = delete;
  ILanguageRefactorProvider& operator=(const ILanguageRefactorProvider&) = delete;
  ILanguageRefactorProvider(ILanguageRefactorProvider&&) = delete;
  ILanguageRefactorProvider& operator=(ILanguageRefactorProvider&&) = delete;

  /** @brief Canonical language identifier (for example "cpp", "fortran", "python"). */
  [[nodiscard]] virtual QString languageId() const = 0;

  /** @brief Supported file extensions (with or without leading '.', case-insensitive). */
  [[nodiscard]] virtual QStringList supportedExtensions() const = 0;

  /** @brief Non-owning view of the polymorphic actions supplied by this language provider. */
  [[nodiscard]] virtual std::span<const std::shared_ptr<const IRefactorAction>> actions() const = 0;

  /**
   * @brief Normalizes an action ID, title, or LSP code-action kind into a canonical intent key
   *        for deduplicating overlapping live LSP actions against local AST actions.
   */
  [[nodiscard]] virtual QString canonicalActionIntent(QStringView idOrTitle,
                                                      QStringView lspKind = {}) const {
    (void)lspKind;
    QString s = idOrTitle.toString().trimmed().toLower();
    if (s.startsWith(QLatin1String("[lsp] ")) || s.startsWith(QLatin1String("[ast] "))) {
      s.remove(0, 6);
    }
    return s;
  }

 protected:
  ILanguageRefactorProvider() = default;
};

}  // namespace gridlock::core::refactor
