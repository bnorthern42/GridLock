/**
 * @file AstArena.cpp
 * @brief Implementation of flat index-based `AstArena` with depth/node guards and iterative walks.
 */

#include "AstArena.hpp"

#include <utility>

namespace gridlock::core::refactor::ast {

AstArena::AstArena(std::string sourceUtf8, std::uint32_t maxDepth, std::size_t maxNodes)
    : m_source(std::move(sourceUtf8)),
      m_maxDepth(maxDepth > 0 ? maxDepth : kDefaultMaxDepth),
      m_maxNodes(maxNodes > 0 ? maxNodes : kDefaultMaxNodes) {}

NodeId AstArena::addNode(AstNodeKind kind, SyntaxSpan span, NodeId parent) {
  if (m_nodes.size() >= m_maxNodes) {
    m_nodeLimitHit = true;
    return kInvalidNodeId;
  }

  std::uint32_t depth = 0;
  if (parent != kInvalidNodeId) {
    if (!isValid(parent)) return kInvalidNodeId;
    depth = m_nodes[parent].depth + 1u;
    if (depth > m_maxDepth) {
      m_depthLimitHit = true;
      return kInvalidNodeId;
    }
  }

  const auto id = static_cast<NodeId>(m_nodes.size());
  AstNode n;
  n.kind = kind;
  n.id = id;
  n.parent = parent;
  n.span = span;
  n.depth = depth;
  m_nodes.push_back(n);

  if (parent != kInvalidNodeId) {
    AstNode& p = m_nodes[parent];
    if (p.firstChild == kInvalidNodeId) {
      p.firstChild = id;
      p.lastChild = id;
    } else {
      const NodeId prev = p.lastChild;
      m_nodes[prev].nextSibling = id;
      m_nodes[id].prevSibling = prev;
      p.lastChild = id;
    }
  }
  return id;
}

std::vector<NodeId> AstArena::childrenOf(NodeId parent) const {
  std::vector<NodeId> out;
  if (!isValid(parent)) return out;
  std::size_t guard = 0;
  for (NodeId child = m_nodes[parent].firstChild;
       child != kInvalidNodeId && isValid(child) && guard <= m_nodes.size();
       child = m_nodes[child].nextSibling, ++guard) {
    out.push_back(child);
  }
  return out;
}

void AstArena::walkPreOrder(NodeId root, const std::function<void(const AstNode&)>& visitor) const {
  if (!visitor || !isValid(root)) return;
  std::vector<NodeId> stack;
  stack.reserve(64);
  stack.push_back(root);
  std::size_t steps = 0;
  const std::size_t maxSteps = m_nodes.size() + 1u;
  while (!stack.empty() && steps < maxSteps) {
    const NodeId curId = stack.back();
    stack.pop_back();
    if (!isValid(curId)) continue;
    ++steps;
    const AstNode& cur = m_nodes[curId];
    visitor(cur);
    // Push children in reverse order so firstChild is visited first.
    for (NodeId child = cur.lastChild; child != kInvalidNodeId && isValid(child);
         child = m_nodes[child].prevSibling) {
      stack.push_back(child);
    }
  }
}

NodeId AstArena::findDeepestContaining(SyntaxSpan selection, NodeId root) const noexcept {
  if (!isValid(root) || !selection.isValid()) return kInvalidNodeId;
  NodeId best = kInvalidNodeId;
  std::vector<NodeId> stack;
  stack.push_back(root);
  std::size_t steps = 0;
  const std::size_t maxSteps = m_nodes.size() + 1u;
  while (!stack.empty() && steps < maxSteps) {
    const NodeId id = stack.back();
    stack.pop_back();
    if (!isValid(id)) continue;
    ++steps;
    const AstNode& n = m_nodes[id];
    if (!n.span.contains(selection)) continue;
    if (best == kInvalidNodeId || n.depth >= m_nodes[best].depth) {
      best = id;
    }
    for (NodeId child = n.lastChild; child != kInvalidNodeId && isValid(child);
         child = m_nodes[child].prevSibling) {
      stack.push_back(child);
    }
  }
  return best;
}

std::vector<NodeId> AstArena::nodesInsideSpan(SyntaxSpan selection, NodeId root) const {
  std::vector<NodeId> out;
  if (!isValid(root) || !selection.isValid()) return out;
  walkPreOrder(root, [&](const AstNode& n) {
    if (selection.contains(n.span) && !n.span.isEmpty()) {
      out.push_back(n.id);
    }
  });
  return out;
}

bool AstArena::isAncestorOf(NodeId ancestor, NodeId descendant) const noexcept {
  if (!isValid(ancestor) || !isValid(descendant)) return false;
  NodeId cur = descendant;
  for (std::size_t guard = 0; cur != kInvalidNodeId && isValid(cur) && guard <= m_nodes.size();
       ++guard) {
    if (cur == ancestor) return true;
    cur = m_nodes[cur].parent;
  }
  return false;
}

}  // namespace gridlock::core::refactor::ast
