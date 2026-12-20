/**
 * @file AsmRefactorProvider.hpp
 * @brief Dialect-aware composition-based refactoring provider for Assembly files.
 */

#pragma once

#include "../ILanguageRefactorProvider.hpp"

#include <QByteArray>
#include <QStringView>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace gridlock::core::refactor {

/** @brief Explicitly resolved Assembly comment syntax dialect (never guessed). */
enum class AsmDialect : std::uint8_t {
  Unknown,
  X86Gas,
  X86NasmMasm,
  Arm32Gas,
  AArch64Gas,
};

/**
 * @class AsmRefactorProvider
 * @brief Supplies Assembly refactoring actions using explicit dialect/target-triple resolution.
 *        Returns AvailabilityState::Ambiguous whenever the assembly dialect is unknown rather
 *        than guessing a comment prefix.
 */
class AsmRefactorProvider final : public ILanguageRefactorProvider {
 public:
  AsmRefactorProvider();
  ~AsmRefactorProvider() override = default;

  [[nodiscard]] QString languageId() const override;
  [[nodiscard]] QStringList supportedExtensions() const override;
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override;

  /**
   * @brief Resolves the explicit assembly dialect from @p lang (and .nasm suffix if unambiguous).
   *        Returns AsmDialect::Unknown whenever dialect/architecture is ambiguous.
   */
  [[nodiscard]] static AsmDialect resolveDialect(const LanguageContext& lang,
                                                 QStringView filePath = {});

  /**
   * @brief Returns the exact line-comment prefix for @p dialect, or std::nullopt when Unknown.
   */
  [[nodiscard]] static std::optional<QByteArray> commentPrefixForDialect(
      AsmDialect dialect) noexcept;

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

}  // namespace gridlock::core::refactor
