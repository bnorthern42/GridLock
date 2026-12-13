// Stateless evaluator for `TriggerScope`, conditional expressions, and
// `HitPolicy` trigger gates.

#pragma once

#include "EventPointTypes.hpp"

#include <functional>

namespace gridlock::core::execution {

// Runtime stop or hit context supplied when evaluating whether an event point
// fires.
struct TriggerContext {
  // Zero-based MPI rank that reached the probe.
  int rank = 0;
  // 1-based OS or debugger thread ID that reached the probe.
  int threadId = 1;
  // Callback evaluating an optional boolean debugger condition on `rank`.
  std::function<bool(const QString& conditionExpr, int rank)> evaluateCondition;
};

// Structured gate decision returned by `TriggerEvaluator::evaluate()`.
struct TriggerDecision {
  // True if `(rank, threadId)` matched `EventPointSpec::scope`.
  bool scopeMatched = false;
  // True if `EventPointSpec::condition` was empty or evaluated true.
  bool conditionMatched = false;
  // True if both scope and condition passed and the hit counter should
  // increment.
  bool countIncremented = false;
  // Candidate 1-based hit count (`spec.hitCount + 1` when `countIncremented`).
  uint64_t newHitCount = 0;
  // True when `HitPolicy` also passed and the action pipeline should execute.
  bool shouldFire = false;
  // True when `HitPolicyKind::Once` fired and the caller must disable the event
  // point.
  bool autoDisableAfterFire = false;
  // Diagnostic reason populated whenever `shouldFire` is false.
  QString skipReason;
};

// Stateless gate evaluator enforcing strict short-circuit order: enabled ->
// `TriggerScope` -> conditional expression -> hit-count increment ->
// `HitPolicy`.
class TriggerEvaluator {
 public:
  // Returns true when `(rank, threadId)` satisfies `scope`.
  [[nodiscard]] static bool matchesScope(const TriggerScope& scope, int rank, int threadId = 1) noexcept;

  // Evaluates `policy` against 1-based `candidateHitCount`, setting
  // `*outAutoDisable = true` when `HitPolicyKind::Once` matches.
  [[nodiscard]] static bool matchesHitPolicy(const HitPolicy& policy,
                                             uint64_t candidateHitCount,
                                             bool* outAutoDisable = nullptr) noexcept;

  // Runs the full trigger gate pipeline for `spec` against `ctx` without
  // mutating `spec`.
  [[nodiscard]] static TriggerDecision evaluate(const EventPointSpec& spec,
                                                const TriggerContext& ctx);
};

}  // namespace gridlock::core::execution
