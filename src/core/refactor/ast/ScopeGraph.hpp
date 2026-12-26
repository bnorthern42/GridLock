/**
 * @file ScopeGraph.hpp
 * @brief Iterative lexical scope tree, symbol binding/reference resolver (with shadowing and
 *        member-field exclusion), and selection dataflow analyzer (`analyzeSelectionFlow`).
 */

#pragma once

#include "AstArena.hpp"
#include "PatchSet.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gridlock::core::refactor::ast {

using ScopeId = std::uint32_t;
using SymbolId = std::uint32_t;
inline constexpr ScopeId kInvalidScopeId = (std::numeric_limits<ScopeId>::max)();
inline constexpr SymbolId kInvalidSymbolId = (std::numeric_limits<SymbolId>::max)();

/** @brief Classification of a lexical symbol binding inside `ScopeGraph`. */
enum class SymbolKind : std::uint8_t {
  Variable,
  Constant,
  Parameter,
  PatternBinding,
  Function,
  Type,
  Import,
};

/** @brief Bound declaration recorded in a `LexicalScope`. */
struct SymbolBinding {
  SymbolId id = kInvalidSymbolId;
  ScopeId scopeId = kInvalidScopeId;
  NodeId declNode = kInvalidNodeId;
  SymbolKind kind = SymbolKind::Variable;
  std::string name;
  SyntaxSpan nameSpan;
  SyntaxSpan typeSpan;
  SyntaxSpan declSpan;
  bool isMutable = false;
  bool isComptime = false;
  bool isPublic = false;
};

/** @brief Single identifier reference resolved against `ScopeGraph`. */
struct SymbolReference {
  NodeId exprNode = kInvalidNodeId;
  ScopeId scopeId = kInvalidScopeId;
  SymbolId resolvedSymbol = kInvalidSymbolId;
  std::string name;
  SyntaxSpan span;
  bool isWrite = false;
  bool isCompoundReadWrite = false;
  bool isMutBorrow = false;
  bool isMemberField = false;
};

/** @brief Lexical scope node associated with an AST block/function/loop/module. */
struct LexicalScope {
  ScopeId id = kInvalidScopeId;
  ScopeId parent = kInvalidScopeId;
  NodeId ownerNode = kInvalidNodeId;
  SyntaxSpan span;
  std::vector<SymbolId> bindings;
};

/** @brief Control-flow transfer crossing outside a selected region. */
enum class ControlFlowExitKind : std::uint8_t {
  Return,
  Break,
  Continue,
  ErrorPropagation,
};

/** @brief Single control-flow jump or error propagation exiting a selection boundary. */
struct ControlFlowExit {
  ControlFlowExitKind kind = ControlFlowExitKind::Return;
  NodeId node = kInvalidNodeId;
  SyntaxSpan span;
  std::string detail;
};

/** @brief Variable declared inside a selection that remains live after the selection ends. */
struct LiveOutVariable {
  SymbolBinding symbol;
  bool readAfter = false;
  bool reassignedAfter = false;
};

/** @brief Complete read/write/live-out/control-flow dataflow summary for a selection span. */
struct SelectionFlowAnalysis {
  SyntaxSpan selectionSpan;
  std::vector<SymbolBinding> inputs;
  std::vector<SymbolBinding> mutatedInputs;
  std::vector<LiveOutVariable> outputs;
  std::vector<SymbolBinding> internalLocals;
  std::vector<ControlFlowExit> controlFlowExits;
  bool endsWithValueExpr = false;
  std::vector<std::string> conflicts;
};

/** @brief Options controlling `ScopeGraph::planLocalRename`. */
struct LocalRenameOptions {
  SyntaxSpan targetSpan;
  std::string_view newName;
  SyntaxSpan collisionScopeSpan;
  std::string_view enclosingContainerName;
  std::function<bool(std::string_view)> isReservedKeywordFn;
  std::function<std::string(const SymbolReference&, std::string_view, std::string_view)>
      formatReferenceReplacementFn;
};

/** @brief Successful local rename result carrying the target symbol and deduplicated span edits. */
struct LocalRenameResult {
  SymbolId targetSymbol = kInvalidSymbolId;
  std::vector<SpanEdit> edits;
};

/**
 * @class ScopeGraph
 * @brief Lexical scope hierarchy and symbol resolution table built iteratively over `AstArena`.
 */
class ScopeGraph {
 public:
  /** @brief Builds a complete `ScopeGraph` iteratively starting from @p root (zero recursion). */
  [[nodiscard]] static ScopeGraph build(const AstArena& arena, NodeId root = 0);

  [[nodiscard]] std::size_t scopeCount() const noexcept { return m_scopes.size(); }
  [[nodiscard]] std::size_t symbolCount() const noexcept { return m_symbols.size(); }
  [[nodiscard]] const std::vector<LexicalScope>& scopes() const noexcept { return m_scopes; }
  [[nodiscard]] const std::vector<SymbolBinding>& symbols() const noexcept { return m_symbols; }
  [[nodiscard]] const std::vector<SymbolReference>& references() const noexcept { return m_references; }

  [[nodiscard]] const LexicalScope& scope(ScopeId id) const { return m_scopes.at(id); }
  [[nodiscard]] const SymbolBinding& symbol(SymbolId id) const { return m_symbols.at(id); }

  /** @brief Returns the innermost lexical scope associated with AST node @p nodeId. */
  [[nodiscard]] ScopeId scopeForNode(NodeId nodeId) const noexcept;

  /** @brief Returns the symbol declared by @p declNode, if any. */
  [[nodiscard]] std::optional<SymbolId> symbolForDeclNode(NodeId declNode) const noexcept;

  /**
   * @brief Resolves @p name visible from @p fromScope at byte offset @p atOffset, respecting
   *        lexical shadowing and declaration-before-use ordering (skipping @p excludeDeclNode).
   */
  [[nodiscard]] std::optional<SymbolId> resolveName(const AstArena& arena,
                                                    ScopeId fromScope,
                                                    std::string_view name,
                                                    std::uint64_t atOffset,
                                                    NodeId useNode = kInvalidNodeId) const noexcept;

  /** @brief Collects all symbol names visible in @p fromScope and its ancestor chain. */
  [[nodiscard]] std::unordered_set<std::string> visibleSymbolNames(ScopeId fromScope) const;

  /**
   * @brief Computes read inputs, mutated inputs, live-out outputs, internal locals,
   *        escaping control-flow exits, and identifier conflicts for @p selectionSpan.
   */
  [[nodiscard]] SelectionFlowAnalysis analyzeSelectionFlow(
      const AstArena& arena,
      SyntaxSpan selectionSpan,
      const std::vector<std::string_view>& keywords = {}) const;

  /**
   * @brief Plans a scope-aware local symbol rename (declaration + resolved references) with
   *        optional keyword/collision checks and per-reference replacement formatting.
   *        Returns `std::nullopt` when @p options.targetSpan does not resolve to a local binding.
   */
  [[nodiscard]] std::expected<std::optional<LocalRenameResult>, RefactorError> planLocalRename(
      const LocalRenameOptions& options) const;

 private:
  ScopeId createScope(ScopeId parent, NodeId ownerNode, SyntaxSpan span);
  SymbolId addSymbol(ScopeId scopeId,
                     NodeId declNode,
                     SymbolKind kind,
                     std::string name,
                     SyntaxSpan nameSpan,
                     SyntaxSpan typeSpan,
                     SyntaxSpan declSpan,
                     bool isMutable,
                     bool isComptime,
                     bool isPublic);

  std::vector<LexicalScope> m_scopes;
  std::vector<SymbolBinding> m_symbols;
  std::vector<SymbolReference> m_references;
  std::unordered_map<NodeId, ScopeId> m_nodeToScope;
  std::unordered_map<NodeId, SymbolId> m_declNodeToSymbol;
};

}  // namespace gridlock::core::refactor::ast
