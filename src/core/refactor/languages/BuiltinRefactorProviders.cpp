/**
 * @file BuiltinRefactorProviders.cpp
 * @brief Implementation of registerBuiltinRefactorProviders().
 */

#include "BuiltinRefactorProviders.hpp"
#include "../ILanguageRefactorProvider.hpp"
#include "../RefactorRegistry.hpp"
#include "AsmRefactorProvider.hpp"
#include "CRefactorProvider.hpp"
#include "CppRefactorProvider.hpp"
#include "FortranRefactorProvider.hpp"
#include "LineCommentAction.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace gridlock::core::refactor {

namespace {

class SlashLineCommentProvider final : public ILanguageRefactorProvider {
 public:
  SlashLineCommentProvider(QString langId, QStringList extensions)
      : m_languageId(std::move(langId)),
        m_extensions(std::move(extensions)) {
    m_actions.push_back(std::make_shared<LineCommentAction>(QByteArrayLiteral("//")));
  }

  [[nodiscard]] QString languageId() const override { return m_languageId; }
  [[nodiscard]] QStringList supportedExtensions() const override { return m_extensions; }
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override {
    return m_actions;
  }

 private:
  QString m_languageId;
  QStringList m_extensions;
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace

void registerBuiltinRefactorProviders(RefactorRegistry& registry) {
  registry.registerProvider(std::make_unique<CRefactorProvider>());
  registry.registerProvider(std::make_unique<CppRefactorProvider>());
  registry.registerProvider(std::make_unique<FortranRefactorProvider>());
  registry.registerProvider(std::make_unique<AsmRefactorProvider>());
  registry.registerProvider(std::make_unique<SlashLineCommentProvider>(
      QStringLiteral("odin"), QStringList{QStringLiteral(".odin")}));
  registry.registerProvider(std::make_unique<SlashLineCommentProvider>(
      QStringLiteral("rust"), QStringList{QStringLiteral(".rs")}));
  registry.registerProvider(std::make_unique<SlashLineCommentProvider>(
      QStringLiteral("zig"), QStringList{QStringLiteral(".zig"), QStringLiteral(".zon")}));
}

}  // namespace gridlock::core::refactor
