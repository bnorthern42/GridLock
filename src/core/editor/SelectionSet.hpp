/**
 * @file SelectionSet.hpp
 * @brief Sorted, automatically merged multi-cursor selection container and UTF-8 navigation engine.
 */

#pragma once

#include "EditorTypes.hpp"
#include "PieceTable.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace gridlock::core::editor {

/**
 * @struct SelectionRange
 * @brief Represents one cursor/selection with `anchor_byte`, moving `active_byte`, and optional `preferred_visual_col`.
 */
struct SelectionRange {
  size_t anchor_byte = 0;                           ///< Fixed anchor UTF-8 byte offset.
  size_t active_byte = 0;                           ///< Moving caret UTF-8 byte offset.
  std::optional<size_t> preferred_visual_col{};     ///< Sticky visual column preserved across vertical motion.

  /** @brief Constructs a zero-width caret at `byte_offset`. */
  [[nodiscard]] static constexpr SelectionRange caret(
      size_t byte_offset,
      std::optional<size_t> visual_col = std::nullopt) noexcept {
    return SelectionRange{byte_offset, byte_offset, visual_col};
  }

  /** @brief Returns `min(anchor_byte, active_byte)`. */
  [[nodiscard]] constexpr size_t start_byte() const noexcept {
    return (std::min)(anchor_byte, active_byte);
  }

  /** @brief Returns `max(anchor_byte, active_byte)`. */
  [[nodiscard]] constexpr size_t end_byte() const noexcept {
    return (std::max)(anchor_byte, active_byte);
  }

  /** @brief Returns selected byte span length (`end_byte() - start_byte()`). */
  [[nodiscard]] constexpr size_t byte_length() const noexcept {
    return end_byte() - start_byte();
  }

  /** @brief Returns true when `anchor_byte == active_byte`. */
  [[nodiscard]] constexpr bool is_caret() const noexcept {
    return anchor_byte == active_byte;
  }

  /** @brief Returns true when the active caret sits at the left end (`active_byte < anchor_byte`). */
  [[nodiscard]] constexpr bool is_reversed() const noexcept {
    return active_byte < anchor_byte;
  }

  constexpr bool operator==(const SelectionRange&) const noexcept = default;
};

/**
 * @class SelectionSet
 * @brief Invariant-preserving collection of `>= 1` sorted, non-overlapping `SelectionRange` items.
 */
class SelectionSet {
 public:
  /** @brief Constructs a `SelectionSet` with a single caret at byte `0`. */
  SelectionSet();

  /** @brief Constructs a `SelectionSet` with a single `SelectionRange`. */
  explicit SelectionSet(SelectionRange single);

  /** @brief Returns all sorted, normalized selections. */
  [[nodiscard]] std::span<const SelectionRange> ranges() const noexcept { return m_ranges; }

  /** @brief Returns the number of active cursors/selections (`>= 1`). */
  [[nodiscard]] size_t size() const noexcept { return m_ranges.size(); }

  /** @brief Returns true when more than one cursor/selection is active. */
  [[nodiscard]] bool is_multi_cursor() const noexcept { return m_ranges.size() > 1; }

  /** @brief Returns the index of the primary selection within `ranges()`. */
  [[nodiscard]] size_t primary_index() const noexcept { return m_primaryIndex; }

  /** @brief Returns the primary `SelectionRange`. */
  [[nodiscard]] const SelectionRange& primary() const noexcept { return m_ranges[m_primaryIndex]; }

  /** @brief Replaces all selections with a single `range`. */
  void set_single(SelectionRange range);

  /** @brief Replaces all selections with `ranges`, sorting and merging overlaps while tracking `primary_idx`. */
  void set_ranges(std::vector<SelectionRange> ranges, size_t primary_idx = 0);

  /** @brief Adds a new zero-width caret at `byte_offset` and marks it primary (merging if overlapping). */
  void add_cursor(size_t byte_offset);

  /** @brief Adds `range` and marks it primary (merging if overlapping). */
  void add_selection(SelectionRange range);

  /** @brief Discards all secondary cursors, keeping only `primary()`. */
  void clear_secondary();

  /** @brief Clamps all offsets onto valid UTF-8 codepoint boundaries within `[0, table.byte_length()]`. */
  void clamp_to_buffer(const PieceTable& table);

  /** @brief Moves all cursors left by one UTF-8 codepoint (or collapses non-empty selections when `!extend`). */
  void move_left(const PieceTable& table, bool extend = false);

  /** @brief Moves all cursors right by one UTF-8 codepoint (or collapses non-empty selections when `!extend`). */
  void move_right(const PieceTable& table, bool extend = false);

  /** @brief Moves all cursors up one line while preserving `preferred_visual_col`. */
  void move_up(const PieceTable& table, bool extend = false, size_t tab_width = 4);

  /** @brief Moves all cursors down one line while preserving `preferred_visual_col`. */
  void move_down(const PieceTable& table, bool extend = false, size_t tab_width = 4);

  /** @brief Jumps all cursors backward to the previous word boundary. */
  void move_word_left(const PieceTable& table, bool extend = false);

  /** @brief Jumps all cursors forward to the next word boundary. */
  void move_word_right(const PieceTable& table, bool extend = false);

  /** @brief Moves all cursors to the start of their current line. */
  void move_line_start(const PieceTable& table, bool extend = false);

  /** @brief Moves all cursors to the content end of their current line. */
  void move_line_end(const PieceTable& table, bool extend = false);

  /** @brief Selects `[0, table.byte_length())` as a single selection. */
  void select_all(const PieceTable& table);

  /**
   * @brief Builds a rectangular column/box selection spanning `[start_line..end_line]` and
   *        UTF-8 codepoint columns `[start_col..end_col]`, clamping cleanly on shorter lines.
   */
  void setBoxSelection(const PieceTable& table,
                       size_t start_line,
                       size_t start_col,
                       size_t end_line,
                       size_t end_col);

  /**
   * @brief Implements `Ctrl+D`: expands a caret to the word under cursor, or selects the next occurrence of `primary()`.
   * @return True if a word was selected or a new occurrence was added; false if none remained.
   */
  bool add_next_occurrence(const PieceTable& table);

  /**
   * @brief Expands every cursor/selection to its next strictly enclosing AST byte range (`Alt+Up`),
   *        pushing the previous selection snapshot onto the AST shrink stack.
   */
  bool expand_ast_selection(const PieceTable& table);

  /**
   * @brief Pops the most recent AST selection snapshot (`Alt+Down`), restoring the exact prior ranges.
   */
  bool shrink_ast_selection();

  /** @brief Clears the incremental AST selection history stack. */
  void clear_ast_history() noexcept { m_astHistory.clear(); }

  bool operator==(const SelectionSet& other) const noexcept {
    return m_ranges == other.m_ranges && m_primaryIndex == other.m_primaryIndex;
  }

 private:
  struct AstSnapshot {
    std::vector<SelectionRange> ranges;
    size_t primary_index = 0;
  };

  void normalize();

  std::vector<SelectionRange> m_ranges;
  size_t m_primaryIndex = 0;
  std::vector<AstSnapshot> m_astHistory;
};

}  // namespace gridlock::core::editor
