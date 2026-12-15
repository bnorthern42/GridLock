/**
 * @file BufferEngine.hpp
 * @brief Unified Qt-free C++23 text buffer facade coordinating `PieceTable`, `SelectionSet`,
 *        `EditHistory`, `AnchorStore`, monotonic revisions, and incremental change-delta callbacks.
 */

#pragma once

#include "AnchorStore.hpp"
#include "EditHistory.hpp"
#include "EditorTypes.hpp"
#include "FoldTree.hpp"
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

/// @class BufferEngine
/// @brief Headless multi-cursor document engine backing source editing, breakpoints, and syntax parsing.
///
/// @par Coordinate & Layout Invariants
/// Document offsets are UTF-8 byte indices into the underlying @ref PieceTable, while
/// `byte_to_line_codepoint_col()` converts byte offsets to 0-based `(line, codepoint)` pairs.
/// Multi-cursor edits in `SelectionSet` execute atomically through `EditHistory` transactions and
/// update persistent `AnchorStore` byte markers without mutating the `PieceTable` for virtual lines.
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

  /// @name Read-only document & coordinate queries
  /// @{

  /// @brief Returns the underlying `PieceTable`.
  [[nodiscard]] const PieceTable& piece_table() const noexcept { return m_table; }
  /// @brief Returns an immutable thread-safe snapshot of the `PieceTable`.
  [[nodiscard]] PieceTable::Snapshot snapshot() const { return m_table.snapshot(); }
  /// @brief Materializes the full UTF-8 document text.
  [[nodiscard]] std::string text() const { return m_table.text(); }
  /// @brief Returns the UTF-8 byte slice `[byte_offset, byte_offset + byte_len)`.
  [[nodiscard]] std::string slice(size_t byte_offset, size_t byte_len) const {
    return m_table.slice(byte_offset, byte_len);
  }
  /// @brief Returns total UTF-8 byte length.
  [[nodiscard]] size_t byte_length() const noexcept { return m_table.byte_length(); }
  /// @brief Returns true if the document is empty.
  [[nodiscard]] bool empty() const noexcept { return m_table.empty(); }
  /// @brief Returns the number of 0-based lines (`>= 1`).
  [[nodiscard]] size_t line_count() const noexcept { return m_table.line_count(); }
  /// @brief Returns the byte range for 0-based `line`.
  [[nodiscard]] LineRange line_range(size_t line) const { return m_table.line_range(line); }
  /// @brief Returns the UTF-8 text of 0-based `line` without trailing newline.
  [[nodiscard]] std::string line_text(size_t line) const { return m_table.line_text(line); }
  /// @brief Converts a UTF-8 `byte_offset` to `(line, byte_column)`.
  [[nodiscard]] TextPoint offset_to_point(size_t byte_offset) const {
    return m_table.offset_to_point(byte_offset);
  }
  /// @brief Converts a UTF-8 byte offset to `(0-based line, 0-based UTF-8 codepoint column)`.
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
  /// @brief Converts a `(line, byte_column)` point to a UTF-8 byte offset.
  [[nodiscard]] size_t point_to_offset(TextPoint point) const { return m_table.point_to_offset(point); }
  /// @brief Returns the monotonic edit revision counter.
  [[nodiscard]] uint64_t revision() const noexcept { return m_revision; }

  /// @}

  /// @name Indentation settings
  /// @{

  /// @brief Sets tab stop width in columns (clamped to `4` if `0`).
  void set_tab_width(size_t tab_width) noexcept { m_tabWidth = (tab_width == 0) ? 4 : tab_width; }
  /// @brief Returns the configured tab stop width.
  [[nodiscard]] size_t tab_width() const noexcept { return m_tabWidth; }
  /// @brief Enables or disables space-based indentation.
  void set_indent_with_spaces(bool use_spaces) noexcept { m_indentWithSpaces = use_spaces; }
  /// @brief Returns true when indentation inserts spaces instead of tabs.
  [[nodiscard]] bool indent_with_spaces() const noexcept { return m_indentWithSpaces; }

  /// @}

  /// @name Multi-cursor selection & navigation (automatically seals typing coalescing)
  /// @{

  /// @brief Returns the active `SelectionSet`.
  [[nodiscard]] const SelectionSet& selections() const noexcept { return m_selections; }
  /// @brief Moves the primary cursor to `byte_offset` and clears secondary cursors.
  void set_cursor(size_t byte_offset);
  /// @brief Moves the primary cursor to `point` and clears secondary cursors.
  void set_cursor_point(TextPoint point);
  /// @brief Replaces all selections with a single `range`.
  void set_selection(SelectionRange range);
  /// @brief Replaces all selections with `ranges` and marks `primary_idx` active.
  void set_selections(std::vector<SelectionRange> ranges, size_t primary_idx = 0);
  /// @brief Synchronizes split-pane selections without sealing undo coalescing or clearing AST history.
  void sync_pane_selections(const SelectionSet& selections);
  /// @brief Adds a new caret at `byte_offset`.
  void add_cursor(size_t byte_offset);
  /// @brief Collapses all selections down to the primary cursor.
  void clear_secondary_cursors();

  /// @brief Moves all cursors left by one codepoint, optionally extending selection.
  void move_left(bool extend = false);
  /// @brief Moves all cursors right by one codepoint, optionally extending selection.
  void move_right(bool extend = false);
  /// @brief Moves all cursors up by one line, optionally extending selection.
  void move_up(bool extend = false);
  /// @brief Moves all cursors down by one line, optionally extending selection.
  void move_down(bool extend = false);
  /// @brief Moves all cursors left by one word boundary, optionally extending selection.
  void move_word_left(bool extend = false);
  /// @brief Moves all cursors right by one word boundary, optionally extending selection.
  void move_word_right(bool extend = false);
  /// @brief Moves all cursors to line start, optionally extending selection.
  void move_line_start(bool extend = false);
  /// @brief Moves all cursors to line end, optionally extending selection.
  void move_line_end(bool extend = false);
  /// @brief Selects the entire document.
  void select_all();
  /// @brief Creates a rectangular multi-cursor selection across lines and columns.
  void set_box_selection(size_t start_line, size_t start_col, size_t end_line, size_t end_col);
  /// @brief Adds the next matching occurrence of the primary selection as a new cursor.
  bool add_next_occurrence();
  /// @brief Expands selection to the enclosing AST node.
  bool expand_ast_selection();
  /// @brief Shrinks selection to the previous AST node in the expansion stack.
  bool shrink_ast_selection();

  /// @}

  /// @name Simultaneous multi-cursor editing & undo/redo
  /// @{

  /// @brief Inserts `utf8` simultaneously at all active selections/cursors (coalescing single-char typing).
  void insert_text(std::string_view utf8);
  /// @brief Deletes the selected span or one preceding codepoint/newline at every active cursor.
  void backspace();
  /// @brief Deletes the selected span or one following codepoint/newline at every active cursor.
  void delete_forward();
  /// @brief Inserts a newline preserving leading indentation (and indenting inside `{...}`) at every cursor.
  void newline_with_autoindent();
  /// @brief Replaces an explicit byte range `[byte_offset, byte_offset + byte_len)` with `replacement`.
  void replace_range(size_t byte_offset, size_t byte_len, std::string_view replacement);

  /// @brief Returns true if an undo transaction is available.
  [[nodiscard]] bool can_undo() const noexcept { return m_history.can_undo(); }
  /// @brief Returns true if a redo transaction is available.
  [[nodiscard]] bool can_redo() const noexcept { return m_history.can_redo(); }
  /// @brief Reverts the most recent edit transaction.
  bool undo();
  /// @brief Re-applies the most recently undone edit transaction.
  bool redo();
  /// @brief Seals the active typing coalescing window.
  void seal_undo_coalescing() noexcept { m_history.seal_coalescing(); }
  /// @brief Begins an explicit compound undo group.
  void begin_undo_group() { m_history.begin_group(); }
  /// @brief Ends the active compound undo group.
  void end_undo_group() noexcept { m_history.end_group(); }
  /// @brief Returns the underlying `EditHistory`.
  [[nodiscard]] const EditHistory& history() const noexcept { return m_history; }

  /**
   * @class ScopedUndoGroup
   * @brief RAII guard that breaks any prior typing coalesce run, opens a compound `EditHistory`
   *        group, and seals coalescing on exit so multi-edit operations undo in one step.
   */
  class ScopedUndoGroup {
   public:
    explicit ScopedUndoGroup(BufferEngine& engine, bool breakPriorCoalesce = true)
        : m_engine(&engine) {
      if (breakPriorCoalesce) m_engine->seal_undo_coalescing();
      m_engine->begin_undo_group();
    }
    ~ScopedUndoGroup() {
      if (m_engine) {
        m_engine->end_undo_group();
        m_engine->seal_undo_coalescing();
      }
    }
    ScopedUndoGroup(const ScopedUndoGroup&) = delete;
    ScopedUndoGroup& operator=(const ScopedUndoGroup&) = delete;

   private:
    BufferEngine* m_engine = nullptr;
  };

  /// @}

  /// @name Persistent byte anchors
  /// @{

  /// @brief Returns the mutable `AnchorStore`.
  [[nodiscard]] AnchorStore& anchors() noexcept { return m_anchors; }
  /// @brief Returns the read-only `AnchorStore`.
  [[nodiscard]] const AnchorStore& anchors() const noexcept { return m_anchors; }
  /// @brief Creates a persistent byte anchor at `byte_offset`.
  [[nodiscard]] AnchorId create_anchor(size_t byte_offset,
                                       Gravity gravity = Gravity::Left,
                                       AnchorCategory category = AnchorCategory::Generic,
                                       uint64_t tag = 0);
  /// @brief Attaches inline virtual text to `zero_based_line`.
  [[nodiscard]] AnchorId set_virtual_text(size_t zero_based_line,
                                          std::string virt_text,
                                          std::string virt_text_hl = {},
                                          uint64_t tag = 0);
  /// @brief Attaches virtual lines below `zero_based_line`.
  [[nodiscard]] AnchorId set_virtual_lines(size_t zero_based_line,
                                           std::vector<VirtualLine> virt_lines,
                                           uint64_t tag = 0);
  /// @brief Clears virtual text/lines matching `tag` (or all if `0`).
  void clear_virtual_text(uint64_t tag = 0);
  /// @brief Resolves `id` to its current byte offset, or `std::nullopt` if invalid.
  [[nodiscard]] std::optional<size_t> anchor_offset(AnchorId id) const noexcept {
    return m_anchors.resolve(id);
  }
  /// @brief Removes anchor `id`.
  bool remove_anchor(AnchorId id) { return m_anchors.remove_anchor(id); }

  /// @}

  /// @name Visual row projection & hierarchical code folding (`FoldTree` + `virt_lines`)
  /// @{

  /// @brief Returns the mutable per-buffer `FoldTree`.
  [[nodiscard]] FoldTree& fold_tree() noexcept { return m_foldTree; }
  /// @brief Returns the read-only per-buffer `FoldTree`.
  [[nodiscard]] const FoldTree& fold_tree() const noexcept { return m_foldTree; }
  /// @brief Returns true if 0-based `zero_based_line` is currently hidden inside a collapsed fold.
  [[nodiscard]] bool is_line_hidden(size_t zero_based_line) const noexcept {
    return m_foldTree.is_line_hidden(zero_based_line);
  }
  /// @brief Unfolds any collapsed ancestor spans hiding `zero_based_line` (for debugger stops & jumps).
  bool unfold_line(size_t zero_based_line) { return m_foldTree.unfold_containing_line(zero_based_line); }

  /// @brief Returns total visual rows including visible virtual lines and excluding collapsed fold lines.
  [[nodiscard]] size_t total_visual_rows() const noexcept;
  /// @brief Maps a 0-based buffer line to its 0-based visual row.
  [[nodiscard]] size_t buffer_line_to_visual_row(size_t zero_based_line) const;
  /// @brief Maps a 0-based visual row back to a 0-based buffer line and optional virtual-line index.
  [[nodiscard]] size_t visual_row_to_buffer_line(size_t visual_row,
                                                 bool* is_virtual_out = nullptr,
                                                 size_t* virt_line_index_out = nullptr) const;
  /// @brief Returns virtual lines attached to `zero_based_line`.
  [[nodiscard]] std::vector<VirtualLine> virtual_lines_on_line(size_t zero_based_line) const;

  /// @}

  /// @name Change-delta listeners
  /// @{

  /// @brief Registers a callback invoked on buffer edits and returns its listener ID.
  ChangeListenerId add_change_listener(ChangeCallback callback);
  /// @brief Unregisters a previously added change listener.
  bool remove_change_listener(ChangeListenerId id);

  /// @}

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
  FoldTree m_foldTree;
  uint64_t m_revision = 0;
  size_t m_tabWidth = 4;
  bool m_indentWithSpaces = true;
  bool m_listeners_skip_fold_delta = false;
  ChangeListenerId m_nextListenerId = 1;
  std::vector<std::pair<ChangeListenerId, ChangeCallback>> m_listeners;
};

}  // namespace gridlock::core::editor
