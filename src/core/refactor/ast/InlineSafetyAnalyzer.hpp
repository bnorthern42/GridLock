/**
 * @file InlineSafetyAnalyzer.hpp
 * @brief Semantic safety analyzer for variable/constant/function inlining: side-effect detection,
 *        multi-use temporary binding checks, deterministic alpha-renaming for name capture,
 *        and early-return / `defer` / drop-scope risk diagnostics.
 */

#pragma once

#include "AstArena.hpp"
#include "ScopeGraph.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::ast {

/** @brief Category of semantic risk discovered before inlining a variable or callee. */
enum class InlineRiskKind : std::uint8_t {
  MultiUseSideEffectArg,
  NameCapture,
  EarlyReturn,
  MultipleReturns,
  DeferOrDropScopeShift,
  ErrorPropagationMismatch,
  MutatedParameter,
};

/** @brief Deterministic alpha-rename suggestion preventing lexical capture at the inline site. */
struct InlineAlphaRename {
  std::string originalName;
  std::string renamedName;
  std::vector<SyntaxSpan> occurrences;
};

/** @brief Input parameters describing a variable or function inline operation to validate. */
struct InlineSafetyRequest {
  const AstArena* arena = nullptr;
  const ScopeGraph* scopeGraph = nullptr;
  NodeId bodyOrInitializerNode = kInvalidNodeId;
  NodeId targetUseSiteNode = kInvalidNodeId;
  ScopeId targetScope = kInvalidScopeId;
  std::vector<NodeId> paramNodes;
  std::vector<NodeId> argNodes;
  std::size_t useCount = 1;
  bool targetAllowsErrorPropagation = true;
  std::vector<std::string_view> reservedKeywords;
};

/** @brief Structured inline safety verdict, temp-binding indices, alpha-renames, and warnings. */
struct InlineSafetyResult {
  bool canInlineDirectly = true;
  bool requiresTempBindings = false;
  bool refused = false;
  std::vector<std::size_t> tempBindingParamIndices;
  std::vector<InlineAlphaRename> alphaRenames;
  std::vector<InlineRiskKind> risks;
  std::vector<std::string> warnings;
};

/** @brief Returns true if AST subtree @p exprNode may perform observable side effects. */
[[nodiscard]] bool expressionHasSideEffects(const AstArena& arena, NodeId exprNode);

/** @brief Evaluates inline safety for variable/constant or function call substitution. */
[[nodiscard]] InlineSafetyResult analyzeInlineSafety(const InlineSafetyRequest& request);

}  // namespace gridlock::core::refactor::ast
