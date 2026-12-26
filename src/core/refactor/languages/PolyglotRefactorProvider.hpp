/**
 * @file PolyglotRefactorProvider.hpp
 * @brief Conservative, undo-safe lexical refactoring providers for Rust, Zig, and Odin.
 */

#pragma once

#include "../ILanguageRefactorProvider.hpp"
#include "PolyglotLexicalUtils.hpp"

#include <QString>
#include <QStringList>
#include <QStringView>

#include <memory>
#include <span>
#include <vector>

namespace gridlock::core::refactor {

/**
 * @class PolyglotRefactorProvider
 * @brief Composition-based refactoring provider supplying safe lexical actions for
 *        Rust (`.rs`), Zig (`.zig`, `.zon`), or Odin (`.odin`).
 */
class PolyglotRefactorProvider final : public ILanguageRefactorProvider {
 public:
  static constexpr QStringView kRenameLocalActionId = u"refactor.rename_local";
  static constexpr QStringView kExtractVariableActionId = u"refactor.extract_variable";
  static constexpr QStringView kExtractFunctionActionId = u"refactor.extract_function";

  PolyglotRefactorProvider(PolyglotLexMode mode, QString languageId, QStringList extensions);
  ~PolyglotRefactorProvider() override = default;

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;

  [[nodiscard]] static std::unique_ptr<ILanguageRefactorProvider> createRustProvider();
  [[nodiscard]] static std::unique_ptr<ILanguageRefactorProvider> createZigProvider();
  [[nodiscard]] static std::unique_ptr<ILanguageRefactorProvider> createOdinProvider();

 private:
  QString m_languageId;
  QStringList m_extensions;
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace gridlock::core::refactor
