/**
 * @file CppRefactorProvider.hpp
 * @brief Composition-based refactoring provider for C++ source and header files.
 */

#pragma once

#include "../ILanguageRefactorProvider.hpp"

#include <memory>
#include <vector>

namespace gridlock::core::refactor {

/**
 * @class CppRefactorProvider
 * @brief Supplies lightweight text-safe C++ refactoring actions independently via composition
 *        (does not inherit from CRefactorProvider).
 */
class CppRefactorProvider final : public ILanguageRefactorProvider {
 public:
  CppRefactorProvider();
  ~CppRefactorProvider() override = default;

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace gridlock::core::refactor
