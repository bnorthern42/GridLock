/**
 * @file TriggerEvaluator.hpp
 * @brief Evaluates `TriggerScope` (`AllRanks`, `RankRange`, `RankList`, `CurrentThread`),
 *        conditional expressions, and `HitPolicy` (`Always`, `EveryNthHit`, `AfterNthHit`, `Once`).
 */

#pragma once

#include "EventPointTypes.hpp"

#include <functional>

namespace gridlock::core::execution {

/** @brief Runtime stop/hit context supplied when evaluating whether an event point fires. */
struct TriggerContext {
  int rank = 0;
  int threadId = 1;
  std::function<bool(const QString& conditionExpr, int rank)> evaluateCondition;
};

/** @brief Result of evaluating `TriggerEvaluator::evaluate` for a candidate hit. */
struct TriggerDecision {
  bool scopeMatched = false;
  bool conditionMatched = false;
  bool countIncremented = false;
  uint64_t newHitCount = 0;
  bool shouldFire = false;
  bool autoDisableAfterFire = false;
  QString skipReason;
};

/**
 * @class TriggerEvaluator
 * @brief Stateless evaluator for `TriggerScope`, optional condition expressions, and `HitPolicy`.
 */
class TriggerEvaluator {
 public:
  [[nodiscard]] static bool matchesScope(const TriggerScope& scope, int rank, int threadId = 1) noexcept;

  [[nodiscard]] static bool matchesHitPolicy(const HitPolicy& policy,
                                             uint64_t candidateHitCount,
                                             bool* outAutoDisable = nullptr) noexcept;

  [[nodiscard]] static TriggerDecision evaluate(const EventPointSpec& spec,
                                                const TriggerContext& ctx);
};

}  // namespace gridlock::core::execution
