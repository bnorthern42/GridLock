/**
 * @file RefactorService.hpp
 * @brief Orchestrates provider lookup, action availability checks, cooperative cancellation,
 *        and preflight RefactorValidator verification before returning RefactorPlans.
 */

#pragma once

#include "RefactorRegistry.hpp"
#include "RefactorValidator.hpp"

#include <QStringView>

#include <stop_token>
#include <vector>

namespace gridlock::core::refactor {

/** @brief Paired action descriptor and live availability evaluation for UI/command menus. */
struct ActionStatus {
  ActionDescriptor descriptor;
  Availability availability;
};

/**
 * @class RefactorService
 * @brief Coordinates refactoring discovery and planning through RefactorRegistry and
 *        RefactorValidator without owning buffers or hardcoding any language logic.
 */
class RefactorService final {
 public:
  explicit RefactorService(const RefactorRegistry& registry) noexcept : m_registry(&registry) {}

  /** @brief Lists all actions offered for @p ctx with evaluated availability (enforcing readOnly). */
  [[nodiscard]] std::vector<ActionStatus> listActions(const RefactorContext& ctx) const;

  /** @brief Evaluates availability for a single @p actionId in @p ctx. */
  [[nodiscard]] Availability checkAvailability(const RefactorContext& ctx,
                                               QStringView actionId) const;

  /**
   * @brief Resolves @p actionId, checks availability, executes planning with @p stop, and
   *        validates the returned plan via RefactorValidator before returning it to callers.
   */
  [[nodiscard]] PlanResult planAction(
      const RefactorContext& ctx,
      QStringView actionId,
      const ActionArguments& args = NoArgs{},
      std::stop_token stop = {},
      const RefactorValidator::SnapshotLookup& extraSnapshots = {}) const;

 private:
  [[nodiscard]] const IRefactorAction* findAction(const RefactorContext& ctx,
                                                  QStringView actionId) const;

  const RefactorRegistry* m_registry = nullptr;
};

}  // namespace gridlock::core::refactor
