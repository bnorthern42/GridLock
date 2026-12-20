/**
 * @file FortranRefactorProvider.hpp
 * @brief Composition-based refactoring provider for free-form and fixed-form Fortran files.
 */

#pragma once

#include "../ILanguageRefactorProvider.hpp"

#include <QStringView>

#include <memory>
#include <vector>

namespace gridlock::core::refactor {

/**
 * @class FortranRefactorProvider
 * @brief Composes LineCommentAction("!") for free-form Fortran and preserves the column-1
 *        comment rule (! or C in column 1 without shifting columns 2-72) for fixed-form hints.
 */
class FortranRefactorProvider final : public ILanguageRefactorProvider {
 public:
  FortranRefactorProvider();
  ~FortranRefactorProvider() override = default;

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;

  /**
   * @brief Returns true when @p lang and @p filePath indicate fixed-form Fortran.
   */
  [[nodiscard]] static bool isFixedForm(const LanguageContext& lang,
                                        QStringView filePath = {}) noexcept;

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace gridlock::core::refactor
