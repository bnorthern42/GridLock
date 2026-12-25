/**
 * @file EditorViewportSync.cpp
 * @brief Split-pane selection synchronization, incremental `BufferChangeEvent` invalidation,
 *        scrollbar range updates, and caret blink repainting for `EditorViewport`.
 */

#include "EditorViewport.hpp"

#include <QGuiApplication>
#include <QScrollBar>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <unordered_map>
#include <vector>

namespace gridlock::ui::editor {

namespace {

[[nodiscard]] bool is_offscreen_qpa() {
  return QGuiApplication::platformName().compare(QLatin1String("offscreen"),
                                                 Qt::CaseInsensitive) == 0;
}

}  // namespace

void EditorViewport::set_independent_selections(bool enabled) {
  if (m_independentSelections == enabled) return;
  m_independentSelections = enabled;
  if (enabled && m_buffer != nullptr) {
    m_localSelections = m_buffer->selections();
  }
  viewport()->update();
}

const core::editor::SelectionSet& EditorViewport::active_selections() const noexcept {
  if (m_independentSelections || m_buffer == nullptr) {
    return m_localSelections;
  }
  return m_buffer->selections();
}

void EditorViewport::push_local_selections_to_engine() {
  if (!m_independentSelections || m_buffer == nullptr) return;
  m_buffer->sync_pane_selections(m_localSelections);
}

void EditorViewport::pull_local_selections_from_engine() {
  if (!m_independentSelections || m_buffer == nullptr) return;
  m_localSelections = m_buffer->selections();
}

void EditorViewport::handle_buffer_change(const core::editor::BufferChangeEvent& event) {
  if (m_independentSelections && !m_suppressDeltaShift && m_buffer != nullptr &&
      !event.deltas.empty()) {
    auto shift_off = [&](size_t off) -> size_t {
      for (const auto& d : event.deltas) {
        if (off >= d.old_end_byte) {
          off = off - d.old_end_byte + d.new_end_byte;
        } else if (off > d.start_byte) {
          off = d.new_end_byte;
        }
      }
      return (std::min)(off, m_buffer->byte_length());
    };
    const auto rs = m_localSelections.ranges();
    std::vector<core::editor::SelectionRange> shifted;
    shifted.reserve(rs.size());
    for (const auto& r : rs) {
      shifted.push_back(core::editor::SelectionRange{
          shift_off(r.anchor_byte), shift_off(r.active_byte), r.preferred_visual_col});
    }
    m_localSelections.set_ranges(std::move(shifted), m_localSelections.primary_index());
    m_localSelections.clamp_to_buffer(m_buffer->piece_table());
  }

  m_layoutCache.set_tab_width(m_buffer != nullptr ? m_buffer->tab_width() : 4);
  if (!m_inlayHintsByLine.empty() && !event.deltas.empty() && m_buffer != nullptr) {
    // Shift or evict line-keyed inlay hints across line insertions/deletions until LSP refreshes.
    for (const auto& d : event.deltas) {
      const size_t first_line = d.start_point.line;
      const size_t old_line_count = (d.old_end_point.line - first_line) + 1;
      const size_t new_line_count = (d.new_end_point.line - first_line) + 1;
      const int64_t line_delta =
          static_cast<int64_t>(new_line_count) - static_cast<int64_t>(old_line_count);
      std::unordered_map<size_t, std::vector<EditorInlayHint>> next_map;
      next_map.reserve(m_inlayHintsByLine.size());
      for (auto& [ln, vec] : m_inlayHintsByLine) {
        if (ln < first_line) {
          next_map.emplace(ln, std::move(vec));
        } else if (ln == first_line && old_line_count == 1 && new_line_count == 1) {
          std::vector<EditorInlayHint> kept;
          const int64_t col_delta = static_cast<int64_t>(d.new_end_point.column) -
                                    static_cast<int64_t>(d.old_end_point.column);
          for (auto& h : vec) {
            if (h.byte_column <= d.start_point.column) {
              kept.push_back(std::move(h));
            } else if (h.byte_column >= d.old_end_point.column) {
              const int64_t next_col = static_cast<int64_t>(h.byte_column) + col_delta;
              if (next_col >= 0) {
                h.byte_column = static_cast<size_t>(next_col);
                kept.push_back(std::move(h));
              }
            }
          }
          if (!kept.empty()) next_map.emplace(ln, std::move(kept));
        } else if (ln >= first_line + old_line_count) {
          const int64_t shifted = static_cast<int64_t>(ln) + line_delta;
          if (shifted >= 0 && static_cast<size_t>(shifted) < m_buffer->line_count()) {
            for (auto& h : vec) h.line = static_cast<size_t>(shifted);
            next_map.emplace(static_cast<size_t>(shifted), std::move(vec));
          }
        }
      }
      m_inlayHintsByLine = std::move(next_map);
    }
  }
  shift_semantic_tokens_for_change(event);
  m_layoutCache.invalidate_for_change(event);
  if (m_rainbowBracketsEnabled) {
    refresh_rainbow_brackets();
  }
  m_wrapPrefixDirty = true;
  m_maxKnownWidthPx = (std::max)(m_maxKnownWidthPx, m_layoutCache.max_cached_width());
  update_scrollbars();
  const int prevStickyH = sticky_header_height_px();
  refresh_sticky_headers();
  const int nextStickyH = sticky_header_height_px();
  if (prevStickyH > 0 || nextStickyH > 0) {
    viewport()->update(QRect(0, 0, viewport()->width(), (std::max)(prevStickyH, nextStickyH) + 6));
  }

  m_caretVisible = true;
  if (m_blinkTimer.isActive()) {
    m_blinkTimer.start(m_blinkInterval);
  }

  if (event.deltas.empty()) {
    viewport()->update();
    return;
  }

  bool line_count_changed = false;
  size_t min_line = event.deltas.front().start_point.line;
  size_t max_line = event.deltas.front().new_end_point.line;
  for (const auto& d : event.deltas) {
    min_line = (std::min)(min_line, d.start_point.line);
    max_line = (std::max)(max_line, d.new_end_point.line);
    if (d.old_end_point.line != d.new_end_point.line) {
      line_count_changed = true;
    }
  }

  const qreal line_h = m_layoutCache.line_height();
  const int scroll_y = verticalScrollBar()->value();
  const size_t min_vis = buffer_line_to_visual_row(min_line);
  const int top_px = (std::max)(
      0, static_cast<int>(std::floor(m_topPaddingPx + static_cast<qreal>(min_vis) * line_h)) -
             scroll_y);

  if (line_count_changed || (m_buffer != nullptr && m_buffer->anchors().has_virtual_lines())) {
    if (top_px < viewport()->height()) {
      viewport()->update(QRect(0, top_px, viewport()->width(), viewport()->height() - top_px));
    }
    return;
  }

  const size_t max_vis = buffer_line_to_visual_row(max_line) + 1;
  const int bot_px = (std::min)(
      viewport()->height(),
      static_cast<int>(std::ceil(m_topPaddingPx + static_cast<qreal>(max_vis) * line_h)) -
          scroll_y);
  if (bot_px > top_px) {
    viewport()->update(QRect(0, top_px, viewport()->width(), bot_px - top_px));
  }
  repaint_carets();
}

void EditorViewport::update_scrollbars() {
  const int vp_h = (std::max)(1, viewport()->height());
  const int vp_w = (std::max)(1, viewport()->width());
  const qreal line_h = m_layoutCache.line_height();

  const size_t rows = total_visual_rows();
  const int content_h =
      static_cast<int>(std::ceil(m_topPaddingPx + static_cast<qreal>((std::max<size_t>)(1, rows)) * line_h + m_bottomPaddingPx));
  verticalScrollBar()->setPageStep(vp_h);
  verticalScrollBar()->setSingleStep((std::max)(1, static_cast<int>(std::round(line_h / 3.0))));
  verticalScrollBar()->setRange(0, (std::max)(0, content_h - vp_h));

  if (m_wordWrapEnabled) {
    if (horizontalScrollBarPolicy() != Qt::ScrollBarAlwaysOff) {
      setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    }
    horizontalScrollBar()->setRange(0, 0);
    horizontalScrollBar()->setValue(0);
    return;
  }

  if (horizontalScrollBarPolicy() != Qt::ScrollBarAsNeeded) {
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  }
  m_maxKnownWidthPx = (std::max)(m_maxKnownWidthPx, m_layoutCache.max_cached_width());
  const int content_w =
      static_cast<int>(std::ceil(m_leftPaddingPx + m_maxKnownWidthPx + m_rightPaddingPx));
  horizontalScrollBar()->setPageStep(vp_w);
  horizontalScrollBar()->setSingleStep(
      (std::max)(1, static_cast<int>(std::round(m_layoutCache.space_advance()))));
  horizontalScrollBar()->setRange(0, (std::max)(0, content_w - vp_w));
}

void EditorViewport::setWordWrapEnabled(bool enabled) {
  if (m_wordWrapEnabled == enabled) return;
  m_wordWrapEnabled = enabled;
  recompute_wrap_layout();
  refresh_sticky_headers();
  if (viewport()) viewport()->update();
}

void EditorViewport::recompute_wrap_layout() {
  if (m_wordWrapEnabled) {
    const qreal min_wrap_px = std::max<qreal>(32.0, m_layoutCache.space_advance() * 4.0);
    const qreal avail_w = viewport()
                              ? (static_cast<qreal>(viewport()->width()) - m_leftPaddingPx - m_rightPaddingPx)
                              : 0.0;
    m_layoutCache.set_wrap_width(std::max<qreal>(min_wrap_px, avail_w));
  } else {
    m_layoutCache.set_wrap_width(0.0);
  }
  m_wrapPrefixDirty = true;
  update_scrollbars();
  if (viewport()) viewport()->update();
}

void EditorViewport::ensure_wrap_prefix_fresh() const {
  if (!m_wordWrapEnabled || !m_wrapPrefixDirty || m_buffer == nullptr) return;
  const size_t n = m_buffer->line_count();
  m_wrapPrefixRows.assign(n + 1, 0);
  size_t acc = 0;
  const size_t base_total = m_buffer->total_visual_rows();
  for (size_t ln = 0; ln < n; ++ln) {
    m_wrapPrefixRows[ln] = acc;
    if (m_buffer->is_line_hidden(ln)) continue;
    const size_t sub_cnt = m_layoutCache.visual_line_count(ln);
    const size_t base_row = m_buffer->buffer_line_to_visual_row(ln);
    const size_t next_base = (ln + 1 < n) ? m_buffer->buffer_line_to_visual_row(ln + 1) : base_total;
    const size_t extra_virt = (next_base > base_row + 1) ? (next_base - base_row - 1) : 0;
    acc += sub_cnt + extra_virt;
  }
  m_wrapPrefixRows[n] = acc;
  m_wrapPrefixDirty = false;
}

size_t EditorViewport::visual_line_count_for_line(size_t zero_based_line) const {
  if (!m_wordWrapEnabled || m_buffer == nullptr || zero_based_line >= m_buffer->line_count()) return 1;
  return m_layoutCache.visual_line_count(zero_based_line);
}

size_t EditorViewport::visual_row_to_buffer_line_sub(size_t visual_row,
                                                     size_t* sub_line_out,
                                                     bool* is_virtual_out,
                                                     size_t* virt_line_index_out) const {
  if (sub_line_out != nullptr) *sub_line_out = 0;
  if (m_buffer == nullptr) {
    if (is_virtual_out != nullptr) *is_virtual_out = false;
    if (virt_line_index_out != nullptr) *virt_line_index_out = 0;
    return 0;
  }
  if (!m_wordWrapEnabled) {
    return m_buffer->visual_row_to_buffer_line(visual_row, is_virtual_out, virt_line_index_out);
  }
  ensure_wrap_prefix_fresh();
  const size_t n = m_buffer->line_count();
  if (n == 0 || m_wrapPrefixRows.size() < n + 1) {
    if (is_virtual_out != nullptr) *is_virtual_out = false;
    if (virt_line_index_out != nullptr) *virt_line_index_out = 0;
    return 0;
  }
  const size_t total = m_wrapPrefixRows[n];
  const size_t clamped_row = (total > 0) ? (std::min)(visual_row, total - 1) : 0;
  auto it = std::upper_bound(m_wrapPrefixRows.begin(), m_wrapPrefixRows.begin() + static_cast<ptrdiff_t>(n),
                             clamped_row);
  size_t ln = (it == m_wrapPrefixRows.begin())
                  ? 0
                  : static_cast<size_t>((it - m_wrapPrefixRows.begin()) - 1);
  while (ln + 1 < n && m_wrapPrefixRows[ln] == m_wrapPrefixRows[ln + 1]) {
    ++ln;
  }
  const size_t rel = clamped_row - m_wrapPrefixRows[ln];
  const size_t sub_cnt = m_layoutCache.visual_line_count(ln);
  if (rel < sub_cnt) {
    if (sub_line_out != nullptr) *sub_line_out = rel;
    if (is_virtual_out != nullptr) *is_virtual_out = false;
    if (virt_line_index_out != nullptr) *virt_line_index_out = 0;
  } else {
    if (sub_line_out != nullptr) *sub_line_out = (sub_cnt > 0) ? (sub_cnt - 1) : 0;
    if (is_virtual_out != nullptr) *is_virtual_out = true;
    if (virt_line_index_out != nullptr) *virt_line_index_out = rel - sub_cnt;
  }
  return ln;
}

bool EditorViewport::move_caret_visually(int delta_rows, bool extend_selection) {
  if (!m_wordWrapEnabled || m_buffer == nullptr || m_buffer->line_count() == 0 || delta_rows == 0) {
    return false;
  }
  const auto primary = active_selections().primary();
  const core::editor::TextPoint pt = m_buffer->offset_to_point(primary.active_byte);
  const auto vpos = m_layoutCache.utf8_byte_to_visual_pos(pt.line, pt.column);
  const size_t cur_vis_row = buffer_line_to_visual_row(pt.line) + vpos.sub_line;
  const size_t total = total_visual_rows();
  if (total == 0) return false;
  const int64_t next_row_signed = std::clamp<int64_t>(
      static_cast<int64_t>(cur_vis_row) + static_cast<int64_t>(delta_rows),
      0, static_cast<int64_t>(total - 1));
  size_t target_sub = 0;
  const size_t target_line = visual_row_to_buffer_line_sub(static_cast<size_t>(next_row_signed), &target_sub);
  const size_t byte_col = m_layoutCache.xy_to_utf8_byte(target_line, vpos.x, target_sub);
  const size_t new_byte = m_buffer->line_range(target_line).start_byte + byte_col;
  const size_t anchor = extend_selection ? primary.anchor_byte : new_byte;
  const core::editor::SelectionRange next_range{anchor, new_byte, primary.preferred_visual_col};
  if (m_independentSelections) {
    m_localSelections.set_single(next_range);
  } else {
    core::editor::SelectionSet next_set;
    next_set.set_single(next_range);
    m_buffer->sync_pane_selections(next_set);
  }
  ensure_primary_caret_visible();
  if (viewport()) viewport()->update();
  return true;
}

void EditorViewport::refresh_blink_state() {
  if (m_reducedMotion || m_blinkInterval <= std::chrono::milliseconds::zero() || is_offscreen_qpa() || !hasFocus() ||
      m_buffer == nullptr) {
    m_blinkTimer.stop();
    m_caretVisible = true;
    return;
  }
  m_caretVisible = true;
  m_blinkTimer.start(m_blinkInterval);
}

void EditorViewport::repaint_carets() {
  if (m_buffer == nullptr) {
    return;
  }
  for (const auto& sel : active_selections().ranges()) {
    viewport()->update(byte_to_cursor_rect(sel.active_byte).adjusted(-2, -1, 2, 1));
  }
}

}  // namespace gridlock::ui::editor
