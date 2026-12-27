/**
 * @file RefactorRegistry.cpp
 * @brief Implementation of language-agnostic RefactorRegistry lookup and provider ownership.
 */

#include "RefactorRegistry.hpp"
#include "languages/BuiltinRefactorProviders.hpp"

#include <QFileInfo>

#include <algorithm>
#include <utility>

namespace gridlock::core::refactor {

namespace {

QString normalizeLanguageId(QStringView raw) { return raw.trimmed().toString().toLower(); }

QString normalizeExtension(QStringView raw) {
  QString ext = raw.trimmed().toString().toLower();
  while (ext.startsWith(QLatin1Char('.'))) {
    ext.remove(0, 1);
  }
  return ext;
}

}  // namespace

RefactorRegistry& RefactorRegistry::sharedInstance() {
  static RefactorRegistry s_instance = []() {
    RefactorRegistry reg;
    registerBuiltinRefactorProviders(reg);
    return reg;
  }();
  return s_instance;
}

bool RefactorRegistry::registerProvider(std::unique_ptr<ILanguageRefactorProvider> provider) {
  if (!provider) return false;
  const QString langKey = normalizeLanguageId(provider->languageId());
  if (langKey.isEmpty()) return false;

  // If replacing an existing provider for the same languageId, remove stale index references first.
  if (ILanguageRefactorProvider* existing = m_byLanguage.value(langKey, nullptr)) {
    for (auto it = m_byExtension.begin(); it != m_byExtension.end();) {
      if (it.value() == existing) {
        it = m_byExtension.erase(it);
      } else {
        ++it;
      }
    }
    m_byLanguage.remove(langKey);
    m_providers.erase(
        std::remove_if(m_providers.begin(), m_providers.end(),
                       [existing](const std::unique_ptr<ILanguageRefactorProvider>& p) {
                         return p.get() == existing;
                       }),
        m_providers.end());
  } else {
    m_orderedLanguageIds.push_back(langKey);
  }

  ILanguageRefactorProvider* rawPtr = provider.get();
  m_providers.push_back(std::move(provider));
  m_byLanguage.insert(langKey, rawPtr);

  for (const QString& rawExt : rawPtr->supportedExtensions()) {
    const QString extKey = normalizeExtension(rawExt);
    if (!extKey.isEmpty()) {
      m_byExtension.insert(extKey, rawPtr);
    }
  }
  return true;
}

bool RefactorRegistry::unregisterProvider(QStringView languageId) {
  const QString langKey = normalizeLanguageId(languageId);
  if (langKey.isEmpty()) return false;
  ILanguageRefactorProvider* existing = m_byLanguage.value(langKey, nullptr);
  if (!existing) return false;
  for (auto it = m_byExtension.begin(); it != m_byExtension.end();) {
    if (it.value() == existing) {
      it = m_byExtension.erase(it);
    } else {
      ++it;
    }
  }
  m_byLanguage.remove(langKey);
  m_orderedLanguageIds.removeAll(langKey);
  m_providers.erase(
      std::remove_if(m_providers.begin(), m_providers.end(),
                     [existing](const std::unique_ptr<ILanguageRefactorProvider>& p) {
                       return p.get() == existing;
                     }),
      m_providers.end());
  return true;
}

const ILanguageRefactorProvider* RefactorRegistry::providerForLanguage(
    QStringView languageId) const noexcept {
  const QString key = normalizeLanguageId(languageId);
  if (key.isEmpty()) return nullptr;
  return m_byLanguage.value(key, nullptr);
}

const ILanguageRefactorProvider* RefactorRegistry::providerForExtension(
    QStringView extension) const noexcept {
  const QString key = normalizeExtension(extension);
  if (key.isEmpty()) return nullptr;
  return m_byExtension.value(key, nullptr);
}

const ILanguageRefactorProvider* RefactorRegistry::providerForContext(
    const LanguageContext& lang,
    QStringView filePath) const noexcept {
  if (!lang.languageId.trimmed().isEmpty()) {
    if (const ILanguageRefactorProvider* byLang = providerForLanguage(lang.languageId)) {
      return byLang;
    }
  }
  if (!filePath.trimmed().isEmpty()) {
    const QString suffix = QFileInfo(filePath.toString()).suffix();
    if (!suffix.isEmpty()) {
      return providerForExtension(suffix);
    }
  }
  return nullptr;
}

QStringList RefactorRegistry::registeredLanguages() const { return m_orderedLanguageIds; }

}  // namespace gridlock::core::refactor
