/**
 * @file ScopeGraph.cpp
 * @brief Implementation of iterative `ScopeGraph` construction, lexical shadowing resolution,
 *        member-field exclusion, and `analyzeSelectionFlow()`.
 */

#include "ScopeGraph.hpp"

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace gridlock::core::refactor::ast {

namespace {

[[nodiscard]] bool introducesScope(AstNodeKind kind) noexcept {
  switch (kind) {
    case AstNodeKind::Module:
    case AstNodeKind::FnDecl:
    case AstNodeKind::Block:
    case AstNodeKind::ImplOrBlock:
    case AstNodeKind::ForStmt:
    case AstNodeKind::WhileStmt:
    case AstNodeKind::IfStmt:
    case AstNodeKind::SwitchMatchStmt:
      return true;
    default:
      return false;
  }
}

[[nodiscard]] bool isLoopNode(AstNodeKind kind) noexcept {
  return kind == AstNodeKind::ForStmt || kind == AstNodeKind::WhileStmt;
}

[[nodiscard]] bool isBreakTargetNode(AstNodeKind kind) noexcept {
  return kind == AstNodeKind::ForStmt || kind == AstNodeKind::WhileStmt ||
         kind == AstNodeKind::SwitchMatchStmt;
}

[[nodiscard]] bool isHoistedSymbolKind(SymbolKind kind) noexcept {
  return kind == SymbolKind::Function || kind == SymbolKind::Type || kind == SymbolKind::Import;
}

[[nodiscard]] bool isValueExpressionKind(AstNodeKind kind) noexcept {
  switch (kind) {
    case AstNodeKind::CallExpr:
    case AstNodeKind::MemberExpr:
    case AstNodeKind::IdentExpr:
    case AstNodeKind::UnaryExpr:
    case AstNodeKind::BinaryExpr:
    case AstNodeKind::Literal:
    case AstNodeKind::ErrorPropagationExpr:
      return true;
    default:
      return false;
  }
}

}  // namespace

ScopeId ScopeGraph::createScope(ScopeId parent, NodeId ownerNode, SyntaxSpan span) {
  const auto id = static_cast<ScopeId>(m_scopes.size());
  m_scopes.push_back(LexicalScope{id, parent, ownerNode, span, {}});
  return id;
}

SymbolId ScopeGraph::addSymbol(ScopeId scopeId,
                               NodeId declNode,
                               SymbolKind kind,
                               std::string name,
                               SyntaxSpan nameSpan,
                               SyntaxSpan typeSpan,
                               SyntaxSpan declSpan,
                               bool isMutable,
                               bool isComptime,
                               bool isPublic) {
  const auto symId = static_cast<SymbolId>(m_symbols.size());
  m_symbols.push_back(SymbolBinding{
      .id = symId,
      .scopeId = scopeId,
      .declNode = declNode,
      .kind = kind,
      .name = std::move(name),
      .nameSpan = nameSpan,
      .typeSpan = typeSpan,
      .declSpan = declSpan,
      .isMutable = isMutable,
      .isComptime = isComptime,
      .isPublic = isPublic,
  });
  m_scopes[scopeId].bindings.push_back(symId);
  m_declNodeToSymbol[declNode] = symId;
  return symId;
}

ScopeGraph ScopeGraph::build(const AstArena& arena, NodeId root) {
  ScopeGraph graph;
  if (!arena.isValid(root)) return graph;

  // Pass 1 (iterative): build lexical scope tree and register all symbol bindings.
  struct Frame {
    NodeId nodeId;
    ScopeId enclosingScope;
  };
  std::vector<Frame> stack;
  stack.reserve(64);
  const ScopeId rootScope = graph.createScope(kInvalidScopeId, root, arena.node(root).span);
  stack.push_back(Frame{root, rootScope});

  std::size_t steps = 0;
  const std::size_t maxSteps = arena.nodeCount() + 1u;
  while (!stack.empty() && steps < maxSteps) {
    const Frame f = stack.back();
    stack.pop_back();
    if (!arena.isValid(f.nodeId)) continue;
    ++steps;

    const AstNode& n = arena.node(f.nodeId);
    ScopeId currentScope = f.enclosingScope;

    // Register hoisted/enclosing-scope declarations before creating the node's own inner scope.
    if (n.kind == AstNodeKind::FnDecl || n.kind == AstNodeKind::StructDecl ||
        n.kind == AstNodeKind::EnumDecl || n.kind == AstNodeKind::Import) {
      const std::string_view nm = arena.textOf(n.nameSpan);
      if (!nm.empty()) {
        const SymbolKind sk =
            (n.kind == AstNodeKind::FnDecl)
                ? SymbolKind::Function
                : (n.kind == AstNodeKind::Import ? SymbolKind::Import : SymbolKind::Type);
        (void)graph.addSymbol(f.enclosingScope, n.id, sk, std::string(nm), n.nameSpan, n.typeSpan,
                              n.span, n.hasFlag(AstNodeFlags::IsMutable),
                              n.hasFlag(AstNodeFlags::IsComptime),
                              n.hasFlag(AstNodeFlags::IsPublic));
      }
    }

    if (n.id != root && introducesScope(n.kind)) {
      currentScope = graph.createScope(f.enclosingScope, n.id, n.span);
    }
    graph.m_nodeToScope[n.id] = currentScope;

    // Register local/parameter/pattern bindings inside `currentScope`.
    if (n.kind == AstNodeKind::Param || n.kind == AstNodeKind::VarDecl ||
        n.kind == AstNodeKind::ConstDecl || n.hasFlag(AstNodeFlags::IsPatternBinding)) {
      const std::string_view nm = arena.textOf(n.nameSpan);
      if (!nm.empty()) {
        SymbolKind sk = SymbolKind::Variable;
        if (n.kind == AstNodeKind::Param) sk = SymbolKind::Parameter;
        else if (n.kind == AstNodeKind::ConstDecl) sk = SymbolKind::Constant;
        else if (n.hasFlag(AstNodeFlags::IsPatternBinding)) sk = SymbolKind::PatternBinding;
        (void)graph.addSymbol(currentScope, n.id, sk, std::string(nm), n.nameSpan, n.typeSpan,
                              n.span, n.hasFlag(AstNodeFlags::IsMutable),
                              n.hasFlag(AstNodeFlags::IsComptime),
                              n.hasFlag(AstNodeFlags::IsPublic));
      }
    }

    // Push children in reverse so source order is preserved.
    for (NodeId child = n.lastChild; child != kInvalidNodeId && arena.isValid(child);
         child = arena.node(child).prevSibling) {
      stack.push_back(Frame{child, currentScope});
    }
  }

  // Pass 2 (iterative): resolve every `IdentExpr` reference with member-field exclusion & R/W tags.
  arena.walkPreOrder(root, [&](const AstNode& n) {
    if (n.kind != AstNodeKind::IdentExpr) return;
    const std::string_view nm = arena.textOf(n.span);
    if (nm.empty()) return;

    SymbolReference ref;
    ref.exprNode = n.id;
    ref.scopeId = graph.scopeForNode(n.id);
    ref.name = std::string(nm);
    ref.span = n.span;

    // Exclude member field names (`obj.field`: RHS child of `MemberExpr`).
    if (n.parent != kInvalidNodeId && arena.isValid(n.parent)) {
      const AstNode& p = arena.node(n.parent);
      if (p.kind == AstNodeKind::MemberExpr && n.prevSibling != kInvalidNodeId) {
        ref.isMemberField = true;
      }
    }

    // Classify writes, compound assignments (`+=`), and mutable borrows (`&mut`).
    NodeId cur = n.id;
    NodeId parent = n.parent;
    for (int climb = 0; climb < 4 && parent != kInvalidNodeId && arena.isValid(parent); ++climb) {
      const AstNode& p = arena.node(parent);
      if (p.kind == AstNodeKind::AssignExpr && arena.node(cur).prevSibling == kInvalidNodeId) {
        ref.isWrite = true;
        if (p.hasFlag(AstNodeFlags::IsCompoundAssign)) ref.isCompoundReadWrite = true;
        break;
      }
      if (p.kind == AstNodeKind::UnaryExpr &&
          (p.hasFlag(AstNodeFlags::IsMutBorrowOrAddrOf) || arena.textOf(p.operatorSpan) == "&mut")) {
        ref.isMutBorrow = true;
        ref.isWrite = true;
        break;
      }
      // Propagate LHS write/mut-borrow through `obj.field = ...` onto base `obj` only.
      if (p.kind == AstNodeKind::MemberExpr && arena.node(cur).prevSibling == kInvalidNodeId) {
        cur = parent;
        parent = p.parent;
        continue;
      }
      break;
    }

    if (!ref.isMemberField && ref.scopeId != kInvalidScopeId) {
      if (const auto symId = graph.resolveName(arena, ref.scopeId, nm, n.span.start, n.id)) {
        ref.resolvedSymbol = *symId;
      }
    }
    graph.m_references.push_back(std::move(ref));
  });

  return graph;
}

ScopeId ScopeGraph::scopeForNode(NodeId nodeId) const noexcept {
  const auto it = m_nodeToScope.find(nodeId);
  return (it != m_nodeToScope.end()) ? it->second : kInvalidScopeId;
}

std::optional<SymbolId> ScopeGraph::symbolForDeclNode(NodeId declNode) const noexcept {
  const auto it = m_declNodeToSymbol.find(declNode);
  return (it != m_declNodeToSymbol.end()) ? std::optional<SymbolId>(it->second) : std::nullopt;
}

std::optional<SymbolId> ScopeGraph::resolveName(const AstArena& arena,
                                                ScopeId fromScope,
                                                std::string_view name,
                                                std::uint64_t atOffset,
                                                NodeId useNode) const noexcept {
  ScopeId cur = fromScope;
  for (std::size_t guard = 0; cur < m_scopes.size() && guard <= m_scopes.size(); ++guard) {
    const auto& bindings = m_scopes[cur].bindings;
    // Walk bindings in reverse so the latest shadowing binding before `atOffset` wins!
    for (std::size_t i = bindings.size(); i > 0; --i) {
      const SymbolBinding& sym = m_symbols[bindings[i - 1]];
      if (sym.name != name) continue;
      if (isHoistedSymbolKind(sym.kind)) return sym.id;
      if (useNode != kInvalidNodeId && arena.isAncestorOf(sym.declNode, useNode)) continue;
      if (sym.declSpan.start <= atOffset) return sym.id;
    }
    cur = m_scopes[cur].parent;
  }
  return std::nullopt;
}

std::unordered_set<std::string> ScopeGraph::visibleSymbolNames(ScopeId fromScope) const {
  std::unordered_set<std::string> out;
  ScopeId cur = fromScope;
  for (std::size_t guard = 0; cur < m_scopes.size() && guard <= m_scopes.size(); ++guard) {
    for (SymbolId sid : m_scopes[cur].bindings) {
      out.insert(m_symbols[sid].name);
    }
    cur = m_scopes[cur].parent;
  }
  return out;
}

SelectionFlowAnalysis ScopeGraph::analyzeSelectionFlow(
    const AstArena& arena,
    SyntaxSpan selectionSpan,
    const std::vector<std::string_view>& keywords) const {
  SelectionFlowAnalysis out;
  out.selectionSpan = selectionSpan;
  if (!selectionSpan.isValid() || selectionSpan.isEmpty()) return out;

  std::unordered_set<SymbolId> seenInputs;
  std::unordered_set<SymbolId> seenMutatedInputs;
  std::unordered_set<SymbolId> declaredInside;

  for (const SymbolBinding& sym : m_symbols) {
    if (selectionSpan.contains(sym.declSpan) && !isHoistedSymbolKind(sym.kind)) {
      declaredInside.insert(sym.id);
    }
  }

  // 1. Classify external inputs and mutated inputs referenced inside selectionSpan.
  for (const SymbolReference& ref : m_references) {
    if (ref.isMemberField || !selectionSpan.contains(ref.span)) continue;
    if (ref.resolvedSymbol == kInvalidSymbolId || ref.resolvedSymbol >= m_symbols.size()) continue;
    const SymbolBinding& sym = m_symbols[ref.resolvedSymbol];
    if (isHoistedSymbolKind(sym.kind)) continue;
    if (declaredInside.contains(sym.id)) continue;

    if (seenInputs.insert(sym.id).second) {
      out.inputs.push_back(sym);
    }
    if ((ref.isWrite || ref.isMutBorrow) && seenMutatedInputs.insert(sym.id).second) {
      out.mutatedInputs.push_back(sym);
    }
  }

  // 2. Classify live-out variables (declared inside selection, referenced after selection).
  std::unordered_map<SymbolId, LiveOutVariable> liveOutById;
  std::vector<SymbolId> liveOutOrder;
  for (const SymbolReference& ref : m_references) {
    if (ref.isMemberField || ref.span.start < selectionSpan.end) continue;
    if (!declaredInside.contains(ref.resolvedSymbol)) continue;
    auto it = liveOutById.find(ref.resolvedSymbol);
    if (it == liveOutById.end()) {
      liveOutOrder.push_back(ref.resolvedSymbol);
      it = liveOutById.emplace(ref.resolvedSymbol, LiveOutVariable{m_symbols[ref.resolvedSymbol], false, false}).first;
    }
    if (ref.isWrite) {
      it->second.reassignedAfter = true;
      if (ref.isCompoundReadWrite) it->second.readAfter = true;
    } else {
      it->second.readAfter = true;
    }
  }
  for (SymbolId sid : liveOutOrder) {
    out.outputs.push_back(liveOutById.at(sid));
  }
  for (const SymbolBinding& sym : m_symbols) {
    if (declaredInside.contains(sym.id) && !liveOutById.contains(sym.id)) {
      out.internalLocals.push_back(sym);
    }
  }

  // 3. Detect control-flow exits crossing out of `selectionSpan` and trailing value expression.
  const std::vector<NodeId> insideNodes = arena.nodesInsideSpan(selectionSpan, 0);
  auto hasInnerEnclosing = [&](NodeId startNode, auto pred) -> bool {
    NodeId cur = arena.node(startNode).parent;
    for (std::size_t g = 0; cur != kInvalidNodeId && arena.isValid(cur) && g <= arena.nodeCount(); ++g) {
      const AstNode& anc = arena.node(cur);
      if (!selectionSpan.contains(anc.span)) break;
      if (pred(anc.kind)) return true;
      cur = anc.parent;
    }
    return false;
  };

  NodeId lastTopNode = kInvalidNodeId;
  for (NodeId nid : insideNodes) {
    const AstNode& n = arena.node(nid);
    const bool parentInside =
        (n.parent != kInvalidNodeId && arena.isValid(n.parent) &&
         selectionSpan.contains(arena.node(n.parent).span));
    if (!parentInside) lastTopNode = nid;

    const bool insideInnerFn = hasInnerEnclosing(nid, [](AstNodeKind k) { return k == AstNodeKind::FnDecl; });
    if (n.kind == AstNodeKind::ReturnStmt && !insideInnerFn) {
      out.controlFlowExits.push_back(
          ControlFlowExit{ControlFlowExitKind::Return, nid, n.span, "return exits selection"});
    } else if (n.kind == AstNodeKind::BreakStmt && !insideInnerFn &&
               !hasInnerEnclosing(nid, isBreakTargetNode)) {
      out.controlFlowExits.push_back(
          ControlFlowExit{ControlFlowExitKind::Break, nid, n.span, "break exits enclosing loop/switch"});
    } else if (n.kind == AstNodeKind::ContinueStmt && !insideInnerFn &&
               !hasInnerEnclosing(nid, isLoopNode)) {
      out.controlFlowExits.push_back(
          ControlFlowExit{ControlFlowExitKind::Continue, nid, n.span, "continue exits enclosing loop"});
    } else if ((n.kind == AstNodeKind::ErrorPropagationExpr ||
                n.hasFlag(AstNodeFlags::HasErrorPropagation)) &&
               !insideInnerFn) {
      const std::string_view opText = arena.textOf(n.operatorSpan);
      std::string detail = opText.empty()
                               ? std::string("error propagation exits selection")
                               : std::string("error propagation '") + std::string(opText) +
                                     "' exits selection";
      out.controlFlowExits.push_back(
          ControlFlowExit{ControlFlowExitKind::ErrorPropagation, nid, n.span, std::move(detail)});
    }
  }

  if (lastTopNode != kInvalidNodeId && arena.isValid(lastTopNode)) {
    const AstNode& last = arena.node(lastTopNode);
    const std::string_view txt = arena.textOf(last.span);
    const bool endsSemi = !txt.empty() && txt.back() == ';';
    out.endsWithValueExpr =
        last.hasFlag(AstNodeFlags::IsValueExpr) || (isValueExpressionKind(last.kind) && !endsSemi);
  }

  // 4. Report keyword conflicts on declared names inside selection.
  if (!keywords.empty()) {
    for (const SymbolBinding& sym : m_symbols) {
      if (!declaredInside.contains(sym.id)) continue;
      if (std::find(keywords.begin(), keywords.end(), sym.name) != keywords.end()) {
        out.conflicts.push_back("Declared symbol '" + sym.name + "' collides with reserved keyword.");
      }
    }
  }

  return out;
}

std::expected<std::optional<LocalRenameResult>, RefactorError> ScopeGraph::planLocalRename(
    const LocalRenameOptions& options) const {
  auto sameByteRange = [](const SyntaxSpan& a, const SyntaxSpan& b) noexcept {
    return a.start == b.start && a.end == b.end;
  };
  std::optional<SymbolId> targetSymId;
  for (const SymbolBinding& sym : m_symbols) {
    if (sameByteRange(sym.nameSpan, options.targetSpan)) {
      targetSymId = sym.id;
      break;
    }
  }
  if (!targetSymId.has_value()) {
    for (const SymbolReference& ref : m_references) {
      if (sameByteRange(ref.span, options.targetSpan) && !ref.isMemberField &&
          ref.resolvedSymbol != kInvalidSymbolId) {
        targetSymId = ref.resolvedSymbol;
        break;
      }
    }
  }
  if (!targetSymId.has_value() || *targetSymId >= m_symbols.size()) {
    return std::optional<LocalRenameResult>{std::nullopt};
  }

  const SymbolBinding& targetSym = m_symbols[*targetSymId];
  const bool isLocal =
      targetSym.kind == SymbolKind::Variable || targetSym.kind == SymbolKind::Constant ||
      targetSym.kind == SymbolKind::Parameter || targetSym.kind == SymbolKind::PatternBinding;
  if (!isLocal) {
    return std::optional<LocalRenameResult>{std::nullopt};
  }

  if (options.isReservedKeywordFn && options.isReservedKeywordFn(options.newName)) {
    return std::unexpected(RefactorError{
        RefactorErrorCode::InvalidArguments,
        QStringLiteral("'%1' is a reserved keyword.")
            .arg(QString::fromUtf8(options.newName.data(),
                                   static_cast<qsizetype>(options.newName.size())))});
  }

  if (options.collisionScopeSpan.isValid() && !options.collisionScopeSpan.isEmpty()) {
    for (const SymbolBinding& sym : m_symbols) {
      if (sym.id != targetSym.id && options.collisionScopeSpan.contains(sym.declSpan) &&
          sym.name == options.newName) {
        const QString newQ = QString::fromUtf8(
            options.newName.data(), static_cast<qsizetype>(options.newName.size()));
        const QString containerQ = QString::fromUtf8(
            options.enclosingContainerName.data(),
            static_cast<qsizetype>(options.enclosingContainerName.size()));
        return std::unexpected(RefactorError{
            RefactorErrorCode::SemanticConflict,
            containerQ.isEmpty()
                ? QStringLiteral("Rename collides with existing binding '%1'.").arg(newQ)
                : QStringLiteral("Rename collides with existing binding '%1' in '%2'.")
                      .arg(newQ, containerQ)});
      }
    }
  }

  LocalRenameResult result;
  result.targetSymbol = *targetSymId;
  std::unordered_set<std::uint64_t> editedStarts;
  if (!targetSym.nameSpan.isEmpty()) {
    result.edits.push_back(SpanEdit{targetSym.nameSpan, std::string(options.newName)});
    editedStarts.insert(targetSym.nameSpan.start);
  }
  for (const SymbolReference& ref : m_references) {
    if (ref.isMemberField || ref.resolvedSymbol != *targetSymId) continue;
    if (!editedStarts.insert(ref.span.start).second) continue;
    std::string replacement =
        options.formatReferenceReplacementFn
            ? options.formatReferenceReplacementFn(ref, targetSym.name, options.newName)
            : std::string(options.newName);
    result.edits.push_back(SpanEdit{ref.span, std::move(replacement)});
  }
  return std::optional<LocalRenameResult>{std::move(result)};
}

}  // namespace gridlock::core::refactor::ast
