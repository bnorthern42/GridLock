/**
 * @file ShellRefactorProvider.hpp
 * @brief Lightweight refactor provider supplying `#` line-comment toggling for Unix shell scripts.
 */

#pragma once

#include "../ILanguageRefactorProvider.hpp"

#include <memory>
#include <vector>

namespace gridlock::core::refactor {

/**
 * @class ShellRefactorProvider
 * @brief Supplies `#` line-comment toggling across POSIX/Bash/Zsh/Ksh/Dash, Fish, and Csh/Tcsh.
 */
class ShellRefactorProvider final : public ILanguageRefactorProvider {
 public:
  ShellRefactorProvider();
  ~ShellRefactorProvider() override = default;

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace gridlock::core::refactor
