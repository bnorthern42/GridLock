/**
 * @file MakefileRefactorProvider.hpp
 * @brief Full AST-backed GNU Make / Makefile `ILanguageRefactorProvider`.
 */

#pragma once

#include "../ILanguageRefactorProvider.hpp"

#include <memory>
#include <vector>

namespace gridlock::core::refactor::makefile {

class MakefileRefactorProvider final : public ILanguageRefactorProvider {
 public:
  MakefileRefactorProvider();
  ~MakefileRefactorProvider() override = default;

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace gridlock::core::refactor::makefile
