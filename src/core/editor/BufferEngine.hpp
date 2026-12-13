/**
 * @file BufferEngine.hpp
 * @brief Unified Qt-free C++23 text buffer facade coordinating `PieceTable`, `SelectionSet`,
 *        `EditHistory`, `AnchorStore`, monotonic revisions, and incremental change-delta callbacks.
 */

#pragma once

#include "AnchorStore.hpp"
#include "EditHistory.hpp"
#include "EditorTypes.hpp"
#include "PieceTable.hpp"
#include "SelectionSet.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::editor {

/**
 * @class BufferEngine
 * @brief Headless multi-cursor document engine backing source editing, breakpoints, and syntax parsing.
 */
class BufferEngine {
 public:
  using ChangeListenerId = uint64_t;
  using ChangeCallback = std::function<void(const BufferChangeEvent&)>;

  /** @brief Constructs an empty `BufferEngine` at revision `0`. */
  BufferEngine();

  /** @brief Constructs a `BufferEngine` initialized with `initial_utf8` at revision `0`. */
  explicit BufferEngine(std::string_view initial_utf8);

  /** @brief Replaces document contents, resets cursors/history, clamps anchors, and increments `revision()`. */
  void load_text(std::string_view utf8);

  /** @brief Replaces document contents with a zero-copy `MappedBuffer` (e.g. `QFile::map`). */
  void reset_mapped(PieceTable::MappedBuffer mapped);

  // --- Read-only document & coordinate queries ---

  [[nodiscard]] const PieceTable& piece_table() const noexcept { return m_table; }
  [[nodiscard]] PieceTable::Snapshot snapshot() const { return m_table.snapshot(); }
  [[nodiscard]] std::string text() const { return m_table.text(); }
  [[nodiscard]] std::string slice(size_t byte_offset, size_t byte_len) const {
    return m_table.slice(byte_offset, byte_len);
  }
  [[nodiscard]] size_t byte_length() const noexcept { return m_table.byte_length(); }
  [[nodiscard]] bool empty() const noexcept { return m_table.empty(); }
  [[nodiscard]] size_t line_count() const noexcept { return m_table.line_count(); }
  [[nodiscard]] LineRange line_range(size_t line) const { return m_table.line_range(line); }
  [[nodiscard]] std::string line_text(size_t line) const { return m_table.line_text(line); }
  [[nodiscard]] TextPoint offset_to_point(size_t byte_offset) const {
    return m_table.offset_to_point(byte_offset);
  }
  /** @brief Converts a UTF-8 byte offset to `(0-based line, 0-based UTF-8 codepoint column)`. */
  [[nodiscard]] std::pair<size_t, size_t> byte_to_line_codepoint_col(size_t byte_offset) const {
    const TextPoint pt = m_table.offset_to_point(byte_offset);
    const LineRange lr = m_table.line_range(pt.line);
    const std::string sub = m_table.slice(lr.start_byte, pt.column);
    size_t pos = 0;
    size_t col = 0;
    while (pos < sub.size()) {
      size_t next = pos;
      (void)utf8::decode_next(sub, pos, &next);
      if (next <= pos) break;
      pos = next;
      ++col;
    }
    return {pt.line, col};
  }
  [[nodiscard]] size_t point_to_offset(TextPoint point) const { return m_table.point_to_offset(point); }
  [[nodiscard]] uint64_t revision() const noexcept { return m_revision; }

  // --- Indentation settings ---

  void set_tab_width(size_t tab_width) noexcept { m_tabWidth = (tab_width == 0) ? 4 : tab_width; }
  [[nodiscard]] size_t tab_width() const noexcept { return m_tabWidth; }
  void set_indent_with_spaces(bool use_spaces) noexcept { m_indentWithSpaces = use_spaces; }
  [[nodiscard]] bool indent_with_spaces() const noexcept { return m_indentWithSpaces; }

  // --- Multi-cursor selection & navigation (automatically seals typing coalescing) ---

  [[nodiscard]] const SelectionSet& selections() const noexcept { return m_selections; }
  void set_cursor(size_t byte_offset);
  void set_cursor_point(TextPoint point);
  void set_selection(SelectionRange range);
  void set_selections(std::vector<SelectionRange> ranges, size_t primary_idx = 0);
  /** @brief Synchronizes split-pane selections without sealing undo coalescing or clearing AST history. */
  void sync_pane_selections(const SelectionSet& selections);
  void add_cursor(size_t byte_offset);
  void clear_secondary_cursors();

  void move_left(bool extend = false);
  void move_right(bool extend = false);
  void move_up(bool extend = false);
  void move_down(bool extend = false);
  void move_word_left(bool extend = false);
  void move_word_right(bool extend = false);
  void move_line_start(bool extend = false);
  void move_line_end(bool extend = false);
  void select_all();
  void set_box_selection(size_t start_line, size_t start_col, size_t end_line, size_t end_col);
  bool add_next_occurrence();
  bool expand_ast_selection();
  bool shrink_ast_selection();

  // --- Simultaneous multi-cursor editing & undo/redo ---

  /** @brief Inserts `utf8` simultaneously at all active selections/cursors (coalescing single-char typing). */
  void insert_text(std::string_view utf8);

  /** @brief Deletes the selected span or one preceding codepoint/newline at every active cursor. */
  void backspace();

  /** @brief Deletes the selected span or one following codepoint/newline at every active cursor. */
  void delete_forward();

  /** @brief Inserts a newline preserving leading indentation (and indenting inside `{...}`) at every cursor. */
  void newline_with_autoindent();

  /** @brief Replaces an explicit byte range `[byte_offset, byte_offset + byte_len)` with `replacement`. */
  void replace_range(size_t byte_offset, size_t byte_len, std::string_view replacement);

  [[nodiscard]] bool can_undo() const noexcept { return m_history.can_undo(); }
  [[nodiscard]] bool can_redo() const noexcept { return m_history.can_redo(); }
  bool undo();
  bool redo();
  void seal_undo_coalescing() noexcept { m_history.seal_coalescing(); }
  void begin_undo_group() { m_history.begin_group(); }
  void end_undo_group() noexcept { m_history.end_group(); }
  [[nodiscard]] const EditHistory& history() const noexcept { return m_history; }

  // --- Persistent byte anchors ---

  [[nodiscard]] AnchorStore& anchors() noexcept { return m_anchors; }
  [[nodiscard]] const AnchorStore& anchors() const noexcept { return m_anchors; }
  [[nodiscard]] AnchorId create_anchor(size_t byte_offset,
                                       Gravity gravity = Gravity::Left,
                                       AnchorCategory category = AnchorCategory::Generic,
                                       uint64_t tag = 0);
  [[nodiscard]] AnchorId set_virtual_text(size_t zero_based_line,
                                          std::string virt_text,
                                          std::string virt_text_hl = {},
                                          uint64_t tag = 0);
  [[nodiscard]] AnchorId set_virtual_lines(size_t zero_based_line,
                                           std::vector<VirtualLine> virt_lines,
                                           uint64_t tag = 0);
  void clear_virtual_text(uint64_t tag = 0);
  [[nodiscard]] std::optional<size_t> anchor_offset(AnchorId id) const noexcept {
    return m_anchors.resolve(id);
  }
  bool remove_anchor(AnchorId id) { return m_anchors.remove_anchor(id); }

  // --- Visual row projection (accounts for multi-line `virt_lines` without mutating PieceTable) ---

  [[nodiscard]] size_t total_visual_rows() const noexcept {
    return m_table.line_count() + m_anchors.total_virtual_lines();
  }
  [[nodiscard]] size_t buffer_line_to_visual_row(size_t zero_based_line) const;
  [[nodiscard]] size_t visual_row_to_buffer_line(size_t visual_row,
                                                 bool* is_virtual_out = nullptr,
                                                 size_t* virt_line_index_out = nullptr) const;
  [[nodiscard]] std::vector<VirtualLine> virtual_lines_on_line(size_t zero_based_line) const;

  // --- Change-delta listeners ---

  ChangeListenerId add_change_listener(ChangeCallback callback);
  bool remove_change_listener(ChangeListenerId id);

 private:
  struct PendingReplacement {
    size_t start_byte = 0;
    size_t end_byte = 0;
    std::string replacement;
    size_t caret_offset_within_replacement = 0;
  };

  void apply_replacements(std::vector<PendingReplacement> replacements,
                          TransactionKind kind,
                          bool update_selections_to_carets);
  void notify_listeners(std::span<const BufferEditDelta> deltas);

  PieceTable m_table;
  SelectionSet m_selections;
  EditHistory m_history;
  AnchorStore m_anchors;
  uint64_t m_revision = 0;
  size_t m_tabWidth = 4;
  bool m_indentWithSpaces = true;
  ChangeListenerId m_nextListenerId = 1;
  std::vector<std::pair<ChangeListenerId, ChangeCallback>> m_listeners;
};

}  // namespace gridlock::core::editor
