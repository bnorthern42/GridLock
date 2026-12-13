/**
 * @file EditHistory.cpp
 * @brief Atomic multi-cursor undo/redo stack with contiguous single-character typing coalescing.
 */

#include "EditHistory.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::editor {

namespace {

[[nodiscard]] BufferEditDelta apply_piece_edit_with_delta(PieceTable& table,
                                                          size_t offset,
                                                          size_t deleted_len,
                                                          std::string_view inserted_text) {
  BufferEditDelta delta;
  delta.start_byte = offset;
  delta.old_end_byte = offset + deleted_len;
  delta.new_end_byte = offset + inserted_text.size();
  delta.start_point = table.offset_to_point(offset);
  delta.old_end_point =
      (deleted_len == 0) ? delta.start_point : table.offset_to_point(offset + deleted_len);
  if (deleted_len > 0) {
    table.erase(offset, deleted_len);
  }
  if (!inserted_text.empty()) {
    table.insert(offset, inserted_text);
  }
  delta.new_end_point = inserted_text.empty()
                            ? delta.start_point
                            : table.offset_to_point(offset + inserted_text.size());
  return delta;
}

}  // namespace

EditHistory::EditHistory(size_t max_transactions)
    : m_maxTransactions(max_transactions == 0 ? 1 : max_transactions) {}

void EditHistory::push(EditTransaction tx) {
  if (tx.edits.empty()) return;
  m_redoStack.clear();

  if (m_groupDepth > 0) {
    if (m_groupHasInitialTx && !m_undoStack.empty()) {
      auto& prev = m_undoStack.back();
      prev.kind = TransactionKind::Other;
      prev.edits.insert(prev.edits.end(), std::make_move_iterator(tx.edits.begin()),
                        std::make_move_iterator(tx.edits.end()));
      prev.selections_after = std::move(tx.selections_after);
      m_canCoalesceLast = false;
      return;
    }
    m_groupHasInitialTx = true;
    m_canCoalesceLast = false;
    if (m_undoStack.size() >= m_maxTransactions) {
      m_undoStack.erase(m_undoStack.begin());
    }
    m_undoStack.push_back(std::move(tx));
    return;
  }

  if (m_canCoalesceLast && !m_undoStack.empty() && can_coalesce(m_undoStack.back(), tx)) {
    merge_into(m_undoStack.back(), std::move(tx));
    return;
  }

  m_canCoalesceLast = (tx.kind == TransactionKind::InsertChar);
  if (m_undoStack.size() >= m_maxTransactions) {
    m_undoStack.erase(m_undoStack.begin());
  }
  m_undoStack.push_back(std::move(tx));
}

void EditHistory::begin_group() {
  if (m_groupDepth == 0) {
    m_groupHasInitialTx = false;
    m_canCoalesceLast = false;
  }
  ++m_groupDepth;
}

void EditHistory::end_group() noexcept {
  if (m_groupDepth > 0) {
    --m_groupDepth;
    if (m_groupDepth == 0) {
      m_groupHasInitialTx = false;
      m_canCoalesceLast = false;
    }
  }
}

void EditHistory::clear() noexcept {
  m_undoStack.clear();
  m_redoStack.clear();
  m_canCoalesceLast = false;
  m_groupDepth = 0;
  m_groupHasInitialTx = false;
}

bool EditHistory::undo(PieceTable& table,
                       SelectionSet& selections,
                       AnchorStore& anchors,
                       std::vector<BufferEditDelta>* deltas_out) {
  if (m_undoStack.empty()) return false;
  m_canCoalesceLast = false;

  EditTransaction tx = std::move(m_undoStack.back());
  m_undoStack.pop_back();

  if (deltas_out != nullptr) {
    deltas_out->clear();
    deltas_out->reserve(tx.edits.size());
  }

  for (size_t idx = tx.edits.size(); idx > 0; --idx) {
    const SingleEdit& edit = tx.edits[idx - 1];
    anchors.apply_edit(edit.post_offset, edit.inserted_text.size(), edit.deleted_text.size(),
                       nullptr);
    anchors.restore_saved_offsets(edit.saved_anchors);
    BufferEditDelta delta = apply_piece_edit_with_delta(
        table, edit.post_offset, edit.inserted_text.size(), edit.deleted_text);
    if (deltas_out != nullptr) {
      deltas_out->push_back(delta);
    }
  }

  selections = tx.selections_before;
  selections.clamp_to_buffer(table);
  m_redoStack.push_back(std::move(tx));
  return true;
}

bool EditHistory::redo(PieceTable& table,
                       SelectionSet& selections,
                       AnchorStore& anchors,
                       std::vector<BufferEditDelta>* deltas_out) {
  if (m_redoStack.empty()) return false;
  m_canCoalesceLast = false;

  EditTransaction tx = std::move(m_redoStack.back());
  m_redoStack.pop_back();

  if (deltas_out != nullptr) {
    deltas_out->clear();
    deltas_out->reserve(tx.edits.size());
  }

  for (auto& edit : tx.edits) {
    edit.saved_anchors.clear();
    anchors.apply_edit(edit.post_offset, edit.deleted_text.size(), edit.inserted_text.size(),
                       &edit.saved_anchors);
    BufferEditDelta delta = apply_piece_edit_with_delta(
        table, edit.post_offset, edit.deleted_text.size(), edit.inserted_text);
    if (deltas_out != nullptr) {
      deltas_out->push_back(delta);
    }
  }

  selections = tx.selections_after;
  selections.clamp_to_buffer(table);
  m_undoStack.push_back(std::move(tx));
  return true;
}

bool EditHistory::can_coalesce(const EditTransaction& prev,
                               const EditTransaction& next) noexcept {
  if (prev.kind != TransactionKind::InsertChar || next.kind != TransactionKind::InsertChar) {
    return false;
  }
  if (prev.edits.empty() || prev.edits.size() != next.edits.size()) {
    return false;
  }
  for (size_t i = 0; i < prev.edits.size(); ++i) {
    if (!next.edits[i].deleted_text.empty()) {
      return false;
    }
    if (next.edits[i].pre_offset !=
        prev.edits[i].post_offset + prev.edits[i].inserted_text.size()) {
      return false;
    }
  }
  return true;
}

void EditHistory::merge_into(EditTransaction& prev, EditTransaction&& next) {
  for (size_t i = 0; i < prev.edits.size(); ++i) {
    auto& dst = prev.edits[i];
    auto& src = next.edits[i];
    dst.post_offset = src.post_offset - dst.inserted_text.size();
    dst.inserted_text.append(src.inserted_text);
    for (const auto& saved : src.saved_anchors) {
      const bool exists = std::any_of(
          dst.saved_anchors.begin(), dst.saved_anchors.end(),
          [&](const SavedAnchorOffset& existing) { return existing.id == saved.id; });
      if (!exists) {
        dst.saved_anchors.push_back(saved);
      }
    }
  }
  prev.selections_after = std::move(next.selections_after);
}

}  // namespace gridlock::core::editor
