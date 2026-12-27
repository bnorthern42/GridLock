/**
 * @file RefactorRegistry.hpp
 * @brief Language-agnostic registry mapping language IDs and extensions to ILanguageRefactorProvider.
 */

#pragma once

#include "ILanguageRefactorProvider.hpp"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QStringView>

#include <memory>
#include <vector>

namespace gridlock::core::refactor {

/**
 * @class RefactorRegistry
 * @brief Stores language refactoring providers with zero hardcoded language switches so future
 *        languages plug in without modifying core routing code.
 */
class RefactorRegistry final {
 public:
  /** @brief Returns the process-shared registry pre-populated with built-in providers. */
  [[nodiscard]] static RefactorRegistry& sharedInstance();

  RefactorRegistry() = default;
  ~RefactorRegistry() = default;

  RefactorRegistry(const RefactorRegistry&) = delete;
  RefactorRegistry& operator=(const RefactorRegistry&) = delete;
  RefactorRegistry(RefactorRegistry&&) noexcept = default;
  RefactorRegistry& operator=(RefactorRegistry&&) noexcept = default;

  /**
   * @brief Registers @p provider by its canonical languageId() and supportedExtensions().
   *        Returns false if @p provider is null or has an empty languageId().
   */
  bool registerProvider(std::unique_ptr<ILanguageRefactorProvider> provider);

  /** @brief Unregisters a provider by canonical @p languageId. Returns true if removed. */
  bool unregisterProvider(QStringView languageId);

  /** @brief Looks up a provider by language ID (case-insensitive); returns nullptr if unregistered. */
  [[nodiscard]] const ILanguageRefactorProvider* providerForLanguage(
      QStringView languageId) const noexcept;

  /** @brief Looks up a provider by file extension (with or without leading '.'); nullptr if none. */
  [[nodiscard]] const ILanguageRefactorProvider* providerForExtension(
      QStringView extension) const noexcept;

  /**
   * @brief Resolves a provider for @p lang and optional @p filePath (languageId first, then suffix).
   *        Returns nullptr cleanly for unregistered languages.
   */
  [[nodiscard]] const ILanguageRefactorProvider* providerForContext(
      const LanguageContext& lang,
      QStringView filePath = {}) const noexcept;

  /** @brief Returns all registered canonical language IDs in registration order. */
  [[nodiscard]] QStringList registeredLanguages() const;

 private:
  std::vector<std::unique_ptr<ILanguageRefactorProvider>> m_providers;
  QStringList m_orderedLanguageIds;
  QHash<QString, ILanguageRefactorProvider*> m_byLanguage;
  QHash<QString, ILanguageRefactorProvider*> m_byExtension;
};

}  // namespace gridlock::core::refactor
