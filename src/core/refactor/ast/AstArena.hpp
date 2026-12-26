/**
 * @file AstArena.hpp
 * @brief Lightweight flat index-based AST arena with explicit depth/node guards and
 *        iterative (non-recursive) traversals shared across Rust, Zig, and Odin engines.
 */

#pragma once

#include "SyntaxSpan.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace gridlock::core::refactor::ast {

using NodeId = std::uint32_t;
inline constexpr NodeId kInvalidNodeId = (std::numeric_limits<NodeId>::max)();

/** @brief Common semantic node kinds shared across Rust, Zig, and Odin AST builders. */
enum class AstNodeKind : std::uint8_t {
  Module,
  Import,
  FnDecl,
  Param,
  StructDecl,
  EnumDecl,
  Field,
  ImplOrBlock,
  VarDecl,
  ConstDecl,
  Block,
  IfStmt,
  SwitchMatchStmt,
  ForStmt,
  WhileStmt,
  ReturnStmt,
  BreakStmt,
  ContinueStmt,
  DeferStmt,
  ErrDeferStmt,
  CallExpr,
  MemberExpr,
  AssignExpr,
  IdentExpr,
  UnaryExpr,
  BinaryExpr,
  Literal,
  ErrorPropagationExpr,
  Error,
  Unknown,
};

/** @brief Semantic bit flags stored compactly on each `AstNode`. */
struct AstNodeFlags {
  static constexpr std::uint32_t None = 0u;
  static constexpr std::uint32_t IsMutable = 1u << 0;
  static constexpr std::uint32_t IsPublic = 1u << 1;
  static constexpr std::uint32_t IsComptime = 1u << 2;
  static constexpr std::uint32_t HasErrorPropagation = 1u << 3;
  static constexpr std::uint32_t HasYield = 1u << 4;
  static constexpr std::uint32_t IsCompoundAssign = 1u << 5;
  static constexpr std::uint32_t IsMutBorrowOrAddrOf = 1u << 6;
  static constexpr std::uint32_t IsPatternBinding = 1u << 7;
  static constexpr std::uint32_t IsAsync = 1u << 8;
  static constexpr std::uint32_t IsUnsafe = 1u << 9;
  static constexpr std::uint32_t IsValueExpr = 1u << 10;
  static constexpr std::uint32_t HasSideEffects = 1u << 11;
};

/** @brief Flat arena-resident syntax node (zero raw pointers, safe against reallocation). */
struct AstNode {
  AstNodeKind kind = AstNodeKind::Unknown;
  NodeId id = kInvalidNodeId;
  NodeId parent = kInvalidNodeId;
  NodeId firstChild = kInvalidNodeId;
  NodeId lastChild = kInvalidNodeId;
  NodeId nextSibling = kInvalidNodeId;
  NodeId prevSibling = kInvalidNodeId;

  SyntaxSpan span;
  SyntaxSpan nameSpan;
  SyntaxSpan typeSpan;
  SyntaxSpan bodySpan;
  SyntaxSpan visibilitySpan;

  std::uint32_t flags = AstNodeFlags::None;
  std::uint32_t depth = 0;
  std::string_view operatorText;

  [[nodiscard]] constexpr bool hasFlag(std::uint32_t bit) const noexcept {
    return (flags & bit) != 0u;
  }
};

/**
 * @class AstArena
 * @brief Owns a flat `std::vector<AstNode>` tree and its backing UTF-8 source buffer,
 *        enforcing deterministic nesting-depth and node-count caps.
 */
class AstArena {
 public:
  static constexpr std::uint32_t kDefaultMaxDepth = 256u;
  static constexpr std::size_t kDefaultMaxNodes = 250000u;

  explicit AstArena(std::string sourceUtf8 = {},
                    std::uint32_t maxDepth = kDefaultMaxDepth,
                    std::size_t maxNodes = kDefaultMaxNodes);

  /** @brief Appends a node linked under @p parent, returning `kInvalidNodeId` if depth/node cap hit. */
  [[nodiscard]] NodeId addNode(AstNodeKind kind,
                               SyntaxSpan span,
                               NodeId parent = kInvalidNodeId);

  [[nodiscard]] bool isValid(NodeId id) const noexcept { return id < m_nodes.size(); }
  [[nodiscard]] std::size_t nodeCount() const noexcept { return m_nodes.size(); }
  [[nodiscard]] bool empty() const noexcept { return m_nodes.empty(); }
  [[nodiscard]] bool depthLimitHit() const noexcept { return m_depthLimitHit; }
  [[nodiscard]] bool nodeLimitHit() const noexcept { return m_nodeLimitHit; }
  [[nodiscard]] std::uint32_t maxDepth() const noexcept { return m_maxDepth; }

  [[nodiscard]] const AstNode& node(NodeId id) const { return m_nodes.at(id); }
  [[nodiscard]] AstNode& nodeMut(NodeId id) { return m_nodes.at(id); }

  [[nodiscard]] std::string_view source() const noexcept { return m_source; }
  [[nodiscard]] std::string_view textOf(SyntaxSpan span) const noexcept {
    return span.slice(m_source);
  }

  /** @brief Returns all direct child IDs of @p parent in source order. */
  [[nodiscard]] std::vector<NodeId> childrenOf(NodeId parent) const;

  /** @brief Iterative pre-order walk starting at @p root (zero recursion, bounded iterations). */
  void walkPreOrder(NodeId root, const std::function<void(const AstNode&)>& visitor) const;

  /** @brief Finds the deepest node whose span encloses @p selection. */
  [[nodiscard]] NodeId findDeepestContaining(SyntaxSpan selection, NodeId root = 0) const noexcept;

  /** @brief Collects all nodes in pre-order whose spans lie completely inside @p selection. */
  [[nodiscard]] std::vector<NodeId> nodesInsideSpan(SyntaxSpan selection, NodeId root = 0) const;

  /** @brief Returns true if @p ancestor is an ancestor of (or equal to) @p descendant. */
  [[nodiscard]] bool isAncestorOf(NodeId ancestor, NodeId descendant) const noexcept;

 private:
  std::string m_source;
  std::vector<AstNode> m_nodes;
  std::uint32_t m_maxDepth = kDefaultMaxDepth;
  std::size_t m_maxNodes = kDefaultMaxNodes;
  bool m_depthLimitHit = false;
  bool m_nodeLimitHit = false;
};

}  // namespace gridlock::core::refactor::ast
