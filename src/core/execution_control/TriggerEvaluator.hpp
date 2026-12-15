/// @file TriggerEvaluator.hpp
/// @brief Stateless evaluator for `TriggerScope`, conditional expressions, and `HitPolicy` trigger gates.

#pragma once

#include "EventPointTypes.hpp"

#include <functional>

namespace gridlock::core::execution {

/// @brief Runtime stop or hit context supplied when evaluating whether an event point fires.
struct TriggerContext {
  /// @brief Zero-based MPI rank that reached the probe.
  int rank = 0;
  /// @brief 1-based OS or debugger thread ID that reached the probe.
  int threadId = 1;
  /// @brief Callback evaluating an optional boolean debugger condition on `rank`.
  std::function<bool(const QString& conditionExpr, int rank)> evaluateCondition{};
  /// @brief Optional resolved source file path at the hit location.
  QString file{};
  /// @brief Optional resolved 1-based source line at the hit location.
  int line = 0;
  /// @brief Optional resolved function/symbol name at the hit location.
  QString function{};
};

/// @brief Structured gate decision returned by `TriggerEvaluator::evaluate()`.
struct TriggerDecision {
  /// @brief Candidate 1-based hit count (`spec.hitCount + 1` when `countIncremented`).
  uint64_t newHitCount = 0;
  /// @brief Diagnostic reason populated whenever `shouldFire` is false.
  QString skipReason;
  /// @brief True if `(rank, threadId)` matched `EventPointSpec::scope`.
  bool scopeMatched = false;
  /// @brief True if `EventPointSpec::condition` was empty or evaluated true.
  bool conditionMatched = false;
  /// @brief True if both scope and condition passed and the hit counter should increment.
  bool countIncremented = false;
  /// @brief True when `HitPolicy` also passed and the action pipeline should execute.
  bool shouldFire = false;
  /// @brief True when `HitPolicyKind::Once` fired and the caller must disable the event point.
  bool autoDisableAfterFire = false;
};

/// @brief Stateless gate evaluator enforcing strict short-circuit order.
/// @par Evaluation Pipeline
/// Evaluates in order: `enabled` -> `TriggerScope` -> conditional expression -> hit-count increment
/// -> `HitPolicy`.
class TriggerEvaluator {
 public:
  /// @brief Returns true when `(rank, threadId)` satisfies `scope`.
  /// @param scope Configured rank/thread scope filter.
  /// @param rank Zero-based MPI rank that hit the probe.
  /// @param threadId 1-based OS/debugger thread ID.
  /// @returns True if `(rank, threadId)` matches `scope`.
  [[nodiscard]] static bool matchesScope(const TriggerScope& scope, int rank, int threadId = 1) noexcept;

  /// @brief Evaluates `policy` against 1-based `candidateHitCount`.
  /// @param policy Configured hit-count policy.
  /// @param candidateHitCount 1-based hit count after incrementing.
  /// @param outAutoDisable Optional output set to `true` when `HitPolicyKind::Once` matches.
  /// @returns True if the policy allows firing on this hit.
  [[nodiscard]] static bool matchesHitPolicy(const HitPolicy& policy,
                                             uint64_t candidateHitCount,
                                             bool* outAutoDisable = nullptr) noexcept;

  /// @brief Runs the full trigger gate pipeline for `spec` against `ctx` without mutating `spec`.
  /// @param spec Event point specification to evaluate.
  /// @param ctx Runtime hit context and condition evaluator.
  /// @returns Structured decision describing scope, condition, hit-count, and fire outcome.
  [[nodiscard]] static TriggerDecision evaluate(const EventPointSpec& spec,
                                                const TriggerContext& ctx);
};

}  // namespace gridlock::core::execution
