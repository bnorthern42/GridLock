/**
 * @file InlineSafetyAnalyzer.cpp
 * @brief Implementation of side-effect analysis, temporary-binding checks, name-capture
 *        alpha-renaming, and `defer`/early-return risk reporting for inlining refactors.
 */

#include "InlineSafetyAnalyzer.hpp"
#include "CodeFormatHelpers.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace gridlock::core::refactor::ast {

namespace {

void appendUniqueRisk(std::vector<InlineRiskKind>& risks, InlineRiskKind kind) {
  if (std::find(risks.begin(), risks.end(), kind) == risks.end()) {
    risks.push_back(kind);
  }
}

[[nodiscard]] bool isLocalBindingDecl(const AstNode& n) noexcept {
  return n.kind == AstNodeKind::VarDecl || n.kind == AstNodeKind::ConstDecl ||
         n.hasFlag(AstNodeFlags::IsPatternBinding);
}

}  // namespace

bool expressionHasSideEffects(const AstArena& arena, NodeId exprNode) {
  if (!arena.isValid(exprNode)) return false;
  bool hasEffects = false;
  arena.walkPreOrder(exprNode, [&](const AstNode& n) {
    if (hasEffects) return;
    if (n.kind == AstNodeKind::CallExpr || n.kind == AstNodeKind::AssignExpr ||
        n.kind == AstNodeKind::ErrorPropagationExpr || n.kind == AstNodeKind::ReturnStmt ||
        n.kind == AstNodeKind::BreakStmt || n.kind == AstNodeKind::ContinueStmt ||
        n.kind == AstNodeKind::DeferStmt || n.kind == AstNodeKind::ErrDeferStmt ||
        n.hasFlag(AstNodeFlags::HasSideEffects) || n.hasFlag(AstNodeFlags::HasErrorPropagation) ||
        n.hasFlag(AstNodeFlags::IsMutBorrowOrAddrOf) || n.hasFlag(AstNodeFlags::IsCompoundAssign)) {
      hasEffects = true;
    }
  });
  return hasEffects;
}

InlineSafetyResult analyzeInlineSafety(const InlineSafetyRequest& request) {
  InlineSafetyResult result;
  if (!request.arena || !request.scopeGraph || !request.arena->isValid(request.bodyOrInitializerNode)) {
    result.canInlineDirectly = false;
    result.refused = true;
    result.warnings.push_back("Inline target AST node is missing or invalid.");
    return result;
  }

  const AstArena& arena = *request.arena;
  const ScopeGraph& sg = *request.scopeGraph;
  const NodeId bodyNode = request.bodyOrInitializerNode;
  const SyntaxSpan bodySpan = arena.node(bodyNode).span;

  // 1. Parameter/argument use-count & side-effect analysis (function inline vs variable inline).
  if (!request.paramNodes.empty()) {
    for (std::size_t idx = 0; idx < request.paramNodes.size(); ++idx) {
      const NodeId paramId = request.paramNodes[idx];
      if (!arena.isValid(paramId)) continue;
      const auto paramSymOpt = sg.symbolForDeclNode(paramId);
      const std::string paramName = std::string(arena.textOf(arena.node(paramId).nameSpan));

      std::size_t useCount = 0;
      bool mutatedInBody = false;
      for (const SymbolReference& ref : sg.references()) {
        if (ref.isMemberField || !arena.isAncestorOf(bodyNode, ref.exprNode)) continue;
        const bool matches =
            (paramSymOpt.has_value() && ref.resolvedSymbol == *paramSymOpt) ||
            (!paramSymOpt.has_value() && !paramName.empty() && ref.name == paramName);
        if (!matches) continue;
        ++useCount;
        if (ref.isWrite || ref.isMutBorrow) mutatedInBody = true;
      }

      if (mutatedInBody) {
        result.canInlineDirectly = false;
        result.requiresTempBindings = true;
        result.tempBindingParamIndices.push_back(idx);
        appendUniqueRisk(result.risks, InlineRiskKind::MutatedParameter);
        result.warnings.push_back(
            "Parameter '" + paramName + "' is mutated inside callee; bind argument to a local temporary.");
      }

      if (idx < request.argNodes.size() && useCount >= 2 &&
          expressionHasSideEffects(arena, request.argNodes[idx])) {
        result.canInlineDirectly = false;
        result.requiresTempBindings = true;
        if (std::find(result.tempBindingParamIndices.begin(), result.tempBindingParamIndices.end(), idx) ==
            result.tempBindingParamIndices.end()) {
          result.tempBindingParamIndices.push_back(idx);
        }
        appendUniqueRisk(result.risks, InlineRiskKind::MultiUseSideEffectArg);
        result.warnings.push_back(
            "Side-effecting argument for '" + paramName + "' is evaluated " +
            std::to_string(useCount) + " times; introduce a temporary binding to preserve single evaluation.");
      }
    }
  } else if (request.useCount >= 2 && expressionHasSideEffects(arena, bodyNode)) {
    result.canInlineDirectly = false;
    result.requiresTempBindings = true;
    appendUniqueRisk(result.risks, InlineRiskKind::MultiUseSideEffectArg);
    result.warnings.push_back(
        "Side-effecting initializer is referenced " + std::to_string(request.useCount) +
        " times; direct substitution would duplicate side effects.");
  }

  // 2. Detect name capture / local shadowing collisions against `targetScope` and plan alpha-renames.
  if (request.targetScope != kInvalidScopeId && request.targetScope < sg.scopeCount()) {
    std::unordered_set<std::string> occupied = sg.visibleSymbolNames(request.targetScope);
    // Also preserve all names declared inside the callee body so renamed identifiers don't collide internally.
    for (const SymbolBinding& sym : sg.symbols()) {
      if (arena.isAncestorOf(bodyNode, sym.declNode)) {
        occupied.insert(sym.name);
      }
    }

    const std::unordered_set<std::string> targetVisible = sg.visibleSymbolNames(request.targetScope);
    std::unordered_set<SymbolId> alreadyPlanned;
    for (const SymbolBinding& sym : sg.symbols()) {
      if (!arena.isAncestorOf(bodyNode, sym.declNode)) continue;
      if (!isLocalBindingDecl(arena.node(sym.declNode))) continue;
      if (!targetVisible.contains(sym.name)) continue;
      if (!alreadyPlanned.insert(sym.id).second) continue;

      const std::string fresh = generateFreshName(sym.name, occupied, request.reservedKeywords);
      occupied.insert(fresh);

      InlineAlphaRename rename;
      rename.originalName = sym.name;
      rename.renamedName = fresh;
      if (!sym.nameSpan.isEmpty()) rename.occurrences.push_back(sym.nameSpan);
      for (const SymbolReference& ref : sg.references()) {
        if (!ref.isMemberField && ref.resolvedSymbol == sym.id &&
            arena.isAncestorOf(bodyNode, ref.exprNode)) {
          rename.occurrences.push_back(ref.span);
        }
      }
      result.alphaRenames.push_back(std::move(rename));
      result.canInlineDirectly = false;
      appendUniqueRisk(result.risks, InlineRiskKind::NameCapture);
      result.warnings.push_back(
          "Local binding '" + sym.name + "' collides with target scope; alpha-rename to '" + fresh + "'.");
    }
  }

  // 3. Detect defer / errdefer scope shifts, early/multiple returns, and error propagation shifts.
  std::vector<NodeId> returnNodes;
  bool sawDefer = false;
  bool sawErrProp = false;
  const NodeId lastChildOfBody = arena.node(bodyNode).lastChild;

  arena.walkPreOrder(bodyNode, [&](const AstNode& n) {
    if (n.id != bodyNode && n.kind == AstNodeKind::FnDecl) return;
    // Skip nodes nested inside inner `FnDecl`s inside the body.
    for (NodeId p = n.parent; p != kInvalidNodeId && p != bodyNode && arena.isValid(p);
         p = arena.node(p).parent) {
      if (arena.node(p).kind == AstNodeKind::FnDecl) return;
    }
    if (n.kind == AstNodeKind::DeferStmt || n.kind == AstNodeKind::ErrDeferStmt) {
      sawDefer = true;
    } else if (n.kind == AstNodeKind::ReturnStmt) {
      returnNodes.push_back(n.id);
    } else if (n.kind == AstNodeKind::ErrorPropagationExpr ||
               n.hasFlag(AstNodeFlags::HasErrorPropagation)) {
      sawErrProp = true;
    }
  });

  if (sawDefer) {
    result.canInlineDirectly = false;
    appendUniqueRisk(result.risks, InlineRiskKind::DeferOrDropScopeShift);
    result.warnings.push_back(
        "Callee contains defer/errdefer; inlining changes cleanup execution timing to the caller's scope.");
  }

  if (returnNodes.size() > 1) {
    result.canInlineDirectly = false;
    appendUniqueRisk(result.risks, InlineRiskKind::MultipleReturns);
    result.warnings.push_back(
        "Callee contains multiple return statements (" + std::to_string(returnNodes.size()) +
        "); inlining requires control-flow rewriting or preview confirmation.");
  } else if (returnNodes.size() == 1 && returnNodes[0] != lastChildOfBody) {
    result.canInlineDirectly = false;
    appendUniqueRisk(result.risks, InlineRiskKind::EarlyReturn);
    result.warnings.push_back(
        "Callee contains an early return statement before the end of its body.");
  }

  if (sawErrProp && !request.targetAllowsErrorPropagation) {
    result.canInlineDirectly = false;
    appendUniqueRisk(result.risks, InlineRiskKind::ErrorPropagationMismatch);
    result.warnings.push_back(
        "Inlined expression propagates errors (?/try/or_return) into a non-error-returning caller.");
  }

  (void)bodySpan;
  return result;
}

}  // namespace gridlock::core::refactor::ast
