/**
 * @file EditorGutter.cpp
 * @brief `QPainter`-rendered editor gutter synchronized with `EditorViewport`, `BufferEngine`,
 *        and `AnchorStore` for 1-based line numbers, breakpoints, and MPI rank execution badges.
 */

#include "EditorGutter.hpp"
#include "../../core/utils/ErrorLog.hpp"

#include "QtAwesome.h"

#include <QEvent>
#include <QFont>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollBar>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <utility>
#include <vector>

namespace gridlock::ui::editor {

namespace {

constexpr int kBreakpointLaneWidthPx = 20;
constexpr int kMinRankLaneWidthPx = 28;
constexpr int kLightbulbLaneWidthPx = 16;
constexpr int kFoldLaneWidthPx = 15;
constexpr int kNumberPaddingPx = 12;

fa::QtAwesome& gutterQtAwesome() {
  static fa::QtAwesome s_qa;
  static const bool s_ok = s_qa.initFontAwesome();
  (void)s_ok;
  return s_qa;
}

[[nodiscard]] int count_base10_digits(size_t value) noexcept {
  int digits = 1;
  for (; value >= 10; value /= 10) ++digits;
  return digits;
}

}  // namespace

EditorGutter::EditorGutter(QWidget* parent) : QWidget(parent) {
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setCursor(Qt::PointingHandCursor);
}

EditorGutter::EditorGutter(EditorViewport* viewport,
                           core::editor::BufferEngine* buffer,
                           QWidget* parent)
    : EditorGutter(parent) {
  attach_to(viewport, buffer);
}

EditorGutter::~EditorGutter() {
  if (m_viewport != nullptr) m_viewport->removeEventFilter(this);
  clear_owned_anchors();
  detach_buffer_listener();
}

void EditorGutter::clear_owned_anchors() {
  if (m_buffer != nullptr) {
    for (const auto id : m_breakpointAnchors) (void)m_buffer->remove_anchor(id);
    for (const auto id : m_logpointAnchors) (void)m_buffer->remove_anchor(id);
    for (const auto& entry : m_rankEntries) (void)m_buffer->remove_anchor(entry.anchor_id);
    for (const auto& bulb : m_codeActionBulbs) (void)m_buffer->remove_anchor(bulb.anchor_id);
  }
  m_breakpointAnchors.clear();
  m_logpointAnchors.clear();
  m_rankEntries.clear();
  m_codeActionBulbs.clear();
}

void EditorGutter::attach_to(EditorViewport* viewport, core::editor::BufferEngine* buffer) {
  if (m_viewport != nullptr) {
    m_viewport->removeEventFilter(this);
    disconnect(m_viewport->verticalScrollBar(), nullptr, this, nullptr);
    disconnect(m_viewport, nullptr, this, nullptr);
  }
  clear_owned_anchors();
  detach_buffer_listener();
  m_viewport = viewport;
  m_buffer = buffer;

  if (m_viewport != nullptr) {
    if (parentWidget() == nullptr) {
      setParent(m_viewport);
      connect(m_viewport, &QObject::destroyed, this, [this]() {
        setParent(nullptr);
        m_viewport = nullptr;
      });
    }
    setFont(m_viewport->font());
    m_viewport->installEventFilter(this);
    connect(m_viewport->verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this](int) { update(); });
    setVisible(true);
  }
  if (m_buffer != nullptr) {
    m_listenerId = m_buffer->add_change_listener(
        [this](const core::editor::BufferChangeEvent& ev) { handle_buffer_change(ev); });
  }
  sync_geometry_and_margins();
  update();
}

void EditorGutter::set_palette_colors(const EditorGutterPalette& palette) {
  m_palette = palette;
  update();
}

bool EditorGutter::toggle_breakpoint(size_t line) {
  if (m_buffer == nullptr || line >= m_buffer->line_count()) {
    return false;
  }

  bool removed_any = false;
  for (auto it = m_breakpointAnchors.begin(); it != m_breakpointAnchors.end();) {
    const auto off = m_buffer->anchor_offset(*it);
    if (!off.has_value()) {
      it = m_breakpointAnchors.erase(it);
      continue;
    }
    if (m_buffer->offset_to_point(*off).line == line) {
      (void)m_buffer->remove_anchor(*it);
      it = m_breakpointAnchors.erase(it);
      removed_any = true;
    } else {
      ++it;
    }
  }

  if (removed_any) {
    emit breakpointToggled(line, false);
    update();
    return false;
  }

  const size_t line_start = m_buffer->line_range(line).start_byte;
  const auto id = m_buffer->create_anchor(
      line_start, core::editor::Gravity::Right, core::editor::AnchorCategory::Breakpoint);
  m_breakpointAnchors.push_back(id);
  emit breakpointToggled(line, true);
  update();
  return true;
}

bool EditorGutter::has_breakpoint(size_t line) const {
  if (m_buffer == nullptr) return false;
  for (const auto id : m_breakpointAnchors) {
    const auto off = m_buffer->anchor_offset(id);
    if (off.has_value() && m_buffer->offset_to_point(*off).line == line) {
      return true;
    }
  }
  return false;
}

std::vector<size_t> EditorGutter::breakpoint_lines() const {
  std::vector<size_t> lines;
  if (m_buffer == nullptr) return lines;
  lines.reserve(m_breakpointAnchors.size());
  for (const auto id : m_breakpointAnchors) {
    const auto off = m_buffer->anchor_offset(id);
    if (off.has_value()) {
      lines.push_back(m_buffer->offset_to_point(*off).line);
    }
  }
  std::sort(lines.begin(), lines.end());
  lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
  return lines;
}

void EditorGutter::clear_breakpoints() {
  if (m_buffer != nullptr) {
    for (const auto id : m_breakpointAnchors) {
      (void)m_buffer->remove_anchor(id);
    }
  }
  m_breakpointAnchors.clear();
  update();
}

void EditorGutter::set_logpoint_lines(std::vector<size_t> lines) {
  if (m_buffer != nullptr) {
    for (const auto id : m_logpointAnchors) {
      (void)m_buffer->remove_anchor(id);
    }
  }
  m_logpointAnchors.clear();
  if (m_buffer != nullptr && m_buffer->line_count() > 0) {
    m_logpointAnchors.reserve(lines.size());
    for (const size_t ln : lines) {
      if (ln >= m_buffer->line_count()) continue;
      const size_t start_byte = m_buffer->line_range(ln).start_byte;
      m_logpointAnchors.push_back(m_buffer->create_anchor(
          start_byte, core::editor::Gravity::Right, core::editor::AnchorCategory::Breakpoint, 1));
    }
  }
  update();
}

std::vector<size_t> EditorGutter::logpoint_lines() const {
  std::vector<size_t> out;
  if (m_buffer == nullptr) return out;
  out.reserve(m_logpointAnchors.size());
  for (const auto id : m_logpointAnchors) {
    if (const auto off = m_buffer->anchor_offset(id); off.has_value()) {
      out.push_back(m_buffer->offset_to_point(*off).line);
    }
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

void EditorGutter::set_rank_locations(std::vector<RankLocation> ranks) {
  if (m_buffer != nullptr) {
    for (const auto& entry : m_rankEntries) {
      (void)m_buffer->remove_anchor(entry.anchor_id);
    }
  }
  m_rankEntries.clear();

  if (m_buffer != nullptr && m_buffer->line_count() > 0) {
    bool hasExplicitActive = false;
    for (const auto& r : ranks) {
      if (r.is_active_rank) {
        hasExplicitActive = true;
        break;
      }
    }
    bool unfoldedAny = false;
    m_rankEntries.reserve(ranks.size());
    for (size_t idx = 0; idx < ranks.size(); ++idx) {
      const auto& r = ranks[idx];
      const size_t clamped_line = (std::min)(r.line, m_buffer->line_count() - 1);
      if ((r.is_active_rank || (!hasExplicitActive && idx == 0)) &&
          m_buffer->unfold_line(clamped_line)) {
        unfoldedAny = true;
      }
      const size_t start_byte = m_buffer->line_range(clamped_line).start_byte;
      const auto id = m_buffer->create_anchor(
          start_byte, core::editor::Gravity::Right, core::editor::AnchorCategory::RankPC,
          static_cast<uint64_t>(r.rank_id));
      m_rankEntries.push_back(TrackedRank{r.rank_id, r.is_active_rank, id});
    }
    if (unfoldedAny && m_viewport != nullptr) {
      m_viewport->refresh_virtual_layout();
    }
  }

  sync_geometry_and_margins();
  update();
}

void EditorGutter::clear_rank_locations() { set_rank_locations({}); }

std::vector<RankLocation> EditorGutter::rank_locations() const {
  std::vector<RankLocation> out;
  if (m_buffer == nullptr) return out;
  out.reserve(m_rankEntries.size());
  for (const auto& entry : m_rankEntries) {
    const auto off = m_buffer->anchor_offset(entry.anchor_id);
    if (off.has_value()) {
      out.push_back(
          RankLocation{entry.rank_id, m_buffer->offset_to_point(*off).line, entry.is_active_rank});
    }
  }
  return out;
}

void EditorGutter::set_code_action_lines(std::vector<CodeActionBulbLine> bulbs) {
  if (m_buffer != nullptr) {
    for (const auto& bulb : m_codeActionBulbs) {
      (void)m_buffer->remove_anchor(bulb.anchor_id);
    }
  }
  m_codeActionBulbs.clear();
  if (m_buffer != nullptr && m_buffer->line_count() > 0 && !bulbs.empty()) {
    std::map<size_t, bool> deduped;
    for (const auto& b : bulbs) {
      if (b.line >= m_buffer->line_count()) continue;
      deduped[b.line] = deduped[b.line] || b.is_preferred;
    }
    m_codeActionBulbs.reserve(deduped.size());
    for (const auto& [ln, preferred] : deduped) {
      const size_t start_byte = m_buffer->line_range(ln).start_byte;
      const auto id = m_buffer->create_anchor(
          start_byte, core::editor::Gravity::Right, core::editor::AnchorCategory::Diagnostic,
          preferred ? 1u : 0u);
      m_codeActionBulbs.push_back(TrackedBulb{id, preferred});
    }
  }
  sync_geometry_and_margins();
  update();
}

void EditorGutter::clear_code_action_lines() { set_code_action_lines({}); }

bool EditorGutter::has_code_action_bulb(size_t line, bool* is_preferred_out) const {
  if (m_buffer == nullptr) return false;
  bool found = false;
  bool preferred = false;
  for (const auto& bulb : m_codeActionBulbs) {
    const auto off = m_buffer->anchor_offset(bulb.anchor_id);
    if (off.has_value() && m_buffer->offset_to_point(*off).line == line) {
      found = true;
      preferred = preferred || bulb.is_preferred;
    }
  }
  if (found && is_preferred_out != nullptr) *is_preferred_out = preferred;
  return found;
}

std::vector<CodeActionBulbLine> EditorGutter::code_action_lines() const {
  std::vector<CodeActionBulbLine> out;
  if (m_buffer == nullptr) return out;
  std::map<size_t, bool> by_line;
  for (const auto& bulb : m_codeActionBulbs) {
    if (const auto off = m_buffer->anchor_offset(bulb.anchor_id); off.has_value()) {
      const size_t ln = m_buffer->offset_to_point(*off).line;
      by_line[ln] = by_line[ln] || bulb.is_preferred;
    }
  }
  out.reserve(by_line.size());
  for (const auto& [ln, pref] : by_line) out.push_back(CodeActionBulbLine{ln, pref});
  return out;
}

QPoint EditorGutter::lightbulb_click_point(size_t line) const {
  const size_t vis_row =
      (m_viewport != nullptr) ? m_viewport->buffer_line_to_visual_row(line)
                              : ((m_buffer != nullptr) ? m_buffer->buffer_line_to_visual_row(line) : line);
  const qreal y = top_padding_px() + (static_cast<qreal>(vis_row) + 0.5) * line_height_px() -
                  static_cast<qreal>(scroll_y_px());
  const int bulb_left = kBreakpointLaneWidthPx + compute_rank_lane_width();
  return QPoint(bulb_left + (kLightbulbLaneWidthPx / 2), static_cast<int>(std::round(y)));
}

QPoint EditorGutter::breakpoint_click_point(size_t line) const {
  const size_t vis_row = (m_viewport != nullptr)
                             ? m_viewport->buffer_line_to_visual_row(line)
                             : ((m_buffer != nullptr) ? m_buffer->buffer_line_to_visual_row(line) : line);
  const qreal y = top_padding_px() + (static_cast<qreal>(vis_row) + 0.5) * line_height_px() -
                  static_cast<qreal>(scroll_y_px());
  return QPoint(kBreakpointLaneWidthPx / 2, static_cast<int>(std::round(y)));
}

QPoint EditorGutter::fold_click_point(size_t line) const {
  const size_t vis_row = (m_viewport != nullptr)
                             ? m_viewport->buffer_line_to_visual_row(line)
                             : ((m_buffer != nullptr) ? m_buffer->buffer_line_to_visual_row(line) : line);
  const qreal y = top_padding_px() + (static_cast<qreal>(vis_row) + 0.5) * line_height_px() -
                  static_cast<qreal>(scroll_y_px());
  const int fold_w = (std::max)(kFoldLaneWidthPx, compute_fold_lane_width());
  return QPoint((std::max)(4, width() - (fold_w / 2) - 2), static_cast<int>(std::round(y)));
}

void EditorGutter::refresh_folds() {
  if (compute_gutter_width() != m_cachedWidth) {
    sync_geometry_and_margins();
  }
  update();
}

QSize EditorGutter::sizeHint() const { return QSize(compute_gutter_width(), 100); }

bool EditorGutter::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_viewport && event != nullptr) {
    if (event->type() == QEvent::Resize) {
      sync_geometry_and_margins();
    } else if (event->type() == QEvent::FontChange) {
      setFont(m_viewport->font());
      sync_geometry_and_margins();
      update();
    }
  }
  return QWidget::eventFilter(watched, event);
}

void EditorGutter::paintEvent(QPaintEvent* event) {
  QPainter painter(this);
  painter.setClipRect(event->rect());
  painter.fillRect(event->rect(), m_palette.background);

  if (m_buffer != nullptr && m_buffer->line_count() > 0) {
    const qreal line_h = line_height_px();
    const qreal top_pad = top_padding_px();
    const int scroll_y = scroll_y_px();
    const size_t total_lines = m_buffer->line_count();

    const qreal paint_top =
        std::max<qreal>(0.0, static_cast<qreal>(event->rect().top() + scroll_y) - top_pad);
    const qreal paint_bot =
        std::max<qreal>(0.0, static_cast<qreal>(event->rect().bottom() + scroll_y) - top_pad);
    const size_t first_vis_row = static_cast<size_t>(std::floor(paint_top / line_h));
    const size_t last_vis_row = static_cast<size_t>(std::floor(paint_bot / line_h));
    const size_t first_line =
        (std::min)(m_buffer->visual_row_to_buffer_line(first_vis_row), total_lines - 1);
    const size_t last_line =
        (std::min)(m_buffer->visual_row_to_buffer_line(last_vis_row), total_lines - 1);

    const std::vector<size_t> bp_lines = breakpoint_lines();
    const std::vector<size_t> lp_lines = logpoint_lines();
    std::vector<size_t> active_lines;
    const auto& active_sels =
        (m_viewport != nullptr) ? m_viewport->active_selections() : m_buffer->selections();
    for (const auto& sel : active_sels.ranges()) {
      active_lines.push_back(m_buffer->offset_to_point(sel.active_byte).line);
    }

    struct RankGroup {
      size_t count = 0;
      int lead_rank = 0;
      bool any_active = false;
    };
    std::map<size_t, RankGroup> rank_groups;
    for (const auto& loc : rank_locations()) {
      if (loc.is_active_rank) active_lines.push_back(loc.line);
      auto& g = rank_groups[loc.line];
      if (g.count == 0 || (loc.is_active_rank && !g.any_active)) {
        g.lead_rank = loc.rank_id;
      }
      ++g.count;
      g.any_active = g.any_active || loc.is_active_rank;
    }
    std::sort(active_lines.begin(), active_lines.end());

    const int rank_lane_w = compute_rank_lane_width();
    const int bulb_lane_w = compute_lightbulb_lane_width();
    const int fold_lane_w = compute_fold_lane_width();
    const qreal bulb_left = static_cast<qreal>(kBreakpointLaneWidthPx + rank_lane_w);
    const qreal num_left = bulb_left + static_cast<qreal>(bulb_lane_w);
    const qreal num_w = std::max<qreal>(
        8.0, static_cast<qreal>(width()) - num_left - static_cast<qreal>(fold_lane_w) - 6.0);
    std::map<size_t, bool> bulb_by_line;
    for (const auto& b : code_action_lines()) bulb_by_line[b.line] = b.is_preferred;

    const QFont pill_font = rank_pill_font();
    const qreal pill_h = std::min<qreal>(
        std::max<qreal>(10.0, line_h - 2.0),
        std::max<qreal>(12.0, std::ceil(QFontMetricsF(pill_font).height()) + 2.0));

    for (size_t ln = first_line; ln <= last_line; ++ln) {
      if (m_buffer->is_line_hidden(ln)) continue;
      const size_t vis_row = m_buffer->buffer_line_to_visual_row(ln);
      const qreal y = top_pad + static_cast<qreal>(vis_row) * line_h - static_cast<qreal>(scroll_y);
      const bool is_active = std::binary_search(active_lines.begin(), active_lines.end(), ln);
      if (is_active) {
        painter.fillRect(QRectF(0.0, y, static_cast<qreal>(width() - 1), line_h),
                         m_palette.active_line_bg);
      }

      if (std::binary_search(lp_lines.begin(), lp_lines.end(), ln)) {
        // Distinct hollow diamond badge for non-stopping logpoints/tracepoints.
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        const qreal r = std::clamp<qreal>((line_h - 6.0) * 0.5, 3.5, 5.5);
        const qreal cx = kBreakpointLaneWidthPx * 0.5;
        const qreal cy = y + line_h * 0.5;
        QPolygonF diamond;
        diamond << QPointF(cx, cy - r) << QPointF(cx + r, cy)
                << QPointF(cx, cy + r) << QPointF(cx - r, cy);
        painter.setPen(QPen(m_palette.breakpoint_fill, 1.6));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolygon(diamond);
        painter.restore();
      } else if (std::binary_search(bp_lines.begin(), bp_lines.end(), ln)) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_palette.breakpoint_fill);
        const qreal d = std::clamp<qreal>(line_h - 6.0, 6.0, 10.0);
        painter.drawEllipse(QPointF(kBreakpointLaneWidthPx * 0.5, y + line_h * 0.5), d * 0.5,
                            d * 0.5);
        painter.restore();
      }

      const auto rg_it = rank_groups.find(ln);
      if (rg_it != rank_groups.end()) {
        const auto& g = rg_it->second;
        const QString badge = (g.count == 1)
                                  ? QStringLiteral("R%1").arg(g.lead_rank)
                                  : QStringLiteral("R%1+%2").arg(g.lead_rank).arg(g.count - 1);
        const QRectF pill_rect(kBreakpointLaneWidthPx + 1.0,
                               y + std::max<qreal>(1.0, (line_h - pill_h) * 0.5),
                               rank_lane_w - 4.0, pill_h);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(g.any_active ? m_palette.active_rank_bg : m_palette.inactive_rank_bg);
        painter.drawRoundedRect(pill_rect, 3.0, 3.0);
        painter.setFont(pill_font);
        painter.setPen(g.any_active ? m_palette.active_rank_fg : m_palette.inactive_rank_fg);
        painter.drawText(pill_rect, Qt::AlignCenter, badge);
        painter.restore();
      }

      if (const auto bit = bulb_by_line.find(ln); bit != bulb_by_line.end() && bulb_lane_w > 0) {
        painter.save();
        const bool preferred = bit->second;
        const int glyph_px = std::clamp(static_cast<int>(std::round(line_h * 0.68)), 10, 14);
        QFont fa_font =
            gutterQtAwesome().font(preferred ? fa::fa_solid : fa::fa_regular, glyph_px);
        fa_font.setPixelSize(glyph_px);
        painter.setFont(fa_font);
        painter.setPen(preferred ? m_palette.preferred_lightbulb_fg : m_palette.lightbulb_fg);
        const char32_t bulb_cp = static_cast<char32_t>(fa::fa_lightbulb);
        painter.drawText(QRectF(bulb_left, y, static_cast<qreal>(bulb_lane_w), line_h),
                         Qt::AlignCenter, QString::fromUcs4(&bulb_cp, 1));
        painter.restore();
      }

      painter.setFont(font());
      painter.setPen(is_active ? m_palette.active_line_fg : m_palette.line_number_fg);
      painter.drawText(QRectF(num_left, y, num_w, line_h), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(ln + 1));

      if (fold_lane_w > 0 && m_buffer->fold_tree().has_fold_at(ln)) {
        painter.save();
        const bool collapsed = m_buffer->fold_tree().is_collapsed(ln);
        const int glyph_px = std::clamp(static_cast<int>(std::round(line_h * 0.56)), 9, 12);
        QFont fa_font = gutterQtAwesome().font(fa::fa_solid, glyph_px);
        fa_font.setPixelSize(glyph_px);
        painter.setFont(fa_font);
        painter.setPen((collapsed || is_active) ? m_palette.fold_chevron_active_fg
                                                : m_palette.fold_chevron_fg);
        const char32_t chev_cp =
            static_cast<char32_t>(collapsed ? fa::fa_chevron_right : fa::fa_chevron_down);
        painter.drawText(QRectF(static_cast<qreal>(width() - fold_lane_w - 2), y,
                                static_cast<qreal>(fold_lane_w), line_h),
                         Qt::AlignCenter, QString::fromUcs4(&chev_cp, 1));
        painter.restore();
      }
    }
  }

  painter.setPen(m_palette.border);
  painter.drawLine(width() - 1, event->rect().top(), width() - 1, event->rect().bottom());
}

void EditorGutter::mousePressEvent(QMouseEvent* event) {
  if (m_buffer != nullptr && event->button() == Qt::LeftButton) {
    const qreal doc_y =
        std::max<qreal>(0.0, event->position().y() + static_cast<qreal>(scroll_y_px()) - top_padding_px());
    const size_t vis_row = static_cast<size_t>(std::floor(doc_y / line_height_px()));
    bool is_virtual = false;
    const size_t line = m_buffer->visual_row_to_buffer_line(vis_row, &is_virtual);
    if (!is_virtual && line < m_buffer->line_count()) {
      const int fold_w = compute_fold_lane_width();
      if (fold_w > 0 &&
          event->position().x() >= static_cast<qreal>(width() - fold_w - 3) &&
          m_buffer->fold_tree().has_fold_at(line)) {
        if (m_buffer->fold_tree().toggle_fold_at(line, false).has_value()) {
          const size_t caret_ln =
              m_buffer->offset_to_point(m_buffer->selections().primary().active_byte).line;
          if (m_buffer->is_line_hidden(caret_ln)) {
            const size_t hdr = m_buffer->fold_tree().visible_header_for_line(caret_ln);
            m_buffer->set_cursor(m_buffer->line_range(hdr).start_byte);
          }
          if (m_viewport != nullptr) m_viewport->refresh_virtual_layout();
          update();
          emit foldToggled(line, m_buffer->fold_tree().is_collapsed(line));
        }
        event->accept();
        return;
      }
      const int bulb_w = compute_lightbulb_lane_width();
      const int bulb_left = kBreakpointLaneWidthPx + compute_rank_lane_width();
      if (bulb_w > 0 && event->position().x() >= static_cast<qreal>(bulb_left) &&
          event->position().x() < static_cast<qreal>(bulb_left + bulb_w)) {
        if (has_code_action_bulb(line)) {
          emit codeActionBulbClicked(line, event->globalPosition().toPoint());
          event->accept();
          return;
        }
        glLogTrace("ui", QStringLiteral("EditorGutter lightbulb lane click found no bulb at line"),
                   QStringLiteral("line=%1").arg(static_cast<qulonglong>(line) + 1));
      }
      if (event->position().x() <= static_cast<qreal>(kBreakpointLaneWidthPx + 2)) {
        (void)toggle_breakpoint(line);
        event->accept();
        return;
      }
    }
  }
  QWidget::mousePressEvent(event);
}

void EditorGutter::mouseReleaseEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) {
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

void EditorGutter::detach_buffer_listener() {
  if (m_buffer != nullptr && m_listenerId != 0) {
    (void)m_buffer->remove_change_listener(m_listenerId);
    m_listenerId = 0;
  }
}

void EditorGutter::handle_buffer_change(const core::editor::BufferChangeEvent&) {
  if (compute_gutter_width() != m_cachedWidth) sync_geometry_and_margins();
  update();
}

QFont EditorGutter::rank_pill_font() const {
  QFont pill_font = font();
  pill_font.setBold(true);
  if (font().pointSizeF() > 0.0) {
    pill_font.setPointSizeF(std::max<qreal>(7.0, font().pointSizeF() * 0.8));
  } else if (font().pixelSize() > 0) {
    pill_font.setPixelSize(std::max(8, static_cast<int>(std::round(font().pixelSize() * 0.8))));
  }
  return pill_font;
}

int EditorGutter::compute_rank_lane_width() const {
  if (m_rankEntries.empty()) return 0;
  std::map<size_t, std::pair<int, int>> groups;
  for (const auto& loc : rank_locations()) {
    auto [it, inserted] = groups.try_emplace(loc.line, std::make_pair(loc.rank_id, 1));
    if (!inserted) {
      it->second.first = std::min(it->second.first, loc.rank_id);
      ++it->second.second;
    }
  }
  const QFontMetricsF fm(rank_pill_font());
  qreal max_w = 0.0;
  for (const auto& [ln, st] : groups) {
    const QString badge = (st.second == 1)
                              ? QStringLiteral("R%1").arg(st.first)
                              : QStringLiteral("R%1+%2").arg(st.first).arg(st.second - 1);
    max_w = std::max(max_w, fm.horizontalAdvance(badge));
  }
  return std::max(kMinRankLaneWidthPx, static_cast<int>(std::ceil(max_w)) + 10);
}

int EditorGutter::compute_lightbulb_lane_width() const noexcept {
  return m_codeActionBulbs.empty() ? 0 : kLightbulbLaneWidthPx;
}

int EditorGutter::compute_fold_lane_width() const noexcept {
  return (m_buffer != nullptr && !m_buffer->fold_tree().empty()) ? kFoldLaneWidthPx : 0;
}

int EditorGutter::compute_gutter_width() const {
  const size_t lines = (m_buffer != nullptr) ? std::max<size_t>(1, m_buffer->line_count()) : 1;
  const int digits = count_base10_digits(lines);
  const qreal digit_adv = std::max<qreal>(7.0, std::ceil(QFontMetricsF(font()).horizontalAdvance(QLatin1Char('9'))));
  const int rank_w = compute_rank_lane_width();
  const int bulb_w = compute_lightbulb_lane_width();
  const int fold_w = compute_fold_lane_width();
  return kBreakpointLaneWidthPx + rank_w + bulb_w + digits * static_cast<int>(digit_adv) +
         fold_w + kNumberPaddingPx;
}

void EditorGutter::sync_geometry_and_margins() {
  m_cachedWidth = sizeHint().width();
  updateGeometry();
  if (m_viewport != nullptr) {
    m_viewport->set_left_gutter_margin(m_cachedWidth);
    const QRect cr = m_viewport->contentsRect();
    const int vp_h = (m_viewport->viewport() != nullptr) ? m_viewport->viewport()->height() : cr.height();
    setGeometry(cr.left(), cr.top(), m_cachedWidth, (std::max)(1, vp_h));
  }
}

qreal EditorGutter::line_height_px() const {
  return (m_viewport != nullptr) ? m_viewport->layout_cache().line_height()
                                 : std::max<qreal>(1.0, std::ceil(QFontMetricsF(font()).height()));
}

qreal EditorGutter::top_padding_px() const {
  return (m_viewport != nullptr) ? m_viewport->top_padding_px() : 4.0;
}

int EditorGutter::scroll_y_px() const {
  return (m_viewport != nullptr && m_viewport->verticalScrollBar() != nullptr)
             ? m_viewport->verticalScrollBar()->value()
             : 0;
}

}  // namespace gridlock::ui::editor
