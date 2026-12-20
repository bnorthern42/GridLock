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

[[nodiscard]] QColor resolve_virt_hl_color(const std::string& hl_group,
                                           const EditorViewportPalette& palette) {
  const bool is_dark = palette.background.lightness() < 128;
  auto pick = [](const QColor& custom, const char* dark_hex, const char* light_hex, bool dark) {
    return custom.isValid() ? custom : QColor(QLatin1String(dark ? dark_hex : light_hex));
  };
  if (hl_group.empty()) {
    return (!is_dark && palette.virtual_text_fg == QColor(0x94, 0xA3, 0xB8))
               ? QColor(QStringLiteral("#475569"))
               : palette.virtual_text_fg;
  }
  const QString key = QString::fromUtf8(hl_group.data(), static_cast<qsizetype>(hl_group.size()));
  if (const QColor parsed(key); parsed.isValid()) return parsed;
  if (key.compare(QLatin1String("Keyword"), Qt::CaseInsensitive) == 0 ||
      key.compare(QLatin1String("Statement"), Qt::CaseInsensitive) == 0)
    return pick(palette.virt_keyword_fg, "#c4b5fd", "#6d28d9", is_dark);
  if (key.compare(QLatin1String("String"), Qt::CaseInsensitive) == 0)
    return pick(palette.virt_string_fg, "#86efac", "#15803d", is_dark);
  if (key.compare(QLatin1String("Number"), Qt::CaseInsensitive) == 0 ||
      key.compare(QLatin1String("Constant"), Qt::CaseInsensitive) == 0)
    return pick(palette.virt_number_fg, "#fdba74", "#b45309", is_dark);
  if (key.compare(QLatin1String("Function"), Qt::CaseInsensitive) == 0 ||
      key.compare(QLatin1String("Identifier"), Qt::CaseInsensitive) == 0)
    return pick(palette.virt_function_fg, "#93c5fd", "#1d4ed8", is_dark);
  if (key.compare(QLatin1String("Type"), Qt::CaseInsensitive) == 0)
    return pick(palette.virt_type_fg, "#fde047", "#92400e", is_dark);
  if (key.compare(QLatin1String("Error"), Qt::CaseInsensitive) == 0 ||
      key.compare(QLatin1String("DiagnosticError"), Qt::CaseInsensitive) == 0)
    return pick(palette.virt_error_fg, "#fca5a5", "#b91c1c", is_dark);
  if (key.compare(QLatin1String("Warning"), Qt::CaseInsensitive) == 0 ||
      key.compare(QLatin1String("DiagnosticWarn"), Qt::CaseInsensitive) == 0)
    return pick(palette.virt_warning_fg, "#fcd34d", "#92400e", is_dark);
  if (key.compare(QLatin1String("Info"), Qt::CaseInsensitive) == 0 ||
      key.compare(QLatin1String("Hint"), Qt::CaseInsensitive) == 0)
    return pick(palette.virt_info_fg, "#67e8f9", "#0e7490", is_dark);
  return (!is_dark && palette.virtual_text_fg == QColor(0x94, 0xA3, 0xB8))
             ? QColor(QStringLiteral("#475569"))
             : palette.virtual_text_fg;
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
  m_stickyCacheValid = false;
  m_stickyScopesValid = false;
  m_cachedStickyScopes.clear();
  m_inlayHintsByLine.clear();
  m_inlaySuppressedLines.clear();
  m_semanticTokensByLine.clear();
  m_layoutCache.set_default_foreground(m_palette.foreground, 115);
  m_layoutCache.set_semantic_overlays_enabled(m_semanticHighlightingEnabled);

  if (m_buffer != nullptr) {
    m_layoutCache.set_tab_width(m_buffer->tab_width());
    m_listenerId = m_buffer->add_change_listener(
        [this](const core::editor::BufferChangeEvent& ev) { handle_buffer_change(ev); });
  }

  update_scrollbars();
  refresh_sticky_headers();
  refresh_blink_state();
  viewport()->update();
}

void EditorViewport::set_editor_font(const QFont& font) {
  QWidget::setFont(font);
  m_layoutCache.set_font(font);
  m_maxKnownWidthPx = 0.0;
  update_scrollbars();
  refresh_sticky_headers();
  viewport()->update();
}

void EditorViewport::set_palette_colors(const EditorViewportPalette& palette) {
  m_palette = palette;
  m_layoutCache.set_default_foreground(m_palette.foreground, 115);
  reapply_cached_semantic_tokens();
  viewport()->update();
}

void EditorViewport::set_caret_blink_interval(std::chrono::milliseconds interval) {
  m_blinkInterval = interval;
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
  const size_t vis_row = static_cast<size_t>(std::floor(doc_y / line_h));
  const size_t line = visual_row_to_buffer_line(vis_row);

  const qreal doc_x = std::max<qreal>(
      0.0, static_cast<qreal>(pos.x() + horizontalScrollBar()->value()) - m_leftPaddingPx);
  const size_t byte_col = visual_x_to_byte(line, doc_x);
  return m_buffer->line_range(line).start_byte + byte_col;
}

QRect EditorViewport::byte_to_cursor_rect(size_t byte_offset) const {
  const qreal line_h = m_layoutCache.line_height();
  const int caret_h = (std::max)(1, static_cast<int>(std::round(line_h)));
  if (m_buffer == nullptr) {
    return QRect(static_cast<int>(std::round(m_leftPaddingPx)),
                 static_cast<int>(std::round(m_topPaddingPx)), 2, caret_h);
  }

  const core::editor::TextPoint pt = m_buffer->offset_to_point(byte_offset);
  const qreal x_col = byte_to_visual_x(pt.line, pt.column);
  const qreal x_doc = m_leftPaddingPx + x_col;
  const size_t vis_row = buffer_line_to_visual_row(pt.line);
  const qreal y_doc = m_topPaddingPx + static_cast<qreal>(vis_row) * line_h;

  int caret_w = 2;
  if (m_cursorStyle == EditorCursorStyle::Block) {
    const core::editor::LineRange lr = m_buffer->line_range(pt.line);
    const qreal space_w = std::max<qreal>(6.0, m_layoutCache.space_advance());
    if (byte_offset < lr.content_end_byte) {
      const size_t next_b = (std::min)(lr.content_end_byte,
                                     m_buffer->piece_table().next_codepoint_offset(byte_offset));
      const qreal raw_cur = m_layoutCache.utf8_byte_to_x(pt.line, pt.column);
      const qreal raw_nxt = m_layoutCache.utf8_byte_to_x(pt.line, next_b - lr.start_byte);
      caret_w = (std::max)(static_cast<int>(std::round(space_w)),
                         static_cast<int>(std::round(raw_nxt - raw_cur)));
    } else {
      caret_w = static_cast<int>(std::round(space_w));
    }
  }

  const int x_vp = static_cast<int>(std::round(x_doc)) - horizontalScrollBar()->value();
  const int y_vp = static_cast<int>(std::round(y_doc)) - verticalScrollBar()->value();
  return QRect(x_vp, y_vp, caret_w, caret_h);
}

void EditorViewport::ensure_primary_caret_visible() {
  if (m_buffer == nullptr) return;
  update_scrollbars();
  refresh_sticky_headers();

  const size_t caret_byte = active_selections().primary().active_byte;
  const core::editor::TextPoint pt = m_buffer->offset_to_point(caret_byte);
  const qreal line_h = m_layoutCache.line_height();
  const size_t vis_row = buffer_line_to_visual_row(pt.line);
  const qreal caret_top = m_topPaddingPx + static_cast<qreal>(vis_row) * line_h;
  const qreal caret_bottom = caret_top + line_h;
  const qreal caret_x = m_leftPaddingPx + byte_to_visual_x(pt.line, pt.column);

  const int cur_v = verticalScrollBar()->value();
  const int vp_h = (std::max)(1, viewport()->height());
  auto clamped_sticky_h = [&]() {
    return (std::min)(sticky_header_height_px(),
                      (std::max)(0, vp_h - static_cast<int>(std::ceil(line_h))));
  };
  const int sticky_h = clamped_sticky_h();
  if (caret_top < static_cast<qreal>(cur_v + sticky_h)) {
    verticalScrollBar()->setValue((std::max)(0, static_cast<int>(std::floor(caret_top)) - sticky_h));
    const int post_sticky_h = clamped_sticky_h();
    if (caret_top < static_cast<qreal>(verticalScrollBar()->value() + post_sticky_h)) {
      verticalScrollBar()->setValue(
          (std::max)(0, static_cast<int>(std::floor(caret_top)) - post_sticky_h));
    }
  } else if (caret_bottom > static_cast<qreal>(cur_v + vp_h)) {
    verticalScrollBar()->setValue(
        std::clamp(static_cast<int>(std::ceil(caret_bottom)) - vp_h, 0,
                   verticalScrollBar()->maximum()));
  }

  const int cur_h = horizontalScrollBar()->value();
  const int vp_w = (std::max)(1, viewport()->width());
  const qreal margin_x = std::min<qreal>(24.0, static_cast<qreal>(vp_w) * 0.2);
  if (caret_x < static_cast<qreal>(cur_h) + m_leftPaddingPx) {
    horizontalScrollBar()->setValue(
        (std::max)(0, static_cast<int>(std::floor(caret_x - m_leftPaddingPx))));
  } else if (caret_x + margin_x > static_cast<qreal>(cur_h + vp_w)) {
    horizontalScrollBar()->setValue(
        std::clamp(static_cast<int>(std::ceil(caret_x + margin_x)) - vp_w, 0,
                   horizontalScrollBar()->maximum()));
  }
}

size_t EditorViewport::first_visible_line() const {
  if (m_buffer == nullptr || m_buffer->line_count() == 0) return 0;
  const qreal line_h = m_layoutCache.line_height();
  const qreal top_doc =
      std::max<qreal>(0.0, static_cast<qreal>(verticalScrollBar()->value()) - m_topPaddingPx);
  return visual_row_to_buffer_line(static_cast<size_t>(std::floor(top_doc / line_h)));
}

size_t EditorViewport::last_visible_line() const {
  if (m_buffer == nullptr || m_buffer->line_count() == 0) return 0;
  const qreal line_h = m_layoutCache.line_height();
  const qreal bottom_doc = std::max<qreal>(
      0.0, static_cast<qreal>(verticalScrollBar()->value() + viewport()->height()) - m_topPaddingPx);
  return visual_row_to_buffer_line(static_cast<size_t>(std::floor(bottom_doc / line_h)));
}

size_t EditorViewport::buffer_line_to_visual_row(size_t zero_based_line) const {
  return (m_buffer == nullptr) ? zero_based_line : m_buffer->buffer_line_to_visual_row(zero_based_line);
}

size_t EditorViewport::visual_row_to_buffer_line(size_t visual_row,
                                                 bool* is_virtual_out,
                                                 size_t* virt_line_index_out) const {
  if (m_buffer == nullptr) {
    if (is_virtual_out != nullptr) *is_virtual_out = false;
    if (virt_line_index_out != nullptr) *virt_line_index_out = 0;
    return 0;
  }
  return m_buffer->visual_row_to_buffer_line(visual_row, is_virtual_out, virt_line_index_out);
}

size_t EditorViewport::total_visual_rows() const noexcept {
  return (m_buffer != nullptr) ? m_buffer->total_visual_rows() : 0;
}

void EditorViewport::refresh_virtual_layout() {
  update_scrollbars();
  refresh_sticky_headers();
  if (viewport() != nullptr) viewport()->update();
}

void EditorViewport::jump_to_line(size_t zero_based_line, size_t byte_col) {
  if (m_buffer == nullptr || m_buffer->line_count() == 0) return;
  const size_t clamped_line = (std::min)(zero_based_line, m_buffer->line_count() - 1);
  if (m_buffer->unfold_line(clamped_line)) {
    refresh_virtual_layout();
  }
  const core::editor::LineRange lr = m_buffer->line_range(clamped_line);
  const size_t target_byte =
      m_buffer->piece_table().clamp_to_char_boundary_left((std::min)(lr.start_byte + byte_col, lr.content_end_byte));
  if (m_independentSelections) {
    m_localSelections.set_single(core::editor::SelectionRange::caret(target_byte));
  } else {
    m_buffer->set_cursor(target_byte);
  }
  ensure_primary_caret_visible();
  if (viewport() != nullptr) viewport()->update();
}

QString EditorViewport::collapsed_fold_badge_text(size_t zero_based_line) const {
  if (m_buffer == nullptr) return {};
  const size_t hidden_cnt = m_buffer->fold_tree().collapsed_line_count(zero_based_line);
  if (hidden_cnt == 0) return {};
  return QStringLiteral("... (%1 %2)")
      .arg(hidden_cnt)
      .arg(hidden_cnt == 1 ? QStringLiteral("line") : QStringLiteral("lines"));
}

qreal EditorViewport::collapsed_fold_badge_width(size_t zero_based_line) const {
  const QString txt = collapsed_fold_badge_text(zero_based_line);
  if (txt.isEmpty()) return 0.0;
  QFont badge_font = font();
  if (badge_font.pointSizeF() > 0.0) {
    badge_font.setPointSizeF(std::max<qreal>(8.0, badge_font.pointSizeF() * 0.88));
  }
  const QFontMetricsF bfm(badge_font);
  return bfm.horizontalAdvance(txt) + 14.0 + m_layoutCache.space_advance() * 1.5;
}

void EditorViewport::paintEvent(QPaintEvent* event) {
  QPainter painter(viewport());
  painter.setClipRect(event->rect());
  painter.fillRect(event->rect(), m_palette.background);
  paint_edge_column_background(painter, event->rect());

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

  const size_t first_vis_row = static_cast<size_t>(std::floor(paint_top_doc / line_h));
  const size_t last_vis_row = static_cast<size_t>(std::floor(paint_bot_doc / line_h));
  const size_t first_line =
      (std::min)(visual_row_to_buffer_line(first_vis_row), total_lines - 1);
  const size_t last_line =
      (std::min)(visual_row_to_buffer_line(last_vis_row), total_lines - 1);

  auto line_y_vp = [&](size_t line) -> qreal {
    const size_t vis_row = buffer_line_to_visual_row(line);
    return m_topPaddingPx + static_cast<qreal>(vis_row) * line_h - static_cast<qreal>(scroll_y);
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
    if (m_buffer->is_line_hidden(ln)) continue;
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
    const size_t vis_lo = (std::max)(start_pt.line, first_line);
    const size_t vis_hi = (std::min)(end_pt.line, last_line);
    for (size_t ln = vis_lo; ln <= vis_hi; ++ln) {
      if (m_buffer->is_line_hidden(ln)) continue;
      const qreal x0 = (ln == start_pt.line) ? byte_to_visual_x(ln, start_pt.column) : 0.0;
      const qreal x1 = (ln == end_pt.line)
                           ? byte_to_visual_x(ln, end_pt.column)
                           : (line_visual_width(ln) + m_layoutCache.space_advance());
      if (x1 > x0) {
        const qreal draw_x = m_leftPaddingPx + x0 - static_cast<qreal>(scroll_x);
        painter.fillRect(QRectF(draw_x, line_y_vp(ln), x1 - x0, line_h), m_palette.selection_bg);
      }
    }
  }

  // 3. Visible lines rendered strictly within [first_line .. last_line] via TextLayoutCache.
  std::unordered_map<size_t, std::vector<const core::editor::AnchorRecord*>> virt_by_line;
  std::unordered_map<size_t, std::vector<const core::editor::VirtualLine*>> vlines_by_line;
  const auto extmarks = m_buffer->anchors().by_category(core::editor::AnchorCategory::Extmark);
  for (const auto& rec : extmarks) {
    if (rec.virt_text.empty() && rec.virt_lines.empty()) continue;
    const size_t ln = m_buffer->offset_to_point(rec.byte_offset).line;
    if (ln >= first_line && ln <= last_line) {
      if (!rec.virt_text.empty()) {
        virt_by_line[ln].push_back(&rec);
      }
      for (const auto& vl : rec.virt_lines) {
        vlines_by_line[ln].push_back(&vl);
      }
    }
  }
  QFont virt_font = font();
  virt_font.setItalic(true);
  const QFontMetricsF virt_fm(virt_font);
  const qreal virt_gap = m_layoutCache.space_advance() * 2.0;

  QFont fold_badge_font = font();
  if (fold_badge_font.pointSizeF() > 0.0) {
    fold_badge_font.setPointSizeF(std::max<qreal>(8.0, fold_badge_font.pointSizeF() * 0.88));
  }
  const QFontMetricsF fold_bfm(fold_badge_font);
  const qreal fold_gap = m_layoutCache.space_advance() * 1.5;

  painter.setPen(m_palette.foreground);
  QColor dimmed_fg = m_palette.foreground;
  dimmed_fg.setAlpha((dimmed_fg.alpha() * m_layoutCache.inactive_alpha()) / 255);
  bool width_grew = false;
  for (size_t ln = first_line; ln <= last_line; ++ln) {
    if (m_buffer->is_line_hidden(ln)) continue;
    auto layout = m_layoutCache.layout_for_line(ln);
    if (!layout) {
      continue;
    }
    painter.setPen(m_layoutCache.is_line_inactive_effective(ln) ? dimmed_fg : m_palette.foreground);
    const qreal y_top = line_y_vp(ln);
    const qreal line_w = paint_line_with_inlay_hints(
        painter, ln, *layout, m_leftPaddingPx - static_cast<qreal>(scroll_x), y_top, line_h);
    qreal post_line_w = line_w;

    const QString fold_badge = collapsed_fold_badge_text(ln);
    if (!fold_badge.isEmpty()) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing, true);
      const qreal pill_w = fold_bfm.horizontalAdvance(fold_badge) + 12.0;
      const qreal pill_h = std::max<qreal>(13.0, line_h - 4.0);
      const qreal pill_x = m_leftPaddingPx + line_w + fold_gap - static_cast<qreal>(scroll_x);
      const QRectF pill_rect(pill_x, y_top + (line_h - pill_h) * 0.5, pill_w, pill_h);
      QColor bg = m_palette.inlay_type_bg.isValid() ? m_palette.inlay_type_bg : m_palette.current_line_bg;
      if (!m_palette.inlay_type_bg.isValid()) bg.setAlpha(210);
      QColor brd = m_palette.inlay_border.isValid() ? m_palette.inlay_border : m_palette.virtual_text_fg;
      if (!m_palette.inlay_border.isValid()) brd.setAlpha(90);
      painter.setPen(QPen(brd, 1.0));
      painter.setBrush(bg);
      painter.drawRoundedRect(pill_rect, 3.5, 3.5);
      painter.setFont(fold_badge_font);
      painter.setPen(m_palette.virtual_text_fg);
      painter.drawText(pill_rect, Qt::AlignCenter, fold_badge);
      painter.restore();
      post_line_w += fold_gap + pill_w;
    }

    if (post_line_w > m_maxKnownWidthPx) {
      m_maxKnownWidthPx = post_line_w;
      width_grew = true;
    }

    if (const auto vit = virt_by_line.find(ln); vit != virt_by_line.end()) {
      painter.save();
      painter.setFont(virt_font);
      qreal draw_x = m_leftPaddingPx + post_line_w + virt_gap - static_cast<qreal>(scroll_x);
      const qreal baseline_y = y_top + virt_fm.ascent();
      for (const auto* rec : vit->second) {
        painter.setPen(resolve_virt_hl_color(rec->virt_text_hl, m_palette));
        const QString vtxt = QString::fromUtf8(rec->virt_text.data(),
                                               static_cast<qsizetype>(rec->virt_text.size()));
        painter.drawText(QPointF(draw_x, baseline_y), vtxt);
        draw_x += virt_fm.horizontalAdvance(vtxt) + virt_gap;
      }
      painter.restore();
    }

    if (const auto vlit = vlines_by_line.find(ln); vlit != vlines_by_line.end()) {
      painter.save();
      painter.setFont(virt_font);
      const auto& vlines = vlit->second;
      for (size_t vi = 0; vi < vlines.size(); ++vi) {
        const qreal vy_top = y_top + static_cast<qreal>(vi + 1) * line_h;
        const qreal baseline_y = vy_top + virt_fm.ascent();
        qreal chunk_x = m_leftPaddingPx - static_cast<qreal>(scroll_x);
        qreal vline_w = 0.0;
        for (const auto& chunk : *vlines[vi]) {
          painter.setPen(resolve_virt_hl_color(chunk.hl_group, m_palette));
          const QString ctxt = QString::fromUtf8(chunk.text.data(),
                                                 static_cast<qsizetype>(chunk.text.size()));
          painter.drawText(QPointF(chunk_x, baseline_y), ctxt);
          const qreal adv = virt_fm.horizontalAdvance(ctxt);
          chunk_x += adv;
          vline_w += adv;
        }
        if (vline_w > m_maxKnownWidthPx) {
          m_maxKnownWidthPx = vline_w;
          width_grew = true;
        }
      }
      painter.restore();
    }
  }

  if (width_grew) {
    const int content_w =
        static_cast<int>(std::ceil(m_leftPaddingPx + m_maxKnownWidthPx + m_rightPaddingPx));
    const int vp_w = (std::max)(1, viewport()->width());
    const int new_max = (std::max)(0, content_w - vp_w);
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
      if (ln < first_line || ln > last_line || m_buffer->is_line_hidden(ln)) {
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
  if (!m_stickyScrollEnabled || m_buffer == nullptr || m_buffer->line_count() == 0 || m_buffer->byte_length() >= kStickyMaxBytes) {
    m_activeStickyHeaders.clear(); m_cachedStickyScopes.clear(); m_stickyScopesValid = false; m_stickyCacheValid = false; return;
  }
  const uint64_t rev = m_buffer->revision();
  const size_t firstLn = first_visible_line();
  if (m_stickyCacheValid && m_stickyCacheRevision == rev && m_stickyCacheFirstLine == firstLn && m_stickyCacheMaxLines == m_maxStickyLines) return;
  if (!m_stickyScopesValid || m_stickyScopesRevision != rev) {
    m_cachedStickyScopes = core::editor::StickyScopeResolver::extract_scopes(m_buffer->piece_table());
    m_stickyScopesRevision = rev; m_stickyScopesValid = true;
  }
  m_activeStickyHeaders = core::editor::StickyScopeResolver::resolve_from_scopes(m_buffer->piece_table(), m_cachedStickyScopes, firstLn, m_maxStickyLines);
  m_stickyCacheRevision = rev; m_stickyCacheFirstLine = firstLn; m_stickyCacheMaxLines = m_maxStickyLines; m_stickyCacheValid = true;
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
  const size_t row = (std::min)(static_cast<size_t>(std::floor(vp_pos.y() / line_h)),
                              m_activeStickyHeaders.size() - 1);
  const size_t target_line = m_activeStickyHeaders[row].line;
  if (target_line >= m_buffer->line_count()) return false;

  const size_t target_vis_row = buffer_line_to_visual_row(target_line);
  const int target_y =
      static_cast<int>(std::floor(m_topPaddingPx + static_cast<qreal>(target_vis_row) * line_h));
  verticalScrollBar()->setValue(target_y);
  const size_t target_byte = m_buffer->line_range(target_line).start_byte;
  if (m_independentSelections) {
    m_localSelections.set_single(core::editor::SelectionRange::caret(target_byte));
  } else {
    m_buffer->set_cursor(target_byte);
  }
  emit stickyHeaderClicked(target_line);
  viewport()->update();
  return true;
}

void EditorViewport::paint_sticky_headers(QPainter& painter) {
  if (!m_stickyScrollEnabled || m_activeStickyHeaders.empty()) {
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
  if (event != nullptr && event->button() == Qt::LeftButton && handle_sticky_header_click(event->position().toPoint())) {
    event->accept(); return;
  }
  QAbstractScrollArea::mousePressEvent(event);
}

void EditorViewport::resizeEvent(QResizeEvent* event) {
  QAbstractScrollArea::resizeEvent(event);
  update_scrollbars();
  refresh_sticky_headers();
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

  const size_t rows = (m_buffer != nullptr) ? m_buffer->total_visual_rows() : 1;
  const int content_h =
      static_cast<int>(std::ceil(m_topPaddingPx + static_cast<qreal>(rows) * line_h + m_bottomPaddingPx));
  verticalScrollBar()->setPageStep(vp_h);
  verticalScrollBar()->setSingleStep((std::max)(1, static_cast<int>(std::round(line_h / 3.0))));
  verticalScrollBar()->setRange(0, (std::max)(0, content_h - vp_h));

  m_maxKnownWidthPx = (std::max)(m_maxKnownWidthPx, m_layoutCache.max_cached_width());
  const int content_w =
      static_cast<int>(std::ceil(m_leftPaddingPx + m_maxKnownWidthPx + m_rightPaddingPx));
  horizontalScrollBar()->setPageStep(vp_w);
  horizontalScrollBar()->setSingleStep(
      (std::max)(1, static_cast<int>(std::round(m_layoutCache.space_advance()))));
  horizontalScrollBar()->setRange(0, (std::max)(0, content_w - vp_w));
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
