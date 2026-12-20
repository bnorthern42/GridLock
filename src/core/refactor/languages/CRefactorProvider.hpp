/**
 * @file CRefactorProvider.hpp
 * @brief Composition-based refactoring provider for C source and header files.
 */

#pragma once

#include "../ILanguageRefactorProvider.hpp"

#include <memory>
#include <vector>

namespace gridlock::core::refactor {

/**
 * @class CRefactorProvider
 * @brief Supplies lightweight text-safe C refactoring actions (such as // line comments) by
 *        composition without inheritance coupling to C++.
 */
class CRefactorProvider final : public ILanguageRefactorProvider {
 public:
  CRefactorProvider();
  ~CRefactorProvider() override = default;

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace gridlock::core::refactor
