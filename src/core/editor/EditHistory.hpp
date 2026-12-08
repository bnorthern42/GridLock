/**
 * @file EditHistory.hpp
 * @brief Atomic multi-cursor undo/redo stack with contiguous single-character typing coalescing.
 */

#pragma once

#include "AnchorStore.hpp"
#include "EditorTypes.hpp"
#include "PieceTable.hpp"
#include "SelectionSet.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gridlock::core::editor {

/**
 * @enum TransactionKind
 * @brief Categorizes an edit batch to control typing coalescing across adjacent keystrokes.
 */
enum class TransactionKind : uint8_t {
  Other = 0,       ///< Non-coalescing edit (multi-char paste, newline, programmatic replacement).
  InsertChar = 1,  ///< Single non-newline UTF-8 codepoint insertion eligible for contiguous coalescing.
  DeleteChar = 2,  ///< Backspace / forward-delete batch (non-coalescing with insertions).
};

/**
 * @struct SingleEdit
 * @brief One byte-range replacement within an atomic multi-cursor `EditTransaction`.
 *
 * `post_offset` is the start byte offset at the moment edit `i` executes sequentially
 * (`0 .. K-1`), which is invariant for both forward `redo` (`0 .. K-1`) and reverse `undo` (`K-1 .. 0`).
 */
struct SingleEdit {
  size_t pre_offset = 0;                       ///< Start byte offset in the pre-transaction document.
  size_t post_offset = 0;                      ///< Start byte offset when preceding edits `0..i-1` are applied.
  std::string deleted_text;                    ///< Exact UTF-8 bytes erased from `PieceTable`.
  std::string inserted_text;                   ///< Exact UTF-8 bytes inserted into `PieceTable`.
  std::vector<SavedAnchorOffset> saved_anchors;  ///< Pre-edit positions of anchors touched by this edit.
};

/**
 * @struct EditTransaction
 * @brief Atomic multi-cursor batch capturing edits plus pre/post `SelectionSet` snapshots.
 */
struct EditTransaction {
  TransactionKind kind = TransactionKind::Other;
  std::vector<SingleEdit> edits;       ///< Sorted non-overlapping per-cursor edits (`0 .. K-1`).
  SelectionSet selections_before;      ///< `SelectionSet` prior to executing `edits`.
  SelectionSet selections_after;       ///< `SelectionSet` after executing `edits`.
};

/**
 * @class EditHistory
 * @brief Bounded undo/redo transaction manager supporting multi-cursor coalescing and explicit groups.
 */
class EditHistory {
 public:
  explicit EditHistory(size_t max_transactions = 2000);

  /** @brief Records a completed `EditTransaction`, clearing the redo stack and coalescing if eligible. */
  void push(EditTransaction tx);

  /** @brief Prevents the most recent undo transaction from coalescing with subsequent `InsertChar` edits. */
  void seal_coalescing() noexcept { m_canCoalesceLast = false; }

  /** @brief Begins an explicit compound undo group so all pushed transactions merge into one undo step. */
  void begin_group();

  /** @brief Ends an explicit compound undo group. */
  void end_group() noexcept;

  /** @brief Returns true if at least one transaction can be undone. */
  [[nodiscard]] bool can_undo() const noexcept { return !m_undoStack.empty(); }

  /** @brief Returns true if at least one transaction can be redone. */
  [[nodiscard]] bool can_redo() const noexcept { return !m_redoStack.empty(); }

  /** @brief Returns current number of undoable transactions on the stack. */
  [[nodiscard]] size_t undo_depth() const noexcept { return m_undoStack.size(); }

  /** @brief Returns current number of redoable transactions on the stack. */
  [[nodiscard]] size_t redo_depth() const noexcept { return m_redoStack.size(); }

  /** @brief Clears both undo and redo stacks. */
  void clear() noexcept;

  /**
   * @brief Reverses the top undo transaction against `table`, `selections`, and `anchors`.
   * @param deltas_out Optional vector receiving the incremental `BufferEditDelta` entries emitted during undo.
   * @return True if a transaction was undone; false if `can_undo()` was false.
   */
  bool undo(PieceTable& table,
            SelectionSet& selections,
            AnchorStore& anchors,
            std::vector<BufferEditDelta>* deltas_out = nullptr);

  /**
   * @brief Re-applies the top redo transaction against `table`, `selections`, and `anchors`.
   * @param deltas_out Optional vector receiving the incremental `BufferEditDelta` entries emitted during redo.
   * @return True if a transaction was redone; false if `can_redo()` was false.
   */
  bool redo(PieceTable& table,
            SelectionSet& selections,
            AnchorStore& anchors,
            std::vector<BufferEditDelta>* deltas_out = nullptr);

 private:
  static bool can_coalesce(const EditTransaction& prev, const EditTransaction& next) noexcept;
  static void merge_into(EditTransaction& prev, EditTransaction&& next);

  size_t m_maxTransactions = 2000;
  std::vector<EditTransaction> m_undoStack;
  std::vector<EditTransaction> m_redoStack;
  bool m_canCoalesceLast = false;
  size_t m_groupDepth = 0;
  bool m_groupHasInitialTx = false;
};

}  // namespace gridlock::core::editor
