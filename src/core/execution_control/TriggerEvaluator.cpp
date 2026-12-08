/**
 * @file TriggerEvaluator.cpp
 * @brief Evaluates `TriggerScope`, optional condition expressions, and `HitPolicy`.
 */

#include "TriggerEvaluator.hpp"

#include <algorithm>

namespace gridlock::core::execution {

bool TriggerEvaluator::matchesScope(const TriggerScope& scope, int rank, int threadId) noexcept {
  switch (scope.kind) {
    case TriggerScopeKind::AllRanks:
      return true;
    case TriggerScopeKind::RankRange: {
      const int lo = (std::min)(scope.rangeStart, scope.rangeEnd);
      const int hi = (std::max)(scope.rangeStart, scope.rangeEnd);
      return rank >= lo && rank <= hi;
    }
    case TriggerScopeKind::RankList:
      return scope.ranks.contains(rank);
    case TriggerScopeKind::CurrentThread:
      return rank == scope.targetRank && threadId == scope.targetThreadId;
  }
  return false;
}

bool TriggerEvaluator::matchesHitPolicy(const HitPolicy& policy,
                                        uint64_t candidateHitCount,
                                        bool* outAutoDisable) noexcept {
  if (outAutoDisable) *outAutoDisable = false;
  if (candidateHitCount == 0) return false;

  switch (policy.kind) {
    case HitPolicyKind::Always:
      return true;
    case HitPolicyKind::EveryNthHit: {
      const uint64_t step = std::max<uint64_t>(1, policy.threshold);
      return (candidateHitCount % step) == 0;
    }
    case HitPolicyKind::AfterNthHit:
      return candidateHitCount > static_cast<uint64_t>(policy.threshold);
    case HitPolicyKind::Once:
      if (candidateHitCount == 1) {
        if (outAutoDisable) *outAutoDisable = true;
        return true;
      }
      return false;
  }
  return false;
}

TriggerDecision TriggerEvaluator::evaluate(const EventPointSpec& spec,
                                           const TriggerContext& ctx) {
  TriggerDecision dec;
  if (!spec.enabled) {
    dec.skipReason = QStringLiteral("disabled");
    return dec;
  }

  dec.scopeMatched = matchesScope(spec.scope, ctx.rank, ctx.threadId);
  if (!dec.scopeMatched) {
    dec.skipReason = QStringLiteral("scope_mismatch");
    return dec;
  }

  const QString cond = spec.condition.trimmed();
  if (!cond.isEmpty()) {
    dec.conditionMatched = ctx.evaluateCondition ? ctx.evaluateCondition(cond, ctx.rank) : true;
    if (!dec.conditionMatched) {
      dec.skipReason = QStringLiteral("condition_false");
      return dec;
    }
  } else {
    dec.conditionMatched = true;
  }

  dec.countIncremented = true;
  dec.newHitCount = spec.hitCount + 1;
  dec.shouldFire = matchesHitPolicy(spec.hitPolicy, dec.newHitCount, &dec.autoDisableAfterFire);
  if (!dec.shouldFire) {
    dec.skipReason = QStringLiteral("hit_policy_gated");
  }
  return dec;
}

}  // namespace gridlock::core::execution
