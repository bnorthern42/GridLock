/**
 * @file EditorViewport.cpp
 * @brief Pixel-scrolled `QAbstractScrollArea` viewport rendering `BufferEngine` via `TextLayoutCache`.
 */

#include "EditorViewport.hpp"

#include <QFocusEvent>
#include <QGuiApplication>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace gridlock::ui::editor {

namespace {

[[nodiscard]] bool is_offscreen_qpa() {
  return QGuiApplication::platformName().compare(QLatin1String("offscreen"),
                                                 Qt::CaseInsensitive) == 0;
}

}  // namespace

EditorViewport::EditorViewport(core::editor::BufferEngine* buffer, QWidget* parent)
    : QAbstractScrollArea(parent), m_layoutCache(nullptr) {
  setFrameShape(QFrame::NoFrame);
  setFocusPolicy(Qt::StrongFocus);
  viewport()->setAttribute(Qt::WA_OpaquePaintEvent, true);
  viewport()->setCursor(Qt::IBeamCursor);

  connect(&m_blinkTimer, &QTimer::timeout, this, [this]() {
    m_caretVisible = !m_caretVisible;
    repaint_carets();
  });

  set_buffer(buffer);
}

EditorViewport::~EditorViewport() {
  if (m_buffer != nullptr && m_listenerId != 0) {
    (void)m_buffer->remove_change_listener(m_listenerId);
    m_listenerId = 0;
  }
}

void EditorViewport::set_buffer(core::editor::BufferEngine* buffer) {
  if (m_buffer != nullptr && m_listenerId != 0) {
    (void)m_buffer->remove_change_listener(m_listenerId);
    m_listenerId = 0;
  }

  m_buffer = buffer;
  m_layoutCache.set_buffer(m_buffer);
  m_maxKnownWidthPx = 0.0;

  if (m_buffer != nullptr) {
    m_layoutCache.set_tab_width(m_buffer->tab_width());
    m_listenerId = m_buffer->add_change_listener(
        [this](const core::editor::BufferChangeEvent& ev) { handle_buffer_change(ev); });
  }

  update_scrollbars();
  refresh_blink_state();
  viewport()->update();
}

void EditorViewport::set_editor_font(const QFont& font) {
  QWidget::setFont(font);
  m_layoutCache.set_font(font);
  m_maxKnownWidthPx = 0.0;
  update_scrollbars();
  viewport()->update();
}

void EditorViewport::set_palette_colors(const EditorViewportPalette& palette) {
  m_palette = palette;
  viewport()->update();
}

void EditorViewport::set_caret_blink_interval(int interval_ms) {
  m_blinkIntervalMs = interval_ms;
  refresh_blink_state();
}

void EditorViewport::set_reduced_motion(bool reduced) {
  m_reducedMotion = reduced;
  refresh_blink_state();
  viewport()->update();
}

void EditorViewport::set_cursor_style(EditorCursorStyle style) {
  if (m_cursorStyle == style) return;
  m_cursorStyle = style;
  if (viewport()) viewport()->update();
}

size_t EditorViewport::point_to_byte(QPoint pos) const {
  if (m_buffer == nullptr || m_buffer->line_count() == 0) {
    return 0;
  }
  const qreal line_h = m_layoutCache.line_height();
  const qreal doc_y =
      std::max<qreal>(0.0, static_cast<qreal>(pos.y() + verticalScrollBar()->value()) - m_topPaddingPx);
  const size_t line =
      std::min(static_cast<size_t>(std::floor(doc_y / line_h)), m_buffer->line_count() - 1);

  const qreal doc_x = std::max<qreal>(
      0.0, static_cast<qreal>(pos.x() + horizontalScrollBar()->value()) - m_leftPaddingPx);
  const size_t byte_col = m_layoutCache.x_to_utf8_byte(line, doc_x);
  return m_buffer->line_range(line).start_byte + byte_col;
}

QRect EditorViewport::byte_to_cursor_rect(size_t byte_offset) const {
  const qreal line_h = m_layoutCache.line_height();
  const int caret_h = std::max(1, static_cast<int>(std::round(line_h)));
  if (m_buffer == nullptr) {
    return QRect(static_cast<int>(std::round(m_leftPaddingPx)),
                 static_cast<int>(std::round(m_topPaddingPx)), 2, caret_h);
  }

  const core::editor::TextPoint pt = m_buffer->offset_to_point(byte_offset);
  const qreal x_col = m_layoutCache.utf8_byte_to_x(pt.line, pt.column);
  const qreal x_doc = m_leftPaddingPx + x_col;
  const qreal y_doc = m_topPaddingPx + static_cast<qreal>(pt.line) * line_h;

  int caret_w = 2;
  if (m_cursorStyle == EditorCursorStyle::Block) {
    const core::editor::LineRange lr = m_buffer->line_range(pt.line);
    const qreal space_w = std::max<qreal>(6.0, m_layoutCache.space_advance());
    if (byte_offset < lr.content_end_byte) {
      const size_t next_b = std::min(lr.content_end_byte,
                                     m_buffer->piece_table().next_codepoint_offset(byte_offset));
      const qreal x_nxt = m_layoutCache.utf8_byte_to_x(pt.line, next_b - lr.start_byte);
      caret_w = std::max(static_cast<int>(std::round(space_w)),
                         static_cast<int>(std::round(x_nxt - x_col)));
    } else {
      caret_w = static_cast<int>(std::round(space_w));
    }
  }

  const int x_vp = static_cast<int>(std::round(x_doc)) - horizontalScrollBar()->value();
  const int y_vp = static_cast<int>(std::round(y_doc)) - verticalScrollBar()->value();
  return QRect(x_vp, y_vp, caret_w, caret_h);
}

void EditorViewport::ensure_primary_caret_visible() {
  if (m_buffer == nullptr) {
    return;
  }
  update_scrollbars();

  const size_t caret_byte = active_selections().primary().active_byte;
  const core::editor::TextPoint pt = m_buffer->offset_to_point(caret_byte);
  const qreal line_h = m_layoutCache.line_height();
  const qreal caret_top = m_topPaddingPx + static_cast<qreal>(pt.line) * line_h;
  const qreal caret_bottom = caret_top + line_h;
  const qreal caret_x = m_leftPaddingPx + m_layoutCache.utf8_byte_to_x(pt.line, pt.column);

  const int cur_v = verticalScrollBar()->value();
  const int vp_h = std::max(1, viewport()->height());
  if (caret_top < static_cast<qreal>(cur_v)) {
    verticalScrollBar()->setValue(std::max(0, static_cast<int>(std::floor(caret_top))));
  } else if (caret_bottom > static_cast<qreal>(cur_v + vp_h)) {
    verticalScrollBar()->setValue(
        std::clamp(static_cast<int>(std::ceil(caret_bottom)) - vp_h, 0,
                   verticalScrollBar()->maximum()));
  }

  const int cur_h = horizontalScrollBar()->value();
  const int vp_w = std::max(1, viewport()->width());
  const qreal margin_x = std::min<qreal>(24.0, static_cast<qreal>(vp_w) * 0.2);
  if (caret_x < static_cast<qreal>(cur_h) + m_leftPaddingPx) {
    horizontalScrollBar()->setValue(
        std::max(0, static_cast<int>(std::floor(caret_x - m_leftPaddingPx))));
  } else if (caret_x + margin_x > static_cast<qreal>(cur_h + vp_w)) {
    horizontalScrollBar()->setValue(
        std::clamp(static_cast<int>(std::ceil(caret_x + margin_x)) - vp_w, 0,
                   horizontalScrollBar()->maximum()));
  }
}

size_t EditorViewport::first_visible_line() const noexcept {
  if (m_buffer == nullptr || m_buffer->line_count() == 0) {
    return 0;
  }
  const qreal line_h = m_layoutCache.line_height();
  const qreal top_doc =
      std::max<qreal>(0.0, static_cast<qreal>(verticalScrollBar()->value()) - m_topPaddingPx);
  return std::min(static_cast<size_t>(std::floor(top_doc / line_h)), m_buffer->line_count() - 1);
}

size_t EditorViewport::last_visible_line() const noexcept {
  if (m_buffer == nullptr || m_buffer->line_count() == 0) {
    return 0;
  }
  const qreal line_h = m_layoutCache.line_height();
  const qreal bottom_doc = std::max<qreal>(
      0.0, static_cast<qreal>(verticalScrollBar()->value() + viewport()->height()) - m_topPaddingPx);
  return std::min(static_cast<size_t>(std::floor(bottom_doc / line_h)), m_buffer->line_count() - 1);
}

void EditorViewport::paintEvent(QPaintEvent* event) {
  QPainter painter(viewport());
  painter.setClipRect(event->rect());
  painter.fillRect(event->rect(), m_palette.background);

  if (m_buffer == nullptr || m_buffer->line_count() == 0) {
    return;
  }

  const qreal line_h = m_layoutCache.line_height();
  const int scroll_x = horizontalScrollBar()->value();
  const int scroll_y = verticalScrollBar()->value();
  const size_t total_lines = m_buffer->line_count();

  const qreal paint_top_doc =
      std::max<qreal>(0.0, static_cast<qreal>(event->rect().top() + scroll_y) - m_topPaddingPx);
  const qreal paint_bot_doc =
      std::max<qreal>(0.0, static_cast<qreal>(event->rect().bottom() + scroll_y) - m_topPaddingPx);

  const size_t first_line =
      std::min(static_cast<size_t>(std::floor(paint_top_doc / line_h)), total_lines - 1);
  const size_t last_line =
      std::min(static_cast<size_t>(std::floor(paint_bot_doc / line_h)), total_lines - 1);

  auto line_y_vp = [&](size_t line) -> qreal {
    return m_topPaddingPx + static_cast<qreal>(line) * line_h - static_cast<qreal>(scroll_y);
  };

  // 1. Current-line highlight band(s) for active carets (deduplicated per line).
  const auto& active_sels = active_selections();
  std::vector<size_t> active_lines;
  active_lines.reserve(active_sels.size());
  for (const auto& sel : active_sels.ranges()) {
    const size_t ln = m_buffer->offset_to_point(sel.active_byte).line;
    if (ln >= first_line && ln <= last_line) {
      active_lines.push_back(ln);
    }
  }
  std::sort(active_lines.begin(), active_lines.end());
  active_lines.erase(std::unique(active_lines.begin(), active_lines.end()), active_lines.end());
  for (size_t ln : active_lines) {
    painter.fillRect(QRectF(0.0, line_y_vp(ln), static_cast<qreal>(viewport()->width()), line_h),
                     m_palette.current_line_bg);
  }

  // 2. Multi-selection highlight rectangles across single-line and multi-line selections.
  for (const auto& sel : active_sels.ranges()) {
    if (sel.is_caret()) {
      continue;
    }
    const core::editor::TextPoint start_pt = m_buffer->offset_to_point(sel.start_byte());
    const core::editor::TextPoint end_pt = m_buffer->offset_to_point(sel.end_byte());
    if (end_pt.line < first_line || start_pt.line > last_line) {
      continue;
    }
    const size_t vis_lo = std::max(start_pt.line, first_line);
    const size_t vis_hi = std::min(end_pt.line, last_line);
    for (size_t ln = vis_lo; ln <= vis_hi; ++ln) {
      const core::editor::LineRange lr = m_buffer->line_range(ln);
      const qreal x0 = (ln == start_pt.line) ? m_layoutCache.utf8_byte_to_x(ln, start_pt.column) : 0.0;
      const qreal x1 = (ln == end_pt.line)
                           ? m_layoutCache.utf8_byte_to_x(ln, end_pt.column)
                           : (m_layoutCache.utf8_byte_to_x(ln, lr.content_length()) +
                              m_layoutCache.space_advance());
      if (x1 > x0) {
        const qreal draw_x = m_leftPaddingPx + x0 - static_cast<qreal>(scroll_x);
        painter.fillRect(QRectF(draw_x, line_y_vp(ln), x1 - x0, line_h), m_palette.selection_bg);
      }
    }
  }

  // 3. Visible lines rendered strictly within [first_line .. last_line] via TextLayoutCache.
  std::unordered_map<size_t, std::vector<const core::editor::AnchorRecord*>> virt_by_line;
  const auto extmarks = m_buffer->anchors().by_category(core::editor::AnchorCategory::Extmark);
  for (const auto& rec : extmarks) {
    if (rec.virt_text.empty()) continue;
    const size_t ln = m_buffer->offset_to_point(rec.byte_offset).line;
    if (ln >= first_line && ln <= last_line) {
      virt_by_line[ln].push_back(&rec);
    }
  }
  QFont virt_font = font();
  virt_font.setItalic(true);
  const QFontMetricsF virt_fm(virt_font);
  const qreal virt_gap = m_layoutCache.space_advance() * 2.0;

  painter.setPen(m_palette.foreground);
  bool width_grew = false;
  for (size_t ln = first_line; ln <= last_line; ++ln) {
    auto layout = m_layoutCache.layout_for_line(ln);
    if (!layout) {
      continue;
    }
    qreal line_w = 0.0;
    if (layout->lineCount() > 0) {
      line_w = layout->lineAt(0).naturalTextWidth();
      if (line_w > m_maxKnownWidthPx) {
        m_maxKnownWidthPx = line_w;
        width_grew = true;
      }
    }
    const qreal y_top = line_y_vp(ln);
    layout->draw(&painter, QPointF(m_leftPaddingPx - static_cast<qreal>(scroll_x), y_top));

    if (const auto vit = virt_by_line.find(ln); vit != virt_by_line.end()) {
      painter.save();
      painter.setFont(virt_font);
      qreal draw_x = m_leftPaddingPx + line_w + virt_gap - static_cast<qreal>(scroll_x);
      const qreal baseline_y = y_top + virt_fm.ascent();
      for (const auto* rec : vit->second) {
        QColor fg = m_palette.virtual_text_fg;
        if (!rec->virt_text_hl.empty()) {
          const QColor parsed(QString::fromUtf8(rec->virt_text_hl.data(),
                                                static_cast<qsizetype>(rec->virt_text_hl.size())));
          if (parsed.isValid()) fg = parsed;
        }
        fg.setAlpha(std::min(fg.alpha(), 195));
        painter.setPen(fg);
        const QString vtxt = QString::fromUtf8(rec->virt_text.data(),
                                               static_cast<qsizetype>(rec->virt_text.size()));
        painter.drawText(QPointF(draw_x, baseline_y), vtxt);
        draw_x += virt_fm.horizontalAdvance(vtxt) + virt_gap;
      }
      painter.restore();
    }
  }

  if (width_grew) {
    const int content_w =
        static_cast<int>(std::ceil(m_leftPaddingPx + m_maxKnownWidthPx + m_rightPaddingPx));
    const int vp_w = std::max(1, viewport()->width());
    const int new_max = std::max(0, content_w - vp_w);
    if (new_max > horizontalScrollBar()->maximum()) {
      horizontalScrollBar()->setRange(0, new_max);
    }
  }

  // 4. Crisp primary and secondary carets (vertical Bar in Insert/standard, solid/hollow Block in Vim Normal/Visual).
  if (m_cursorStyle == EditorCursorStyle::Block || m_caretVisible) {
    const auto ranges = active_sels.ranges();
    const size_t primary_idx = active_sels.primary_index();
    const bool vp_focused = hasFocus() || (viewport() && viewport()->hasFocus());
    for (size_t i = 0; i < ranges.size(); ++i) {
      const size_t ln = m_buffer->offset_to_point(ranges[i].active_byte).line;
      if (ln < first_line || ln > last_line) {
        continue;
      }
      const QRect caret_rect = byte_to_cursor_rect(ranges[i].active_byte);
      const QColor base_col = (i == primary_idx) ? m_palette.primary_caret : m_palette.secondary_caret;
      if (m_cursorStyle == EditorCursorStyle::Block) {
        if (vp_focused) {
          QColor fill = base_col;
          fill.setAlpha(135);
          painter.fillRect(caret_rect, fill);
        }
        painter.save();
        painter.setPen(QPen(base_col, 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(caret_rect.adjusted(0, 0, -1, -1));
        painter.restore();
      } else {
        painter.fillRect(caret_rect, base_col);
      }
    }
  }
  if (m_overlayPainter) m_overlayPainter(painter, event->rect());
  paint_sticky_headers(painter);
}

void EditorViewport::set_sticky_scroll_enabled(bool enabled) {
  if (m_stickyScrollEnabled == enabled) return;
  m_stickyScrollEnabled = enabled;
  refresh_sticky_headers();
  viewport()->update();
}

void EditorViewport::set_max_sticky_lines(size_t max_lines) {
  m_maxStickyLines = max_lines;
  refresh_sticky_headers();
  viewport()->update();
}

void EditorViewport::refresh_sticky_headers() {
  constexpr size_t kStickyMaxBytes = 2 * 1024 * 1024;
  if (!m_stickyScrollEnabled || m_buffer == nullptr || m_buffer->line_count() == 0 ||
      m_buffer->byte_length() >= kStickyMaxBytes) {
    m_activeStickyHeaders.clear();
    return;
  }
  m_activeStickyHeaders = core::editor::StickyScopeResolver::resolve(
      m_buffer->piece_table(), first_visible_line(), m_maxStickyLines);
}

void EditorViewport::scrollContentsBy(int dx, int dy) {
  QAbstractScrollArea::scrollContentsBy(dx, dy);
  refresh_sticky_headers();
}

int EditorViewport::sticky_header_height_px() const noexcept {
  if (!m_stickyScrollEnabled || m_activeStickyHeaders.empty()) return 0;
  return static_cast<int>(
      std::ceil(static_cast<qreal>(m_activeStickyHeaders.size()) * m_layoutCache.line_height()));
}

bool EditorViewport::handle_sticky_header_click(QPoint vp_pos) {
  if (!m_stickyScrollEnabled || m_buffer == nullptr || m_activeStickyHeaders.empty()) {
    return false;
  }
  const int sticky_h = sticky_header_height_px();
  if (vp_pos.y() < 0 || vp_pos.y() >= sticky_h) {
    return false;
  }
  const qreal line_h = std::max<qreal>(1.0, m_layoutCache.line_height());
  const size_t row = std::min(static_cast<size_t>(std::floor(vp_pos.y() / line_h)),
                              m_activeStickyHeaders.size() - 1);
  const size_t target_line = m_activeStickyHeaders[row].line;
  if (target_line >= m_buffer->line_count()) return false;

  const int target_y =
      static_cast<int>(std::floor(m_topPaddingPx + static_cast<qreal>(target_line) * line_h));
  verticalScrollBar()->setValue(target_y);
  m_buffer->set_cursor(m_buffer->line_range(target_line).start_byte);
  emit stickyHeaderClicked(target_line);
  viewport()->update();
  return true;
}

void EditorViewport::paint_sticky_headers(QPainter& painter) {
  refresh_sticky_headers();
  if (m_activeStickyHeaders.empty()) {
    return;
  }

  const qreal line_h = m_layoutCache.line_height();
  const qreal band_h = static_cast<qreal>(m_activeStickyHeaders.size()) * line_h;
  const qreal vp_w = static_cast<qreal>(viewport()->width());
  const int scroll_x = horizontalScrollBar()->value();

  painter.save();
  painter.setClipRect(QRectF(0.0, 0.0, vp_w, band_h + 5.0));

  const QColor sticky_bg = (m_palette.background.lightness() < 128)
                               ? m_palette.background.lighter(115)
                               : m_palette.background.darker(104);
  painter.fillRect(QRectF(0.0, 0.0, vp_w, band_h), sticky_bg);

  painter.setPen(m_palette.foreground);
  for (size_t i = 0; i < m_activeStickyHeaders.size(); ++i) {
    auto layout = m_layoutCache.layout_for_line(m_activeStickyHeaders[i].line);
    if (!layout) continue;
    layout->draw(&painter, QPointF(m_leftPaddingPx - static_cast<qreal>(scroll_x),
                                   static_cast<qreal>(i) * line_h));
  }

  // Subtle bottom divider and soft drop shadow beneath pinned scope headers.
  QColor divider = m_palette.foreground;
  divider.setAlpha(45);
  painter.fillRect(QRectF(0.0, band_h - 1.0, vp_w, 1.0), divider);

  QLinearGradient shadow(0.0, band_h, 0.0, band_h + 4.0);
  shadow.setColorAt(0.0, QColor(0, 0, 0, 72));
  shadow.setColorAt(1.0, QColor(0, 0, 0, 0));
  painter.fillRect(QRectF(0.0, band_h, vp_w, 4.0), shadow);
  painter.restore();
}

void EditorViewport::mousePressEvent(QMouseEvent* event) {
  if (event != nullptr && event->button() == Qt::LeftButton &&
      handle_sticky_header_click(event->position().toPoint())) {
    event->accept();
    return;
  }
  QAbstractScrollArea::mousePressEvent(event);
}

void EditorViewport::resizeEvent(QResizeEvent* event) {
  QAbstractScrollArea::resizeEvent(event);
  update_scrollbars();
}

void EditorViewport::wheelEvent(QWheelEvent* event) {
  const QPoint px_delta = event->pixelDelta();
  if (!px_delta.isNull()) {
    verticalScrollBar()->setValue(verticalScrollBar()->value() - px_delta.y());
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - px_delta.x());
    event->accept();
    return;
  }

  const QPoint angle = event->angleDelta();
  if (!angle.isNull()) {
    const qreal step_px = (m_layoutCache.line_height() * 3.0) / 120.0;
    const int dy = static_cast<int>(std::round(static_cast<qreal>(angle.y()) * step_px));
    const int dx = static_cast<int>(std::round(static_cast<qreal>(angle.x()) * step_px));
    verticalScrollBar()->setValue(verticalScrollBar()->value() - dy);
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - dx);
    event->accept();
    return;
  }

  QAbstractScrollArea::wheelEvent(event);
}

void EditorViewport::focusInEvent(QFocusEvent* event) {
  QAbstractScrollArea::focusInEvent(event);
  refresh_blink_state();
  repaint_carets();
}

void EditorViewport::focusOutEvent(QFocusEvent* event) {
  QAbstractScrollArea::focusOutEvent(event);
  refresh_blink_state();
  repaint_carets();
}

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
  const auto rs = m_localSelections.ranges();
  m_buffer->set_selections(std::vector<core::editor::SelectionRange>(rs.begin(), rs.end()),
                           m_localSelections.primary_index());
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
      return std::min(off, m_buffer->byte_length());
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
  m_layoutCache.invalidate_for_change(event);
  m_maxKnownWidthPx = std::max(m_maxKnownWidthPx, m_layoutCache.max_cached_width());
  update_scrollbars();

  m_caretVisible = true;
  if (m_blinkTimer.isActive()) {
    m_blinkTimer.start(m_blinkIntervalMs);
  }

  if (event.deltas.empty()) {
    viewport()->update();
    return;
  }

  bool line_count_changed = false;
  size_t min_line = event.deltas.front().start_point.line;
  size_t max_line = event.deltas.front().new_end_point.line;
  for (const auto& d : event.deltas) {
    min_line = std::min(min_line, d.start_point.line);
    max_line = std::max(max_line, d.new_end_point.line);
    if (d.old_end_point.line != d.new_end_point.line) {
      line_count_changed = true;
    }
  }

  const qreal line_h = m_layoutCache.line_height();
  const int scroll_y = verticalScrollBar()->value();
  const int top_px = std::max(
      0, static_cast<int>(std::floor(m_topPaddingPx + static_cast<qreal>(min_line) * line_h)) -
             scroll_y);

  if (line_count_changed) {
    if (top_px < viewport()->height()) {
      viewport()->update(QRect(0, top_px, viewport()->width(), viewport()->height() - top_px));
    }
    return;
  }

  const int bot_px = std::min(
      viewport()->height(),
      static_cast<int>(std::ceil(m_topPaddingPx + static_cast<qreal>(max_line + 1) * line_h)) -
          scroll_y);
  if (bot_px > top_px) {
    viewport()->update(QRect(0, top_px, viewport()->width(), bot_px - top_px));
  }
  repaint_carets();
}

void EditorViewport::update_scrollbars() {
  const int vp_h = std::max(1, viewport()->height());
  const int vp_w = std::max(1, viewport()->width());
  const qreal line_h = m_layoutCache.line_height();

  const size_t lines = (m_buffer != nullptr) ? m_buffer->line_count() : 1;
  const int content_h =
      static_cast<int>(std::ceil(m_topPaddingPx + static_cast<qreal>(lines) * line_h + m_bottomPaddingPx));
  verticalScrollBar()->setPageStep(vp_h);
  verticalScrollBar()->setSingleStep(std::max(1, static_cast<int>(std::round(line_h / 3.0))));
  verticalScrollBar()->setRange(0, std::max(0, content_h - vp_h));

  m_maxKnownWidthPx = std::max(m_maxKnownWidthPx, m_layoutCache.max_cached_width());
  const int content_w =
      static_cast<int>(std::ceil(m_leftPaddingPx + m_maxKnownWidthPx + m_rightPaddingPx));
  horizontalScrollBar()->setPageStep(vp_w);
  horizontalScrollBar()->setSingleStep(
      std::max(1, static_cast<int>(std::round(m_layoutCache.space_advance()))));
  horizontalScrollBar()->setRange(0, std::max(0, content_w - vp_w));
}

void EditorViewport::refresh_blink_state() {
  if (m_reducedMotion || m_blinkIntervalMs <= 0 || is_offscreen_qpa() || !hasFocus() ||
      m_buffer == nullptr) {
    m_blinkTimer.stop();
    m_caretVisible = true;
    return;
  }
  m_caretVisible = true;
  m_blinkTimer.start(m_blinkIntervalMs);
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
