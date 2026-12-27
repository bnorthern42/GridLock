/**
 * @file PieceTable.cpp
 * @brief Persistent AVL-tree piece table with O(log N) byte/line lookup and lock-free snapshots.
 *
 * GridLock and VS Code share the same piece-table foundation (immutable original buffer +
 * append-only add buffer indexed by a balanced binary tree storing per-node byte/newline
 * aggregates), but choose different balancing strategies: GridLock uses a persistent AVL tree,
 * whereas VS Code uses a mutable red-black tree.
 *
 * | Property                     | AVL                      | Red-black           |
 * |------------------------------|--------------------------|---------------------|
 * | Balance requirement          | Strict                   | Relaxed             |
 * | Worst-case height            | ~1.44 log₂(n)            | ~2 log₂(n+1)        |
 * | Lookup                       | O(log n)                 | O(log n)            |
 * | Insertion                    | O(log n)                 | O(log n)            |
 * | Deletion                     | O(log n)                 | O(log n)            |
 * | Standard insertion rotations | ≤ 2                      | ≤ 2                 |
 * | Standard deletion rotations  | O(log n)                 | ≤ 3                 |
 * | Balance metadata             | Height or balance factor | Color               |
 * | Read-heavy workloads         | Generally favorable      | Good                |
 * | Write-heavy workloads        | Good                     | Generally favorable |
 * | Structural sharing           | Supported                | Supported           |
 * | Used by                      | GridLock                 | VS Code             |
 *
 * Design rationale:
 * - Editor workloads are heavily read-biased (viewport painting, line/column mapping, syntax
 *   highlighting, and concurrent background Snapshot reads), where AVL's stricter height bound
 *   reduces pointer-chasing depth on every traversal.
 * - Immutable path-copying split/join operations (`split_at_byte`, `join_trees`, `rebalance`)
 *   remain straightforward with integer `height` metadata and enable O(1) lock-free snapshots.
 * - Bulk mutations (`apply_batch`) bypass per-edit deletion rotations entirely with a single
 *   O(M) bottom-up balanced AVL rebuild, offsetting AVL's worst-case single-delete rotation cost.
 */

#include "PieceTable.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// GridLock uses a persistent AVL tree here; VS Code uses the same piece-table model with a red-black tree.
namespace gridlock::core::editor {

namespace {

/** @brief SIMD/`memchr`-accelerated newline offset indexer for large buffers. */
size_t index_newlines_memchr(const char* ptr,
                             size_t len,
                             size_t base_offset,
                             std::vector<size_t>& out) {
  if (ptr == nullptr || len == 0) return 0;
  const size_t est = len / 48;
  if (out.capacity() < out.size() + est) {
    out.reserve(out.size() + est);
  }
  const char* cur = ptr;
  const char* const end = ptr + len;
  size_t count = 0;
  while (cur < end) {
    const void* hit = std::memchr(cur, '\n', static_cast<size_t>(end - cur));
    if (hit == nullptr) break;
    const auto* nl = static_cast<const char*>(hit);
    out.push_back(base_offset + static_cast<size_t>(nl - ptr));
    ++count;
    cur = nl + 1;
  }
  return count;
}

}  // namespace

struct PieceTable::BufferChunk {
  std::string data;
  const char* mapped_data = nullptr;
  size_t mapped_size = 0;
  std::shared_ptr<const void> mapped_owner;
  bool mapped_backing = false;
  std::vector<size_t> newline_offsets;

  BufferChunk() = default;

  explicit BufferChunk(std::string_view initial) : data(initial) {
    index_newlines_memchr(data.data(), data.size(), 0, newline_offsets);
  }

  explicit BufferChunk(PieceTable::MappedBuffer mapped)
      : mapped_data(mapped.data),
        mapped_size(mapped.size),
        mapped_owner(std::move(mapped.owner)),
        mapped_backing(mapped.is_memory_mapped) {
    index_newlines_memchr(mapped_data, mapped_size, 0, newline_offsets);
  }

  [[nodiscard]] const char* bytes() const noexcept {
    return (mapped_data != nullptr) ? mapped_data : data.data();
  }

  size_t append(std::string_view utf8, size_t* added_newlines) {
    const size_t start = data.size();
    data.append(utf8);
    const size_t nl = index_newlines_memchr(utf8.data(), utf8.size(), start, newline_offsets);
    if (added_newlines != nullptr) {
      *added_newlines = nl;
    }
    return start;
  }

  [[nodiscard]] size_t count_newlines(size_t start, size_t length) const noexcept {
    if (length == 0 || newline_offsets.empty()) {
      return 0;
    }
    const auto lo = std::lower_bound(newline_offsets.begin(), newline_offsets.end(), start);
    const auto hi = std::lower_bound(lo, newline_offsets.end(), start + length);
    return static_cast<size_t>(hi - lo);
  }

  [[nodiscard]] size_t kth_newline_in_slice(size_t start, size_t k) const noexcept {
    const auto lo = std::lower_bound(newline_offsets.begin(), newline_offsets.end(), start);
    return *(lo + static_cast<std::ptrdiff_t>(k));
  }
};

namespace {

struct Piece {
  std::shared_ptr<const PieceTable::BufferChunk> chunk;
  size_t start = 0;
  size_t length = 0;
  size_t newlines = 0;
};

}  // namespace

struct PieceTable::Node {
  Piece piece;
  std::shared_ptr<const Node> left;
  std::shared_ptr<const Node> right;
  size_t subtree_bytes = 0;
  size_t subtree_newlines = 0;
  size_t subtree_pieces = 0;
  int height = 1;
};

namespace {

using NodePtr = std::shared_ptr<const PieceTable::Node>;

[[nodiscard]] int node_height(const NodePtr& n) noexcept { return n ? n->height : 0; }
[[nodiscard]] size_t node_bytes(const NodePtr& n) noexcept { return n ? n->subtree_bytes : 0; }
[[nodiscard]] size_t node_newlines(const NodePtr& n) noexcept { return n ? n->subtree_newlines : 0; }
[[nodiscard]] size_t node_pieces(const NodePtr& n) noexcept { return n ? n->subtree_pieces : 0; }

[[nodiscard]] NodePtr make_node(Piece p, NodePtr left, NodePtr right) {
  auto n = std::make_shared<PieceTable::Node>();
  n->subtree_bytes = node_bytes(left) + p.length + node_bytes(right);
  n->subtree_newlines = node_newlines(left) + p.newlines + node_newlines(right);
  n->subtree_pieces = node_pieces(left) + 1 + node_pieces(right);
  n->height = 1 + (std::max)(node_height(left), node_height(right));
  n->piece = std::move(p);
  n->left = std::move(left);
  n->right = std::move(right);
  return n;
}

[[nodiscard]] NodePtr rotate_right(const NodePtr& y) {
  const NodePtr& x = y->left;
  NodePtr new_y = make_node(y->piece, x->right, y->right);
  return make_node(x->piece, x->left, std::move(new_y));
}

[[nodiscard]] NodePtr rotate_left(const NodePtr& x) {
  const NodePtr& y = x->right;
  NodePtr new_x = make_node(x->piece, x->left, y->left);
  return make_node(y->piece, std::move(new_x), y->right);
}

[[nodiscard]] NodePtr rebalance(NodePtr n) {
  if (!n) return nullptr;
  const int bf = node_height(n->left) - node_height(n->right);
  if (bf > 1) {
    if (node_height(n->left->left) >= node_height(n->left->right)) {
      return rotate_right(n);
    }
    return rotate_right(make_node(n->piece, rotate_left(n->left), n->right));
  }
  if (bf < -1) {
    if (node_height(n->right->right) >= node_height(n->right->left)) {
      return rotate_left(n);
    }
    return rotate_left(make_node(n->piece, n->left, rotate_right(n->right)));
  }
  return n;
}

[[nodiscard]] NodePtr join_trees(const NodePtr& left, Piece mid, const NodePtr& right) {
  const int hl = node_height(left);
  const int hr = node_height(right);
  if (std::abs(hl - hr) <= 1) {
    return make_node(std::move(mid), left, right);
  }
  if (hl > hr + 1) {
    NodePtr new_right = join_trees(left->right, std::move(mid), right);
    return rebalance(make_node(left->piece, left->left, std::move(new_right)));
  }
  NodePtr new_left = join_trees(left, std::move(mid), right->left);
  return rebalance(make_node(right->piece, std::move(new_left), right->right));
}

[[nodiscard]] std::pair<Piece, NodePtr> pop_min_piece(const NodePtr& n) {
  if (!n->left) {
    return {n->piece, n->right};
  }
  auto [min_p, new_left] = pop_min_piece(n->left);
  return {std::move(min_p), join_trees(new_left, n->piece, n->right)};
}

[[nodiscard]] std::pair<NodePtr, Piece> pop_max_piece(const NodePtr& n) {
  if (!n->right) {
    return {n->left, n->piece};
  }
  auto [new_right, max_p] = pop_max_piece(n->right);
  return {join_trees(n->left, n->piece, new_right), std::move(max_p)};
}

[[nodiscard]] NodePtr concat_trees(const NodePtr& left, const NodePtr& right) {
  if (!left) return right;
  if (!right) return left;
  auto [min_p, right_rest] = pop_min_piece(right);
  return join_trees(left, std::move(min_p), right_rest);
}

[[nodiscard]] NodePtr append_or_coalesce_rightmost(const NodePtr& left, Piece next_piece) {
  if (!left) {
    return make_node(std::move(next_piece), nullptr, nullptr);
  }
  auto [left_init, last_p] = pop_max_piece(left);
  if (last_p.chunk.get() == next_piece.chunk.get() &&
      last_p.start + last_p.length == next_piece.start) {
    Piece merged = {last_p.chunk, last_p.start, last_p.length + next_piece.length,
                 last_p.newlines + next_piece.newlines};
    return join_trees(left_init, std::move(merged), nullptr);
  }
  NodePtr restored_left = join_trees(left_init, std::move(last_p), nullptr);
  return join_trees(restored_left, std::move(next_piece), nullptr);
}

[[nodiscard]] std::pair<NodePtr, NodePtr> split_at_byte(const NodePtr& n, size_t offset) {
  if (!n) return {nullptr, nullptr};
  if (offset == 0) return {nullptr, n};
  if (offset >= n->subtree_bytes) return {n, nullptr};

  const size_t left_bytes = node_bytes(n->left);
  const size_t piece_end = left_bytes + n->piece.length;
  if (offset <= left_bytes) {
    auto [ll, lr] = split_at_byte(n->left, offset);
    return {std::move(ll), join_trees(lr, n->piece, n->right)};
  }
  if (offset >= piece_end) {
    auto [rl, rr] = split_at_byte(n->right, offset - piece_end);
    return {join_trees(n->left, n->piece, rl), std::move(rr)};
  }

  const size_t prefix_len = offset - left_bytes;
  const size_t suffix_len = n->piece.length - prefix_len;
  const size_t prefix_nl = n->piece.chunk->count_newlines(n->piece.start, prefix_len);
  Piece left_p = {n->piece.chunk, n->piece.start, prefix_len, prefix_nl};
  Piece right_p = {n->piece.chunk, n->piece.start + prefix_len, suffix_len,
                n->piece.newlines - prefix_nl};
  return {join_trees(n->left, std::move(left_p), nullptr),
          join_trees(nullptr, std::move(right_p), n->right)};
}

[[nodiscard]] char byte_at_tree(const NodePtr& root, size_t total_bytes, size_t offset) noexcept {
  if (offset >= total_bytes) return '\0';
  const PieceTable::Node* cur = root.get();
  while (cur != nullptr) {
    const size_t left_bytes = node_bytes(cur->left);
    if (offset < left_bytes) {
      cur = cur->left.get();
    } else if (offset < left_bytes + cur->piece.length) {
      return cur->piece.chunk->bytes()[cur->piece.start + (offset - left_bytes)];
    } else {
      offset -= (left_bytes + cur->piece.length);
      cur = cur->right.get();
    }
  }
  return '\0';
}

void collect_slice(const NodePtr& n, size_t start, size_t end, std::string& out) {
  if (!n || start >= end) return;
  const size_t left_bytes = node_bytes(n->left);
  if (start < left_bytes) {
    collect_slice(n->left, start, (std::min)(end, left_bytes), out);
  }
  const size_t piece_start = left_bytes;
  const size_t piece_end = left_bytes + n->piece.length;
  const size_t ov_start = (std::max)(start, piece_start);
  const size_t ov_end = (std::min)(end, piece_end);
  if (ov_start < ov_end) {
    out.append(n->piece.chunk->bytes() + n->piece.start + (ov_start - piece_start), ov_end - ov_start);
  }
  if (end > piece_end) {
    collect_slice(n->right, start > piece_end ? (start - piece_end) : 0, end - piece_end, out);
  }
}

[[nodiscard]] std::string slice_tree(const NodePtr& root,
                                     size_t total_bytes,
                                     size_t byte_offset,
                                     size_t byte_len) {
  if (byte_offset >= total_bytes || byte_len == 0) return {};
  const size_t clamped_len = (std::min)(byte_len, total_bytes - byte_offset);
  std::string out;
  out.reserve(clamped_len);
  collect_slice(root, byte_offset, byte_offset + clamped_len, out);
  return out;
}

[[nodiscard]] size_t nth_newline_byte_offset(const NodePtr& root, size_t k) noexcept {
  const PieceTable::Node* cur = root.get();
  size_t base_byte = 0;
  while (cur != nullptr) {
    const size_t left_nl = node_newlines(cur->left);
    const size_t left_bytes = node_bytes(cur->left);
    if (k < left_nl) {
      cur = cur->left.get();
    } else if (k < left_nl + cur->piece.newlines) {
      const size_t local_k = k - left_nl;
      const size_t chunk_nl = cur->piece.chunk->kth_newline_in_slice(cur->piece.start, local_k);
      return base_byte + left_bytes + (chunk_nl - cur->piece.start);
    } else {
      k -= (left_nl + cur->piece.newlines);
      base_byte += left_bytes + cur->piece.length;
      cur = cur->right.get();
    }
  }
  return base_byte;
}

[[nodiscard]] size_t count_newlines_before(const NodePtr& root, size_t byte_offset) noexcept {
  const PieceTable::Node* cur = root.get();
  size_t rem = byte_offset;
  size_t nl_acc = 0;
  while (cur != nullptr && rem > 0) {
    const size_t left_bytes = node_bytes(cur->left);
    if (rem <= left_bytes) {
      cur = cur->left.get();
    } else {
      nl_acc += node_newlines(cur->left);
      rem -= left_bytes;
      if (rem < cur->piece.length) {
        nl_acc += cur->piece.chunk->count_newlines(cur->piece.start, rem);
        break;
      }
      nl_acc += cur->piece.newlines;
      rem -= cur->piece.length;
      cur = cur->right.get();
    }
  }
  return nl_acc;
}

[[nodiscard]] LineRange line_range_tree(const NodePtr& root,
                                        size_t total_bytes,
                                        size_t total_newlines,
                                        size_t line) noexcept {
  const size_t total_lines = total_newlines + 1;
  if (line >= total_lines) {
    return LineRange{total_bytes, total_bytes, total_bytes};
  }
  const size_t start_byte = (line == 0) ? 0 : (nth_newline_byte_offset(root, line - 1) + 1);
  if (line < total_newlines) {
    const size_t nl_pos = nth_newline_byte_offset(root, line);
    const size_t end_byte = nl_pos + 1;
    const size_t content_end =
        (nl_pos > start_byte && byte_at_tree(root, total_bytes, nl_pos - 1) == '\r') ? (nl_pos - 1)
                                                                                     : nl_pos;
    return LineRange{start_byte, content_end, end_byte};
  }
  return LineRange{start_byte, total_bytes, total_bytes};
}

[[nodiscard]] bool is_char_boundary_tree(const NodePtr& root,
                                         size_t total_bytes,
                                         size_t offset) noexcept {
  if (offset == 0 || offset == total_bytes) return true;
  if (offset > total_bytes) return false;
  const auto b = static_cast<uint8_t>(byte_at_tree(root, total_bytes, offset));
  if (!utf8::is_continuation_byte(b)) return true;

  for (size_t back = 1; back <= 3 && back <= offset; ++back) {
    const size_t lead_pos = offset - back;
    const auto lead = static_cast<uint8_t>(byte_at_tree(root, total_bytes, lead_pos));
    if (!utf8::is_continuation_byte(lead)) {
      const size_t seq_len = utf8::sequence_length_from_lead(lead);
      if (back < seq_len && lead_pos + seq_len <= total_bytes) {
        bool all_cont = true;
        for (size_t k = 1; k < seq_len; ++k) {
          if (!utf8::is_continuation_byte(
                  static_cast<uint8_t>(byte_at_tree(root, total_bytes, lead_pos + k)))) {
            all_cont = false;
            break;
          }
        }
        if (all_cont) return false;
      }
      return true;
    }
  }
  return true;
}

[[nodiscard]] size_t clamp_left_tree(const NodePtr& root,
                                     size_t total_bytes,
                                     size_t offset) noexcept {
  if (offset >= total_bytes) return total_bytes;
  while (offset > 0 && !is_char_boundary_tree(root, total_bytes, offset)) {
    --offset;
  }
  return offset;
}

[[nodiscard]] size_t clamp_right_tree(const NodePtr& root,
                                      size_t total_bytes,
                                      size_t offset) noexcept {
  if (offset >= total_bytes) return total_bytes;
  while (offset < total_bytes && !is_char_boundary_tree(root, total_bytes, offset)) {
    ++offset;
  }
  return offset;
}

[[nodiscard]] size_t prev_cp_tree(const NodePtr& root, size_t total_bytes, size_t offset) noexcept {
  if (offset == 0 || total_bytes == 0) return 0;
  offset = (std::min)(offset, total_bytes);
  if (!is_char_boundary_tree(root, total_bytes, offset)) {
    return clamp_left_tree(root, total_bytes, offset);
  }
  if (offset >= 2 && byte_at_tree(root, total_bytes, offset - 1) == '\n' &&
      byte_at_tree(root, total_bytes, offset - 2) == '\r') {
    return offset - 2;
  }
  size_t pos = offset - 1;
  while (pos > 0 && !is_char_boundary_tree(root, total_bytes, pos)) {
    --pos;
  }
  return pos;
}

[[nodiscard]] size_t next_cp_tree(const NodePtr& root, size_t total_bytes, size_t offset) noexcept {
  if (offset >= total_bytes) return total_bytes;
  offset = clamp_left_tree(root, total_bytes, offset);
  if (byte_at_tree(root, total_bytes, offset) == '\r' && offset + 1 < total_bytes &&
      byte_at_tree(root, total_bytes, offset + 1) == '\n') {
    return offset + 2;
  }
  size_t pos = offset + 1;
  while (pos < total_bytes && !is_char_boundary_tree(root, total_bytes, pos)) {
    ++pos;
  }
  return pos;
}

[[nodiscard]] TextPoint offset_to_point_tree(const NodePtr& root,
                                             size_t total_bytes,
                                             size_t total_newlines,
                                             size_t byte_offset) noexcept {
  const size_t clamped = (std::min)(byte_offset, total_bytes);
  const size_t line = count_newlines_before(root, clamped);
  const size_t line_start =
      (line == 0 || total_newlines == 0) ? 0 : (nth_newline_byte_offset(root, line - 1) + 1);
  return TextPoint{line, clamped - line_start};
}

[[nodiscard]] size_t point_to_offset_tree(const NodePtr& root,
                                          size_t total_bytes,
                                          size_t total_newlines,
                                          TextPoint point) noexcept {
  const size_t line = (std::min)(point.line, total_newlines);
  const LineRange lr = line_range_tree(root, total_bytes, total_newlines, line);
  const size_t col = (std::min)(point.column, lr.content_length());
  return clamp_left_tree(root, total_bytes, lr.start_byte + col);
}

}  // namespace

// --- PieceTable::Snapshot ---

PieceTable::Snapshot::Snapshot(std::shared_ptr<const Node> root,
                               size_t total_bytes,
                               size_t total_newlines,
                               size_t piece_count) noexcept
    : m_root(std::move(root)),
      m_totalBytes(total_bytes),
      m_totalNewlines(total_newlines),
      m_pieceCount(piece_count) {}

std::string PieceTable::Snapshot::text() const {
  return slice_tree(m_root, m_totalBytes, 0, m_totalBytes);
}

std::string PieceTable::Snapshot::slice(size_t byte_offset, size_t byte_len) const {
  return slice_tree(m_root, m_totalBytes, byte_offset, byte_len);
}

char PieceTable::Snapshot::byte_at(size_t byte_offset) const {
  return byte_at_tree(m_root, m_totalBytes, byte_offset);
}

LineRange PieceTable::Snapshot::line_range(size_t line) const {
  return line_range_tree(m_root, m_totalBytes, m_totalNewlines, line);
}

std::string PieceTable::Snapshot::line_text(size_t line) const {
  const LineRange lr = line_range(line);
  return slice(lr.start_byte, lr.content_length());
}

TextPoint PieceTable::Snapshot::offset_to_point(size_t byte_offset) const {
  return offset_to_point_tree(m_root, m_totalBytes, m_totalNewlines, byte_offset);
}

size_t PieceTable::Snapshot::point_to_offset(TextPoint point) const {
  return point_to_offset_tree(m_root, m_totalBytes, m_totalNewlines, point);
}

bool PieceTable::Snapshot::is_char_boundary(size_t byte_offset) const {
  return is_char_boundary_tree(m_root, m_totalBytes, byte_offset);
}

size_t PieceTable::Snapshot::clamp_to_char_boundary_left(size_t byte_offset) const {
  return clamp_left_tree(m_root, m_totalBytes, byte_offset);
}

size_t PieceTable::Snapshot::clamp_to_char_boundary_right(size_t byte_offset) const {
  return clamp_right_tree(m_root, m_totalBytes, byte_offset);
}

size_t PieceTable::Snapshot::prev_codepoint_offset(size_t byte_offset) const {
  return prev_cp_tree(m_root, m_totalBytes, byte_offset);
}

size_t PieceTable::Snapshot::next_codepoint_offset(size_t byte_offset) const {
  return next_cp_tree(m_root, m_totalBytes, byte_offset);
}

// --- PieceTable ---

PieceTable::PieceTable() = default;

PieceTable::PieceTable(std::string_view initial_utf8) { reset(initial_utf8); }

void PieceTable::reset(std::string_view initial_utf8) {
  m_activeAddChunk.reset();
  if (initial_utf8.empty()) {
    m_original.reset();
    m_root.reset();
    m_totalBytes = 0;
    m_totalNewlines = 0;
    m_pieceCount = 0;
    return;
  }
  auto orig = std::make_shared<BufferChunk>(initial_utf8);
  const size_t nl = orig->newline_offsets.size();
  m_original = orig;
  Piece p = {orig, 0, initial_utf8.size(), nl};
  m_root = make_node(std::move(p), nullptr, nullptr);
  m_totalBytes = m_root->subtree_bytes;
  m_totalNewlines = m_root->subtree_newlines;
  m_pieceCount = m_root->subtree_pieces;
}

void PieceTable::reset_mapped(MappedBuffer mapped) {
  m_activeAddChunk.reset();
  if (mapped.data == nullptr || mapped.size == 0) {
    m_original.reset();
    m_root.reset();
    m_totalBytes = 0;
    m_totalNewlines = 0;
    m_pieceCount = 0;
    return;
  }
  const size_t total = mapped.size;
  auto orig = std::make_shared<BufferChunk>(std::move(mapped));
  const size_t nl = orig->newline_offsets.size();
  m_original = orig;
  Piece p = {orig, 0, total, nl};
  m_root = make_node(std::move(p), nullptr, nullptr);
  m_totalBytes = m_root->subtree_bytes;
  m_totalNewlines = m_root->subtree_newlines;
  m_pieceCount = m_root->subtree_pieces;
}

bool PieceTable::is_mapped_original() const noexcept {
  return m_original != nullptr && m_original->mapped_backing;
}

namespace {

void collect_pieces_inorder(const NodePtr& n, std::vector<Piece>& out) {
  if (!n) return;
  collect_pieces_inorder(n->left, out);
  out.push_back(n->piece);
  collect_pieces_inorder(n->right, out);
}

[[nodiscard]] NodePtr build_balanced_tree(const std::vector<Piece>& pieces, size_t lo, size_t hi) {
  if (lo >= hi) return nullptr;
  const size_t mid = lo + (hi - lo) / 2;
  NodePtr left = build_balanced_tree(pieces, lo, mid);
  NodePtr right = build_balanced_tree(pieces, mid + 1, hi);
  return make_node(pieces[mid], std::move(left), std::move(right));
}

}  // namespace

void PieceTable::apply_batch(const std::vector<BatchEdit>& sorted_asc_edits) {
  if (sorted_asc_edits.empty()) return;

  std::vector<Piece> old_pieces;
  old_pieces.reserve(m_pieceCount);
  collect_pieces_inorder(m_root, old_pieces);

  size_t total_ins = 0;
  for (const auto& e : sorted_asc_edits) total_ins += e.insert_utf8.size();
  auto add_chunk = std::make_shared<BufferChunk>();
  add_chunk->data.reserve(total_ins);

  std::vector<Piece> result;
  result.reserve(old_pieces.size() + sorted_asc_edits.size() * 2 + 1);
  size_t p_idx = 0, p_doc_start = 0, p_consumed = 0;

  auto advance_old_until = [&](size_t target, bool emit) {
    while (p_idx < old_pieces.size()) {
      const Piece& cur = old_pieces[p_idx];
      const size_t pos = p_doc_start + p_consumed, end = p_doc_start + cur.length;
      if (pos >= target) break;
      const size_t take = (std::min)(target - pos, end - pos);
      if (emit && take > 0) {
        const size_t s = cur.start + p_consumed;
        const size_t nl = (p_consumed == 0 && take == cur.length)
                              ? cur.newlines : cur.chunk->count_newlines(s, take);
        result.push_back(Piece{cur.chunk, s, take, nl});
      }
      p_consumed += take;
      if (p_consumed >= cur.length) { p_doc_start = end; p_consumed = 0; ++p_idx; }
    }
  };

  for (const auto& e : sorted_asc_edits) {
    advance_old_until(e.start_byte, true);
    if (e.delete_len > 0) advance_old_until(e.start_byte + e.delete_len, false);
    if (!e.insert_utf8.empty()) {
      size_t ins_nl = 0;
      const size_t off = add_chunk->append(e.insert_utf8, &ins_nl);
      result.push_back(Piece{add_chunk, off, e.insert_utf8.size(), ins_nl});
    }
  }
  advance_old_until(m_totalBytes, true);

  m_activeAddChunk.reset();
  m_root = build_balanced_tree(result, 0, result.size());
  m_totalBytes = node_bytes(m_root);
  m_totalNewlines = node_newlines(m_root);
  m_pieceCount = node_pieces(m_root);
}

void PieceTable::insert(size_t byte_offset, std::string_view utf8) {
  if (utf8.empty()) return;
  const size_t target = clamp_to_char_boundary_left((std::min)(byte_offset, m_totalBytes));

  if (!m_activeAddChunk) {
    m_activeAddChunk = std::make_shared<BufferChunk>();
    m_activeAddChunk->data.reserve(65536);
  } else if (m_activeAddChunk->data.size() + utf8.size() > 262144 &&
             m_activeAddChunk->data.size() >= 65536) {
    m_activeAddChunk = std::make_shared<BufferChunk>();
    m_activeAddChunk->data.reserve(std::max<size_t>(65536, utf8.size()));
  }

  size_t added_nl = 0;
  const size_t start_in_add = m_activeAddChunk->append(utf8, &added_nl);
  Piece new_piece = {m_activeAddChunk, start_in_add, utf8.size(), added_nl};

  auto [left, right] = split_at_byte(m_root, target);
  NodePtr left_with_new = append_or_coalesce_rightmost(left, std::move(new_piece));
  m_root = concat_trees(left_with_new, right);
  m_totalBytes = node_bytes(m_root);
  m_totalNewlines = node_newlines(m_root);
  m_pieceCount = node_pieces(m_root);
}

void PieceTable::erase(size_t byte_offset, size_t byte_len) {
  if (byte_len == 0 || byte_offset >= m_totalBytes) return;
  const size_t start = clamp_to_char_boundary_left(byte_offset);
  const size_t raw_end =
      (byte_len > m_totalBytes - byte_offset) ? m_totalBytes : (byte_offset + byte_len);
  const size_t end = clamp_to_char_boundary_right(raw_end);
  if (end <= start) return;

  auto [left, mid_and_right] = split_at_byte(m_root, start);
  auto [discarded_mid, right] = split_at_byte(mid_and_right, end - start);
  (void)discarded_mid;
  m_root = concat_trees(left, right);
  m_totalBytes = node_bytes(m_root);
  m_totalNewlines = node_newlines(m_root);
  m_pieceCount = node_pieces(m_root);
}

std::string PieceTable::text() const { return slice_tree(m_root, m_totalBytes, 0, m_totalBytes); }

std::string PieceTable::slice(size_t byte_offset, size_t byte_len) const {
  return slice_tree(m_root, m_totalBytes, byte_offset, byte_len);
}

char PieceTable::byte_at(size_t byte_offset) const {
  return byte_at_tree(m_root, m_totalBytes, byte_offset);
}

LineRange PieceTable::line_range(size_t line) const {
  return line_range_tree(m_root, m_totalBytes, m_totalNewlines, line);
}

std::string PieceTable::line_text(size_t line) const {
  const LineRange lr = line_range(line);
  return slice(lr.start_byte, lr.content_length());
}

TextPoint PieceTable::offset_to_point(size_t byte_offset) const {
  return offset_to_point_tree(m_root, m_totalBytes, m_totalNewlines, byte_offset);
}

size_t PieceTable::point_to_offset(TextPoint point) const {
  return point_to_offset_tree(m_root, m_totalBytes, m_totalNewlines, point);
}

bool PieceTable::is_char_boundary(size_t byte_offset) const {
  return is_char_boundary_tree(m_root, m_totalBytes, byte_offset);
}

size_t PieceTable::clamp_to_char_boundary_left(size_t byte_offset) const {
  return clamp_left_tree(m_root, m_totalBytes, byte_offset);
}

size_t PieceTable::clamp_to_char_boundary_right(size_t byte_offset) const {
  return clamp_right_tree(m_root, m_totalBytes, byte_offset);
}

size_t PieceTable::prev_codepoint_offset(size_t byte_offset) const {
  return prev_cp_tree(m_root, m_totalBytes, byte_offset);
}

size_t PieceTable::next_codepoint_offset(size_t byte_offset) const {
  return next_cp_tree(m_root, m_totalBytes, byte_offset);
}

size_t PieceTable::visual_column(size_t line, size_t byte_col, size_t tab_width) const {
  const size_t tw = (tab_width == 0) ? 4 : tab_width;
  const std::string content = line_text(line);
  const size_t limit = (std::min)(byte_col, content.size());
  size_t pos = 0;
  size_t vis = 0;
  while (pos < limit) {
    size_t next = 0;
    const uint32_t cp = utf8::decode_next(content, pos, &next);
    if (cp == '\t') {
      vis = ((vis / tw) + 1) * tw;
    } else {
      ++vis;
    }
    pos = next;
  }
  return vis;
}

size_t PieceTable::byte_col_for_visual_column(size_t line,
                                              size_t target_visual_col,
                                              size_t tab_width) const {
  const size_t tw = (tab_width == 0) ? 4 : tab_width;
  const std::string content = line_text(line);
  size_t pos = 0;
  size_t vis = 0;
  while (pos < content.size()) {
    if (vis >= target_visual_col) return pos;
    size_t next = 0;
    const uint32_t cp = utf8::decode_next(content, pos, &next);
    const size_t next_vis = (cp == '\t') ? (((vis / tw) + 1) * tw) : (vis + 1);
    if (next_vis > target_visual_col) {
      return (target_visual_col - vis <= next_vis - target_visual_col) ? pos : next;
    }
    vis = next_vis;
    pos = next;
  }
  return content.size();
}

PieceTable::Snapshot PieceTable::snapshot() const {
  m_activeAddChunk.reset();
  return Snapshot(m_root, m_totalBytes, m_totalNewlines, m_pieceCount);
}

}  // namespace gridlock::core::editor
