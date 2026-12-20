/**
 * @file EditorViewportInlayHints.cpp
 * @brief Non-destructive virtual pill layout, painting, tooltip lookup, and horizontal
 *        screen <-> UTF-8 byte coordinate mapping for `EditorViewport` LSP inlay hints.
 */

#include "EditorViewport.hpp"

#include <QEvent>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QPainter>
#include <QScrollBar>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <utility>

namespace gridlock::ui::editor {

namespace {

constexpr qreal kPillHorizontalPadPx = 5.0;
constexpr qreal kDefaultSideGapPx = 1.5;
constexpr qreal kExplicitPadGapPx = 4.0;

}  // namespace

void EditorViewport::set_inlay_hints_enabled(bool enabled) {
  if (m_inlayHintsEnabled == enabled) return;
  m_inlayHintsEnabled = enabled;
  m_maxKnownWidthPx = m_layoutCache.max_cached_width();
  update_scrollbars();
  if (viewport()) viewport()->update();
}

void EditorViewport::set_inlay_hints_zen_suppressed(bool suppressed) {
  if (m_inlayZenSuppressed == suppressed) return;
  m_inlayZenSuppressed = suppressed;
  m_maxKnownWidthPx = m_layoutCache.max_cached_width();
  update_scrollbars();
  if (viewport()) viewport()->update();
}

void EditorViewport::set_inlay_hints_for_range(size_t start_line,
                                               size_t end_line,
                                               const std::vector<EditorInlayHint>& hints) {
  for (auto it = m_inlayHintsByLine.begin(); it != m_inlayHintsByLine.end();) {
    if (it->first >= start_line && it->first <= end_line) {
      it = m_inlayHintsByLine.erase(it);
    } else {
      ++it;
    }
  }
  for (const auto& h : hints) {
    if (h.label.trimmed().isEmpty()) continue;
    auto& vec = m_inlayHintsByLine[h.line];
    vec.push_back(h);
  }
  for (auto& [ln, vec] : m_inlayHintsByLine) {
    if (ln < start_line || ln > end_line) continue;
    std::stable_sort(vec.begin(), vec.end(),
                     [](const EditorInlayHint& a, const EditorInlayHint& b) {
                       return a.byte_column < b.byte_column;
                     });
  }
  if (viewport()) viewport()->update();
}

void EditorViewport::set_inlay_hints(const std::vector<EditorInlayHint>& hints) {
  m_inlayHintsByLine.clear();
  for (const auto& h : hints) {
    if (h.label.trimmed().isEmpty()) continue;
    m_inlayHintsByLine[h.line].push_back(h);
  }
  for (auto& [ln, vec] : m_inlayHintsByLine) {
    (void)ln;
    std::stable_sort(vec.begin(), vec.end(),
                     [](const EditorInlayHint& a, const EditorInlayHint& b) {
                       return a.byte_column < b.byte_column;
                     });
  }
  m_maxKnownWidthPx = m_layoutCache.max_cached_width();
  update_scrollbars();
  if (viewport()) viewport()->update();
}

void EditorViewport::clear_inlay_hints() {
  if (m_inlayHintsByLine.empty()) return;
  m_inlayHintsByLine.clear();
  m_maxKnownWidthPx = m_layoutCache.max_cached_width();
  update_scrollbars();
  if (viewport()) viewport()->update();
}

void EditorViewport::set_inlay_suppressed_lines(std::unordered_set<size_t> lines) {
  if (m_inlaySuppressedLines == lines) return;
  m_inlaySuppressedLines = std::move(lines);
  if (viewport()) viewport()->update();
}

std::vector<EditorInlayHint> EditorViewport::effective_inlay_hints_for_line(size_t line) const {
  if (!m_inlayHintsEnabled || m_inlayZenSuppressed || m_buffer == nullptr ||
      line >= m_buffer->line_count() || m_inlaySuppressedLines.contains(line)) {
    return {};
  }
  const auto it = m_inlayHintsByLine.find(line);
  if (it == m_inlayHintsByLine.end()) return {};
  return it->second;
}

QFont EditorViewport::inlay_pill_font() const {
  QFont f = font();
  if (f.pointSizeF() > 0.0) {
    f.setPointSizeF((std::max)(7.5, f.pointSizeF() * 0.86));
  } else if (f.pixelSize() > 0) {
    f.setPixelSize((std::max)(9, static_cast<int>(std::round(f.pixelSize() * 0.86))));
  }
  return f;
}

std::vector<EditorViewport::PositionedInlayPill> EditorViewport::compute_line_inlay_pills(
    size_t line) const {
  std::vector<PositionedInlayPill> out;
  const auto hints = effective_inlay_hints_for_line(line);
  if (hints.empty() || m_buffer == nullptr || line >= m_buffer->line_count()) {
    return out;
  }

  const core::editor::LineRange lr = m_buffer->line_range(line);
  const size_t line_len = lr.content_length();
  const QFontMetricsF fm(inlay_pill_font());
  qreal cum_shift = 0.0;
  out.reserve(hints.size());

  for (const auto& h : hints) {
    const size_t clamped_col = (std::min)(h.byte_column, line_len);
    const size_t safe_abs = m_buffer->piece_table().clamp_to_char_boundary_left(
        lr.start_byte + clamped_col);
    const size_t anchor_col = (safe_abs >= lr.start_byte) ? (safe_abs - lr.start_byte) : 0u;
    const qreal raw_x = m_layoutCache.utf8_byte_to_x(line, anchor_col);

    const QString text = h.label.trimmed();
    const qreal text_w = std::ceil(fm.horizontalAdvance(text));
    const qreal pill_w = text_w + 2.0 * kPillHorizontalPadPx;
    const qreal left_gap = h.padding_left ? kExplicitPadGapPx : kDefaultSideGapPx;
    const qreal right_gap = h.padding_right ? kExplicitPadGapPx : kDefaultSideGapPx;
    const qreal total_adv = left_gap + pill_w + right_gap;

    PositionedInlayPill pill;
    pill.label = text;
    pill.tooltip = h.tooltip;
    pill.anchor_byte_col = anchor_col;
    pill.raw_anchor_x = raw_x;
    pill.visual_start_x = raw_x + cum_shift;
    pill.pill_draw_x = pill.visual_start_x + left_gap;
    pill.pill_width = pill_w;
    pill.total_advance = total_adv;
    pill.kind = h.kind;

    cum_shift += total_adv;
    out.push_back(std::move(pill));
  }
  return out;
}

qreal EditorViewport::byte_to_visual_x(size_t line, size_t byte_col) const {
  if (m_buffer == nullptr || line >= m_buffer->line_count()) return 0.0;
  const size_t line_len = m_buffer->line_range(line).content_length();
  const size_t clamped_col = (std::min)(byte_col, line_len);
  const qreal raw_x = m_layoutCache.utf8_byte_to_x(line, clamped_col);
  const auto pills = compute_line_inlay_pills(line);
  if (pills.empty()) return raw_x;

  qreal shift = 0.0;
  for (const auto& p : pills) {
    if (p.anchor_byte_col < clamped_col ||
        (p.anchor_byte_col == clamped_col && clamped_col < line_len)) {
      shift += p.total_advance;
    }
  }
  return raw_x + shift;
}

size_t EditorViewport::visual_x_to_byte(size_t line, qreal doc_x) const {
  if (m_buffer == nullptr || line >= m_buffer->line_count()) return 0;
  const qreal clamped_x = std::max<qreal>(0.0, doc_x);
  const auto pills = compute_line_inlay_pills(line);
  if (pills.empty()) {
    return m_layoutCache.x_to_utf8_byte(line, clamped_x);
  }

  qreal cum_shift = 0.0;
  for (const auto& p : pills) {
    if (clamped_x < p.visual_start_x) {
      return m_layoutCache.x_to_utf8_byte(line, std::max<qreal>(0.0, clamped_x - cum_shift));
    }
    const qreal pill_end_x = p.visual_start_x + p.total_advance;
    if (clamped_x < pill_end_x) {
      return p.anchor_byte_col;
    }
    cum_shift += p.total_advance;
  }
  return m_layoutCache.x_to_utf8_byte(line, std::max<qreal>(0.0, clamped_x - cum_shift));
}

qreal EditorViewport::line_visual_width(size_t line) const {
  if (m_buffer == nullptr || line >= m_buffer->line_count()) return 0.0;
  auto layout = m_layoutCache.layout_for_line(line);
  const qreal natural_w =
      (layout && layout->lineCount() > 0) ? layout->lineAt(0).naturalTextWidth() : 0.0;
  const auto pills = compute_line_inlay_pills(line);
  qreal total_pills_w = 0.0;
  for (const auto& p : pills) total_pills_w += p.total_advance;
  return natural_w + total_pills_w;
}

qreal EditorViewport::paint_line_with_inlay_hints(QPainter& painter,
                                                  size_t line,
                                                  QTextLayout& layout,
                                                  qreal base_x_vp,
                                                  qreal y_top_vp,
                                                  qreal line_h) const {
  const qreal natural_w = (layout.lineCount() > 0) ? layout.lineAt(0).naturalTextWidth() : 0.0;
  if (m_wordWrapEnabled) {
    layout.draw(&painter, QPointF(base_x_vp, y_top_vp));
    return natural_w;
  }
  const auto pills = compute_line_inlay_pills(line);
  if (pills.empty()) {
    layout.draw(&painter, QPointF(base_x_vp, y_top_vp));
    return natural_w;
  }

  const bool is_dark = m_palette.background.lightness() < 128;
  const QColor default_type_bg = is_dark ? QColor(56, 189, 248, 34) : QColor(2, 132, 199, 28);
  const QColor default_type_fg = is_dark ? QColor(148, 197, 235) : QColor(3, 105, 161);
  const QColor default_param_bg = is_dark ? QColor(148, 163, 184, 34) : QColor(100, 116, 139, 26);
  const QColor default_param_fg = is_dark ? QColor(163, 177, 198) : QColor(71, 85, 105);
  const QColor border_col = m_palette.inlay_border.isValid()
                                ? m_palette.inlay_border
                                : (is_dark ? QColor(148, 163, 184, 52) : QColor(100, 116, 139, 58));

  const QColor type_bg = m_palette.inlay_type_bg.isValid() ? m_palette.inlay_type_bg : default_type_bg;
  const QColor type_fg = m_palette.inlay_type_fg.isValid() ? m_palette.inlay_type_fg : default_type_fg;
  const QColor param_bg =
      m_palette.inlay_param_bg.isValid() ? m_palette.inlay_param_bg : default_param_bg;
  const QColor param_fg =
      m_palette.inlay_param_fg.isValid() ? m_palette.inlay_param_fg : default_param_fg;

  const QFont pill_font = inlay_pill_font();
  const qreal pill_h = std::clamp(line_h - 3.0, 11.0, (std::max)(12.0, line_h - 2.0));
  const qreal pill_y = y_top_vp + (line_h - pill_h) * 0.5;

  qreal prev_raw_x = 0.0;
  qreal cum_shift = 0.0;

  for (const auto& p : pills) {
    if (p.raw_anchor_x > prev_raw_x + 0.05) {
      const QRectF seg_clip(base_x_vp + cum_shift + prev_raw_x, y_top_vp,
                            p.raw_anchor_x - prev_raw_x, line_h + 2.0);
      painter.save();
      painter.setClipRect(seg_clip, Qt::IntersectClip);
      painter.setPen(m_palette.foreground);
      layout.draw(&painter, QPointF(base_x_vp + cum_shift, y_top_vp), {}, seg_clip);
      painter.restore();
    }

    // Draw muted rounded virtual pill badge.
    const QRectF pill_rect(base_x_vp + p.pill_draw_x, pill_y, p.pill_width, pill_h);
    const bool is_type = (p.kind == InlayHintKind::Type);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(border_col, 0.8));
    painter.setBrush(is_type ? type_bg : param_bg);
    painter.drawRoundedRect(pill_rect, 3.5, 3.5);
    painter.setFont(pill_font);
    painter.setPen(is_type ? type_fg : param_fg);
    painter.drawText(pill_rect, Qt::AlignCenter, p.label);
    painter.restore();

    prev_raw_x = p.raw_anchor_x;
    cum_shift += p.total_advance;
  }

  if (natural_w > prev_raw_x + 0.05) {
    const QRectF tail_clip(base_x_vp + cum_shift + prev_raw_x, y_top_vp,
                           (natural_w - prev_raw_x) + 16.0, line_h + 2.0);
    painter.save();
    painter.setClipRect(tail_clip, Qt::IntersectClip);
    painter.setPen(m_palette.foreground);
    layout.draw(&painter, QPointF(base_x_vp + cum_shift, y_top_vp), {}, tail_clip);
    painter.restore();
  }

  return natural_w + cum_shift;
}

QString EditorViewport::inlay_hint_tooltip_at(QPoint vp_pos) const {
  if (m_buffer == nullptr || m_buffer->line_count() == 0) return {};
  const qreal line_h = m_layoutCache.line_height();
  const qreal doc_y =
      std::max<qreal>(0.0, static_cast<qreal>(vp_pos.y() + verticalScrollBar()->value()) - m_topPaddingPx);
  const size_t vis_row = static_cast<size_t>(std::floor(doc_y / line_h));
  bool is_virt = false;
  const size_t line = visual_row_to_buffer_line(vis_row, &is_virt);
  if (is_virt || line >= m_buffer->line_count()) return {};

  const qreal doc_x =
      static_cast<qreal>(vp_pos.x() + horizontalScrollBar()->value()) - m_leftPaddingPx;
  if (doc_x < 0.0) return {};
  for (const auto& p : compute_line_inlay_pills(line)) {
    if (doc_x >= p.pill_draw_x && doc_x <= (p.pill_draw_x + p.pill_width)) {
      return p.tooltip.isEmpty() ? p.label : p.tooltip;
    }
  }
  return {};
}

bool EditorViewport::viewportEvent(QEvent* event) {
  if (event != nullptr && event->type() == QEvent::ToolTip) {
    auto* help = static_cast<QHelpEvent*>(event);
    const QString tip = inlay_hint_tooltip_at(help->pos());
    if (!tip.isEmpty()) {
      QToolTip::showText(help->globalPos(), tip, viewport());
      return true;
    }
  }
  return QAbstractScrollArea::viewportEvent(event);
}

}  // namespace gridlock::ui::editor
