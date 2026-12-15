/**
 * @file BufferEngine.cpp
 * @brief Unified Qt-free C++23 text buffer facade coordinating `PieceTable`, `SelectionSet`,
 *        `EditHistory`, `AnchorStore`, monotonic revisions, and incremental change-delta callbacks.
 */

#include "BufferEngine.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gridlock::core::editor {

namespace {

[[nodiscard]] BufferEditDelta apply_table_replacement(PieceTable& table,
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

[[nodiscard]] size_t shift_offset_for_edit(size_t pos,
                                           size_t edit_start,
                                           size_t deleted_len,
                                           size_t inserted_len) noexcept {
  const size_t edit_end = edit_start + deleted_len;
  if (pos < edit_start) return pos;
  if (pos >= edit_end) return (pos - deleted_len) + inserted_len;
  return edit_start + inserted_len;
}

[[nodiscard]] bool is_open_bracket(char c) noexcept { return c == '{' || c == '(' || c == '['; }

[[nodiscard]] bool is_matching_bracket_pair(char open_c, char close_c) noexcept {
  return (open_c == '{' && close_c == '}') || (open_c == '(' && close_c == ')') ||
         (open_c == '[' && close_c == ']');
}

}  // namespace

BufferEngine::BufferEngine() = default;

BufferEngine::BufferEngine(std::string_view initial_utf8) : m_table(initial_utf8) {}

void BufferEngine::load_text(std::string_view utf8) {
  const size_t old_len = m_table.byte_length();
  const TextPoint old_end_pt = m_table.offset_to_point(old_len);

  m_table.reset(utf8);
  m_selections.set_single(SelectionRange::caret(0));
  m_history.clear();
  m_anchors.clamp_all(m_table.byte_length());
  m_foldTree.clear();
  ++m_revision;
  m_listeners_skip_fold_delta = true;

  const BufferEditDelta full_delta{
      0,       old_len,    m_table.byte_length(),
      {0, 0},  old_end_pt, m_table.offset_to_point(m_table.byte_length()),
  };
  notify_listeners(std::span<const BufferEditDelta>(&full_delta, 1));
}

void BufferEngine::reset_mapped(PieceTable::MappedBuffer mapped) {
  const size_t old_len = m_table.byte_length();
  const TextPoint old_end_pt = m_table.offset_to_point(old_len);

  m_table.reset_mapped(std::move(mapped));
  m_selections.set_single(SelectionRange::caret(0));
  m_history.clear();
  m_anchors.clamp_all(m_table.byte_length());
  m_foldTree.clear();
  ++m_revision;
  m_listeners_skip_fold_delta = true;

  const BufferEditDelta full_delta{
      0,       old_len,    m_table.byte_length(),
      {0, 0},  old_end_pt, m_table.offset_to_point(m_table.byte_length()),
  };
  notify_listeners(std::span<const BufferEditDelta>(&full_delta, 1));
}

void BufferEngine::set_cursor(size_t byte_offset) {
  m_history.seal_coalescing();
  const size_t clamped =
      m_table.clamp_to_char_boundary_left((std::min)(byte_offset, m_table.byte_length()));
  m_selections.set_single(SelectionRange::caret(clamped));
}

void BufferEngine::set_cursor_point(TextPoint point) { set_cursor(m_table.point_to_offset(point)); }

void BufferEngine::set_selection(SelectionRange range) {
  m_history.seal_coalescing();
  m_selections.set_single(range);
  m_selections.clamp_to_buffer(m_table);
}

void BufferEngine::set_selections(std::vector<SelectionRange> ranges, size_t primary_idx) {
  m_history.seal_coalescing();
  m_selections.set_ranges(std::move(ranges), primary_idx);
  m_selections.clamp_to_buffer(m_table);
}

void BufferEngine::sync_pane_selections(const SelectionSet& selections) {
  m_selections = selections;
  m_selections.clamp_to_buffer(m_table);
}

void BufferEngine::add_cursor(size_t byte_offset) {
  m_history.seal_coalescing();
  const size_t clamped =
      m_table.clamp_to_char_boundary_left((std::min)(byte_offset, m_table.byte_length()));
  m_selections.add_cursor(clamped);
}

void BufferEngine::clear_secondary_cursors() {
  m_history.seal_coalescing();
  m_selections.clear_secondary();
}

void BufferEngine::move_left(bool extend) {
  m_history.seal_coalescing();
  m_selections.move_left(m_table, extend);
}

void BufferEngine::move_right(bool extend) {
  m_history.seal_coalescing();
  m_selections.move_right(m_table, extend);
}

void BufferEngine::move_up(bool extend) {
  m_history.seal_coalescing();
  if (!m_foldTree.has_collapsed()) {
    m_selections.move_up(m_table, extend, m_tabWidth);
    return;
  }
  std::vector<SelectionRange> next;
  next.reserve(m_selections.size());
  for (SelectionRange r : m_selections.ranges()) {
    const TextPoint pt = m_table.offset_to_point(r.active_byte);
    const size_t visCol =
        r.preferred_visual_col.value_or(m_table.visual_column(pt.line, pt.column, m_tabWidth));
    const size_t dstLine = m_foldTree.step_visible_line(pt.line, -1, 1, m_table.line_count());
    const size_t dstByte = m_table.point_to_offset(
        TextPoint{dstLine, m_table.byte_col_for_visual_column(dstLine, visCol, m_tabWidth)});
    r.preferred_visual_col = visCol;
    r.active_byte = dstByte;
    if (!extend) r.anchor_byte = dstByte;
    next.push_back(r);
  }
  m_selections.set_ranges(std::move(next), m_selections.primary_index());
}

void BufferEngine::move_down(bool extend) {
  m_history.seal_coalescing();
  if (!m_foldTree.has_collapsed()) {
    m_selections.move_down(m_table, extend, m_tabWidth);
    return;
  }
  std::vector<SelectionRange> next;
  next.reserve(m_selections.size());
  for (SelectionRange r : m_selections.ranges()) {
    const TextPoint pt = m_table.offset_to_point(r.active_byte);
    const size_t visCol =
        r.preferred_visual_col.value_or(m_table.visual_column(pt.line, pt.column, m_tabWidth));
    const size_t dstLine = m_foldTree.step_visible_line(pt.line, +1, 1, m_table.line_count());
    const size_t dstByte = m_table.point_to_offset(
        TextPoint{dstLine, m_table.byte_col_for_visual_column(dstLine, visCol, m_tabWidth)});
    r.preferred_visual_col = visCol;
    r.active_byte = dstByte;
    if (!extend) r.anchor_byte = dstByte;
    next.push_back(r);
  }
  m_selections.set_ranges(std::move(next), m_selections.primary_index());
}

void BufferEngine::move_word_left(bool extend) {
  m_history.seal_coalescing();
  m_selections.move_word_left(m_table, extend);
}

void BufferEngine::move_word_right(bool extend) {
  m_history.seal_coalescing();
  m_selections.move_word_right(m_table, extend);
}

void BufferEngine::move_line_start(bool extend) {
  m_history.seal_coalescing();
  m_selections.move_line_start(m_table, extend);
}

void BufferEngine::move_line_end(bool extend) {
  m_history.seal_coalescing();
  m_selections.move_line_end(m_table, extend);
}

void BufferEngine::select_all() {
  m_history.seal_coalescing();
  m_selections.select_all(m_table);
}

void BufferEngine::set_box_selection(size_t start_line,
                                     size_t start_col,
                                     size_t end_line,
                                     size_t end_col) {
  m_history.seal_coalescing();
  m_selections.setBoxSelection(m_table, start_line, start_col, end_line, end_col);
}

bool BufferEngine::add_next_occurrence() {
  m_history.seal_coalescing();
  return m_selections.add_next_occurrence(m_table);
}

bool BufferEngine::expand_ast_selection() {
  m_history.seal_coalescing();
  return m_selections.expand_ast_selection(m_table);
}

bool BufferEngine::shrink_ast_selection() {
  m_history.seal_coalescing();
  return m_selections.shrink_ast_selection();
}

void BufferEngine::insert_text(std::string_view utf8) {
  if (utf8.empty()) return;
  const bool is_coalescable_char =
      utf8::is_single_codepoint(utf8) && utf8 != "\n" && utf8 != "\r";
  const TransactionKind kind =
      is_coalescable_char ? TransactionKind::InsertChar : TransactionKind::Other;

  std::vector<PendingReplacement> reps;
  reps.reserve(m_selections.size());
  for (const auto& r : m_selections.ranges()) {
    reps.push_back(PendingReplacement{r.start_byte(), r.end_byte(), std::string(utf8), utf8.size()});
  }
  apply_replacements(std::move(reps), kind, true);
}

void BufferEngine::backspace() {
  std::vector<PendingReplacement> reps;
  reps.reserve(m_selections.size());
  for (const auto& r : m_selections.ranges()) {
    if (!r.is_caret()) {
      reps.push_back(PendingReplacement{r.start_byte(), r.end_byte(), {}, 0});
    } else {
      const size_t prev = m_table.prev_codepoint_offset(r.active_byte);
      reps.push_back(PendingReplacement{prev, r.active_byte, {}, 0});
    }
  }
  apply_replacements(std::move(reps), TransactionKind::DeleteChar, true);
}

void BufferEngine::delete_forward() {
  std::vector<PendingReplacement> reps;
  reps.reserve(m_selections.size());
  for (const auto& r : m_selections.ranges()) {
    if (!r.is_caret()) {
      reps.push_back(PendingReplacement{r.start_byte(), r.end_byte(), {}, 0});
    } else {
      const size_t next = m_table.next_codepoint_offset(r.active_byte);
      reps.push_back(PendingReplacement{r.active_byte, next, {}, 0});
    }
  }
  apply_replacements(std::move(reps), TransactionKind::DeleteChar, true);
}

void BufferEngine::newline_with_autoindent() {
  const std::string indent_unit = m_indentWithSpaces ? std::string(m_tabWidth, ' ') : "\t";
  std::vector<PendingReplacement> reps;
  reps.reserve(m_selections.size());

  for (const auto& r : m_selections.ranges()) {
    const TextPoint start_pt = m_table.offset_to_point(r.start_byte());
    const LineRange lr = m_table.line_range(start_pt.line);
    const std::string line_prefix = m_table.slice(lr.start_byte, r.start_byte() - lr.start_byte);

    size_t ws_end = 0;
    while (ws_end < line_prefix.size() &&
           (line_prefix[ws_end] == ' ' || line_prefix[ws_end] == '\t')) {
      ++ws_end;
    }
    const std::string base_indent = line_prefix.substr(0, ws_end);

    char prev_non_ws = '\0';
    for (size_t i = line_prefix.size(); i > 0; --i) {
      const char c = line_prefix[i - 1];
      if (c != ' ' && c != '\t') {
        prev_non_ws = c;
        break;
      }
    }
    const char next_char =
        (r.end_byte() < m_table.byte_length()) ? m_table.byte_at(r.end_byte()) : '\0';

    std::string replacement = "\n" + base_indent;
    size_t caret_rel = replacement.size();
    if (is_open_bracket(prev_non_ws)) {
      replacement += indent_unit;
      caret_rel = replacement.size();
      if (is_matching_bracket_pair(prev_non_ws, next_char)) {
        replacement += "\n" + base_indent;
      }
    }
    reps.push_back(PendingReplacement{r.start_byte(), r.end_byte(), std::move(replacement), caret_rel});
  }

  apply_replacements(std::move(reps), TransactionKind::Other, true);
}

void BufferEngine::replace_range(size_t byte_offset,
                                 size_t byte_len,
                                 std::string_view replacement) {
  const size_t total = m_table.byte_length();
  const size_t clamped_offset = (std::min)(byte_offset, total);
  const size_t start = m_table.clamp_to_char_boundary_left(clamped_offset);
  const size_t raw_end =
      (byte_len > total - clamped_offset) ? total : (clamped_offset + byte_len);
  const size_t end = m_table.clamp_to_char_boundary_right(raw_end);

  std::vector<PendingReplacement> reps;
  reps.push_back(PendingReplacement{start, end, std::string(replacement), replacement.size()});
  apply_replacements(std::move(reps), TransactionKind::Other, false);
}

bool BufferEngine::undo() {
  std::vector<BufferEditDelta> deltas;
  if (!m_history.undo(m_table, m_selections, m_anchors, &deltas)) {
    return false;
  }
  ++m_revision;
  notify_listeners(deltas);
  return true;
}

bool BufferEngine::redo() {
  std::vector<BufferEditDelta> deltas;
  if (!m_history.redo(m_table, m_selections, m_anchors, &deltas)) {
    return false;
  }
  ++m_revision;
  notify_listeners(deltas);
  return true;
}

AnchorId BufferEngine::create_anchor(size_t byte_offset,
                                     Gravity gravity,
                                     AnchorCategory category,
                                     uint64_t tag) {
  const size_t clamped =
      m_table.clamp_to_char_boundary_left((std::min)(byte_offset, m_table.byte_length()));
  return m_anchors.insert_anchor(clamped, gravity, category, tag);
}

AnchorId BufferEngine::set_virtual_text(size_t zero_based_line,
                                        std::string virt_text,
                                        std::string virt_text_hl,
                                        uint64_t tag) {
  if (m_table.line_count() == 0) return kInvalidAnchorId;
  const size_t clamped_line = (std::min)(zero_based_line, m_table.line_count() - 1);
  const size_t start_byte = m_table.line_range(clamped_line).start_byte;
  return m_anchors.insert_virtual_text(start_byte, std::move(virt_text), std::move(virt_text_hl),
                                       Gravity::Right, tag);
}

AnchorId BufferEngine::set_virtual_lines(size_t zero_based_line,
                                         std::vector<VirtualLine> virt_lines,
                                         uint64_t tag) {
  if (m_table.line_count() == 0) return kInvalidAnchorId;
  const size_t clamped_line = (std::min)(zero_based_line, m_table.line_count() - 1);
  const size_t start_byte = m_table.line_range(clamped_line).start_byte;
  return m_anchors.insert_virtual_lines(start_byte, std::move(virt_lines), Gravity::Right, tag);
}

void BufferEngine::clear_virtual_text(uint64_t tag) {
  m_anchors.clear_by_tag(AnchorCategory::Extmark, tag);
}

size_t BufferEngine::total_visual_rows() const noexcept {
  const size_t total_lines = m_table.line_count();
  if (total_lines == 0) return 0;
  const size_t hidden = m_foldTree.total_hidden_lines();
  const size_t visible_real = (total_lines > hidden) ? (total_lines - hidden) : 1;
  if (!m_anchors.has_virtual_lines()) {
    return visible_real;
  }
  if (!m_foldTree.has_collapsed()) {
    return visible_real + m_anchors.total_virtual_lines();
  }
  size_t visible_virt = 0;
  for (const auto& rec : m_anchors.with_virtual_lines()) {
    const size_t aln = m_table.offset_to_point(rec.byte_offset).line;
    if (!m_foldTree.is_line_hidden(aln)) {
      visible_virt += rec.virt_lines.size();
    }
  }
  return visible_real + visible_virt;
}

size_t BufferEngine::buffer_line_to_visual_row(size_t zero_based_line) const {
  const size_t vis_ln = m_foldTree.visible_header_for_line(zero_based_line);
  const size_t base_row = vis_ln - m_foldTree.hidden_lines_before(vis_ln);
  if (!m_anchors.has_virtual_lines()) {
    return base_row;
  }
  size_t extra = 0;
  for (const auto& rec : m_anchors.with_virtual_lines()) {
    const size_t anchor_line = m_table.offset_to_point(rec.byte_offset).line;
    if (anchor_line < vis_ln) {
      if (!m_foldTree.is_line_hidden(anchor_line)) {
        extra += rec.virt_lines.size();
      }
    } else {
      break;
    }
  }
  return base_row + extra;
}

size_t BufferEngine::visual_row_to_buffer_line(size_t visual_row,
                                               bool* is_virtual_out,
                                               size_t* virt_line_index_out) const {
  if (is_virtual_out != nullptr) *is_virtual_out = false;
  if (virt_line_index_out != nullptr) *virt_line_index_out = 0;

  const size_t total_lines = m_table.line_count();
  if (total_lines == 0) {
    return 0;
  }
  if (!m_anchors.has_virtual_lines()) {
    return m_foldTree.nth_visible_buffer_line(visual_row, total_lines);
  }

  // Group virtual line counts by resolved visible buffer line (sorted ascending).
  std::vector<std::pair<size_t, size_t>> line_vcounts;
  for (const auto& rec : m_anchors.with_virtual_lines()) {
    const size_t ln = m_table.offset_to_point(rec.byte_offset).line;
    if (m_foldTree.is_line_hidden(ln)) continue;
    if (!line_vcounts.empty() && line_vcounts.back().first == ln) {
      line_vcounts.back().second += rec.virt_lines.size();
    } else {
      line_vcounts.emplace_back(ln, rec.virt_lines.size());
    }
  }

  size_t cumulative_virt = 0;
  for (const auto& [ln, vcount] : line_vcounts) {
    const size_t real_row = (ln - m_foldTree.hidden_lines_before(ln)) + cumulative_virt;
    if (visual_row <= real_row) {
      return m_foldTree.nth_visible_buffer_line(visual_row - cumulative_virt, total_lines);
    }
    if (visual_row <= real_row + vcount) {
      if (is_virtual_out != nullptr) *is_virtual_out = true;
      if (virt_line_index_out != nullptr) *virt_line_index_out = visual_row - real_row - 1;
      return (std::min)(ln, total_lines - 1);
    }
    cumulative_virt += vcount;
  }

  return m_foldTree.nth_visible_buffer_line(visual_row - cumulative_virt, total_lines);
}

std::vector<VirtualLine> BufferEngine::virtual_lines_on_line(size_t zero_based_line) const {
  std::vector<VirtualLine> out;
  if (!m_anchors.has_virtual_lines()) {
    return out;
  }
  for (const auto& rec : m_anchors.with_virtual_lines()) {
    const size_t ln = m_table.offset_to_point(rec.byte_offset).line;
    if (ln == zero_based_line) {
      out.insert(out.end(), rec.virt_lines.begin(), rec.virt_lines.end());
    } else if (ln > zero_based_line) {
      break;
    }
  }
  return out;
}

BufferEngine::ChangeListenerId BufferEngine::add_change_listener(ChangeCallback callback) {
  const ChangeListenerId id = m_nextListenerId++;
  m_listeners.emplace_back(id, std::move(callback));
  return id;
}

bool BufferEngine::remove_change_listener(ChangeListenerId id) {
  const auto it = std::find_if(m_listeners.begin(), m_listeners.end(),
                               [id](const auto& entry) { return entry.first == id; });
  if (it == m_listeners.end()) return false;
  m_listeners.erase(it);
  return true;
}

void BufferEngine::apply_replacements(std::vector<PendingReplacement> replacements,
                                      TransactionKind kind,
                                      bool update_selections_to_carets) {
  if (replacements.empty()) return;

  std::sort(replacements.begin(), replacements.end(),
            [](const PendingReplacement& a, const PendingReplacement& b) {
              if (a.start_byte != b.start_byte) return a.start_byte < b.start_byte;
              return a.end_byte < b.end_byte;
            });

  std::vector<PendingReplacement> normalized;
  normalized.reserve(replacements.size());
  for (auto& rep : replacements) {
    if (!normalized.empty() && rep.start_byte < normalized.back().end_byte) {
      normalized.back().end_byte = (std::max)(normalized.back().end_byte, rep.end_byte);
      continue;
    }
    normalized.push_back(std::move(rep));
  }

  EditTransaction tx;
  tx.kind = kind;
  tx.selections_before = m_selections;
  const size_t orig_primary = m_selections.primary_index();

  const size_t count = normalized.size();
  std::vector<size_t> post_offsets(count, 0);
  std::vector<SelectionRange> new_carets;
  new_carets.reserve(count);
  std::ptrdiff_t cumulative_delta = 0;
  for (size_t i = 0; i < count; ++i) {
    const auto& rep = normalized[i];
    const size_t del_len = rep.end_byte - rep.start_byte;
    const auto post_off =
        static_cast<size_t>(static_cast<std::ptrdiff_t>(rep.start_byte) + cumulative_delta);
    post_offsets[i] = post_off;
    new_carets.push_back(SelectionRange::caret(post_off + rep.caret_offset_within_replacement));
    cumulative_delta +=
        static_cast<std::ptrdiff_t>(rep.replacement.size()) - static_cast<std::ptrdiff_t>(del_len);
  }

  const bool has_listeners = !m_listeners.empty();
  std::vector<BufferEditDelta> deltas;
  if (has_listeners) deltas.reserve(count);
  tx.edits.resize(count);
  size_t active_edits = 0;

  if (count >= 32) {
    // Heavy multi-cursor batch: record edits & shift anchors in reverse byte-offset order,
    // then rebuild PieceTable in a single O(P + K) balanced pass.
    std::vector<PieceTable::BatchEdit> batch;
    batch.reserve(count);
    for (size_t rev = count; rev > 0; --rev) {
      const size_t i = rev - 1;
      const auto& rep = normalized[i];
      const size_t del_len = rep.end_byte - rep.start_byte;
      if (del_len == 0 && rep.replacement.empty()) continue;

      SingleEdit& se = tx.edits[i];
      se.pre_offset = rep.start_byte;
      se.post_offset = post_offsets[i];
      se.deleted_text = (del_len > 0) ? m_table.slice(rep.start_byte, del_len) : std::string{};
      se.inserted_text = rep.replacement;
      ++active_edits;
    }
    if (active_edits == 0) return;

    const size_t old_total = m_table.byte_length();
    const TextPoint old_end_pt = has_listeners ? m_table.offset_to_point(old_total) : TextPoint{};
    for (size_t i = 0; i < count; ++i) {
      const auto& rep = normalized[i];
      const size_t del_len = rep.end_byte - rep.start_byte;
      if (del_len == 0 && rep.replacement.empty()) continue;
      batch.push_back(PieceTable::BatchEdit{rep.start_byte, del_len, rep.replacement});
    }
    m_table.apply_batch(batch);
    if (has_listeners) {
      deltas.push_back(BufferEditDelta{
          0, old_total, m_table.byte_length(), {0, 0}, old_end_pt,
          m_table.offset_to_point(m_table.byte_length()),
      });
    }
  } else {
    // Apply multi-cursor replacements in reverse byte-offset order so earlier offsets never shift.
    for (size_t rev = count; rev > 0; --rev) {
      const size_t i = rev - 1;
      const auto& rep = normalized[i];
      const size_t del_len = rep.end_byte - rep.start_byte;
      if (del_len == 0 && rep.replacement.empty()) continue;

      SingleEdit& se = tx.edits[i];
      se.pre_offset = rep.start_byte;
      se.post_offset = post_offsets[i];
      se.deleted_text = (del_len > 0) ? m_table.slice(rep.start_byte, del_len) : std::string{};
      se.inserted_text = rep.replacement;

      if (has_listeners) {
        deltas.push_back(apply_table_replacement(m_table, rep.start_byte, del_len, rep.replacement));
      } else {
        if (del_len > 0) m_table.erase(rep.start_byte, del_len);
        if (!rep.replacement.empty()) m_table.insert(rep.start_byte, rep.replacement);
      }
      ++active_edits;
    }
    if (active_edits == 0) return;
    // Keep `deltas` in exact reverse-offset application order so incremental listeners
    // (`TextLayoutCache`, `TreeSitterService`) see strictly sequential coordinate transitions.
  }

  // Shift persistent anchors in forward `post_offset` order matching `EditHistory::redo()` and `undo()`.
  for (size_t i = 0; i < count; ++i) {
    SingleEdit& se = tx.edits[i];
    if (se.deleted_text.empty() && se.inserted_text.empty()) continue;
    m_anchors.apply_edit(se.post_offset, se.deleted_text.size(), se.inserted_text.size(),
                         &se.saved_anchors);
  }

  if (update_selections_to_carets) {
    const size_t next_primary =
        new_carets.empty() ? 0 : (std::min)(orig_primary, new_carets.size() - 1);
    m_selections.set_ranges(std::move(new_carets), next_primary);
  } else {
    std::vector<SelectionRange> shifted;
    shifted.reserve(m_selections.size());
    for (auto r : m_selections.ranges()) {
      for (const auto& se : tx.edits) {
        r.anchor_byte = shift_offset_for_edit(r.anchor_byte, se.post_offset, se.deleted_text.size(),
                                              se.inserted_text.size());
        r.active_byte = shift_offset_for_edit(r.active_byte, se.post_offset, se.deleted_text.size(),
                                              se.inserted_text.size());
      }
      shifted.push_back(r);
    }
    m_selections.set_ranges(std::move(shifted), m_selections.primary_index());
    m_selections.clamp_to_buffer(m_table);
  }

  tx.selections_after = m_selections;
  m_history.push(std::move(tx));
  ++m_revision;
  notify_listeners(deltas);
}

void BufferEngine::notify_listeners(std::span<const BufferEditDelta> deltas) {
  if (!m_listeners_skip_fold_delta && !m_foldTree.empty()) {
    for (const auto& d : deltas) {
      m_foldTree.apply_edit(d.start_point.line, d.old_end_point.line, d.new_end_point.line);
    }
  }
  m_listeners_skip_fold_delta = false;
  if (m_listeners.empty()) return;
  const BufferChangeEvent ev{m_revision, deltas};
  const auto snapshot_listeners = m_listeners;
  for (const auto& [id, cb] : snapshot_listeners) {
    (void)id;
    if (cb) {
      cb(ev);
    }
  }
}

}  // namespace gridlock::core::editor
