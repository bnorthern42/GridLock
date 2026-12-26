/**
 * @file ScopedRefactorAction.hpp
 * @brief Reusable `IRefactorAction` adapter centralizing read-only rejection, selection validation,
 *        language gating, cancellation handling, UTF-8 buffer materialization, and canonical
 *        `availabilityToErrorCode` mapping across built-in language providers.
 */

#pragma once

#include "../RefactorAction.hpp"
#include "../ast/PatchSet.hpp"

#include <QString>

#include <expected>
#include <functional>
#include <stop_token>
#include <string_view>

namespace gridlock::core::refactor {

/**
 * @class ScopedRefactorAction
 * @brief Shared polymorphic `IRefactorAction` implementation replacing duplicated per-provider
 *        lambda wrappers across Rust, Zig, Odin, and Assembly providers.
 */
class ScopedRefactorAction final : public IRefactorAction {
 public:
  using AvailFn = std::function<Availability(const RefactorContext&)>;
  using TitleFn = std::function<QString(const RefactorContext&)>;
  using PlanFn = std::function<PlanResult(std::string_view sourceUtf8,
                                          const RefactorContext& ctx,
                                          const ActionArguments& args,
                                          std::stop_token stop)>;

  ScopedRefactorAction(ActionDescriptor desc,
                       QString requiredLanguageId,
                       AvailFn availFn,
                       PlanFn planFn,
                       TitleFn titleFn = {});
  ~ScopedRefactorAction() override = default;

  [[nodiscard]] ActionDescriptor descriptor() const override;
  [[nodiscard]] QString displayTitle(const RefactorContext& ctx) const override;
  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override;
  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop = {}) const override;

  /** @brief Convenience availability predicate requiring a non-empty selection. */
  [[nodiscard]] static Availability requireNonEmptySelection(
      const RefactorContext& ctx,
      const QString& reason = QStringLiteral("Select an expression or statement first."));

  /** @brief Converts an AST `PatchSet` result directly into a `PlanResult`. */
  [[nodiscard]] static PlanResult patchToPlanResult(
      std::expected<ast::PatchSet, RefactorError>&& result);

 private:
  ActionDescriptor m_desc;
  QString m_requiredLanguageId;
  AvailFn m_availFn;
  PlanFn m_planFn;
  TitleFn m_titleFn;
};

}  // namespace gridlock::core::refactor
