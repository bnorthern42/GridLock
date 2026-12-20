/**
 * @file EditorViewportSemanticTokens.cpp
 * @brief LSP semantic token modifier styling (`deduced`, `virtual`, `readonly`, `deprecated`,
 *        `usedAsMutableReference`) and inactive `#if 0` / `#ifdef` dimming for `EditorViewport`.
 */

#include "EditorViewport.hpp"

#include "core/managers/ThemeManager.hpp"

#include <QFont>
#include <QPainter>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextLayout>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace gridlock::ui::editor {

void EditorViewport::set_semantic_highlighting_enabled(bool enabled) {
  if (m_semanticHighlightingEnabled == enabled) return;
  m_semanticHighlightingEnabled = enabled;
  m_layoutCache.set_semantic_overlays_enabled(enabled);
  if (viewport()) viewport()->update();
}

QTextCharFormat EditorViewport::build_semantic_token_format(
    const core::LspSemanticToken& token) const {
  const bool isDark = m_palette.background.lightness() < 128;
  const auto pal = core::ThemeManager::semanticTokenPaletteForPolarity(isDark);

  QTextCharFormat fmt;
  using Cat = core::LspSemanticTokenCategory;
  namespace Mod = core::LspSemanticModifier;

  bool hasCategoryColor = true;
  switch (token.category) {
    case Cat::Namespace:
      fmt.setForeground(pal.namespaceColor);
      break;
    case Cat::Type:
    case Cat::Class:
    case Cat::Struct:
    case Cat::Enum:
    case Cat::Interface:
    case Cat::Concept:
      fmt.setForeground(pal.typeColor);
      break;
    case Cat::TypeParameter:
      fmt.setForeground(pal.typeParamColor);
      break;
    case Cat::Function:
    case Cat::Method:
      fmt.setForeground(pal.functionColor);
      break;
    case Cat::Parameter:
      fmt.setForeground(pal.parameterColor);
      break;
    case Cat::Property:
      fmt.setForeground(pal.propertyColor);
      break;
    case Cat::EnumMember:
      fmt.setForeground(pal.enumMemberColor);
      break;
    case Cat::Macro:
      fmt.setForeground(pal.macroColor);
      fmt.setFontWeight(QFont::DemiBold);
      break;
    default:
      hasCategoryColor = false;
      break;
  }

  // Layer modifier overrides cleanly on top of base lexical / semantic category styling:
  if ((token.modifiers & Mod::Readonly) != 0u) {
    if (token.category == Cat::Variable || token.category == Cat::Parameter ||
        token.category == Cat::Property || token.category == Cat::EnumMember || !hasCategoryColor) {
      fmt.setForeground(pal.readonlySymbol);
    }
  }

  if ((token.modifiers & Mod::Virtual) != 0u) {
    fmt.setForeground(pal.virtualMethod);
    fmt.setFontItalic(true);
  }

  if ((token.modifiers & Mod::Deduced) != 0u) {
    fmt.setForeground(pal.deducedType);
    fmt.setFontItalic(true);
  }

  if ((token.modifiers & Mod::Deprecated) != 0u) {
    fmt.setFontStrikeOut(true);
  }

  if ((token.modifiers & Mod::UsedAsMutableReference) != 0u) {
    fmt.setUnderlineStyle(QTextCharFormat::DashUnderline);
    fmt.setUnderlineColor(pal.mutableRefUnderline);
  }

  return fmt;
}

void EditorViewport::apply_semantic_tokens(const QVector<core::LspSemanticToken>& tokens,
                                           bool is_range,
                                           size_t range_start_line,
                                           size_t range_end_line) {
  if (is_range) {
    for (auto it = m_semanticTokensByLine.begin(); it != m_semanticTokensByLine.end();) {
      if (it->first >= range_start_line && it->first <= range_end_line) {
        it = m_semanticTokensByLine.erase(it);
      } else {
        ++it;
      }
    }
    m_layoutCache.clear_semantic_formats_in_range(range_start_line, range_end_line);
  } else {
    m_semanticTokensByLine.clear();
    m_layoutCache.clear_all_semantic_formats();
  }

  const size_t maxLine = (m_buffer != nullptr) ? m_buffer->line_count() : SIZE_MAX;
  std::unordered_set<size_t> touchedLines;
  for (const auto& tok : tokens) {
    if (tok.line < 0 || tok.startCharUtf16 < 0 || tok.lengthUtf16 <= 0) continue;
    const auto zln = static_cast<size_t>(tok.line);
    if (zln >= maxLine) continue;
    m_semanticTokensByLine[zln].push_back(tok);
    touchedLines.insert(zln);
  }

  for (size_t ln : touchedLines) {
    const auto& lineToks = m_semanticTokensByLine[ln];
    QList<QTextLayout::FormatRange> formats;
    formats.reserve(static_cast<qsizetype>(lineToks.size()));
    for (const auto& tok : lineToks) {
      const QTextCharFormat fmt = build_semantic_token_format(tok);
      if (!fmt.properties().isEmpty()) {
        formats.push_back(QTextLayout::FormatRange{tok.startCharUtf16, tok.lengthUtf16, fmt});
      }
    }
    m_layoutCache.set_line_semantic_formats(ln, std::move(formats));
  }

  if (viewport()) viewport()->update();
}

void EditorViewport::clear_semantic_tokens() {
  m_semanticTokensByLine.clear();
  m_layoutCache.clear_all_semantic_formats();
  if (viewport()) viewport()->update();
}

void EditorViewport::reapply_cached_semantic_tokens() {
  if (m_semanticTokensByLine.empty()) return;
  for (const auto& [ln, lineToks] : m_semanticTokensByLine) {
    QList<QTextLayout::FormatRange> formats;
    formats.reserve(static_cast<qsizetype>(lineToks.size()));
    for (const auto& tok : lineToks) {
      const QTextCharFormat fmt = build_semantic_token_format(tok);
      if (!fmt.properties().isEmpty()) {
        formats.push_back(QTextLayout::FormatRange{tok.startCharUtf16, tok.lengthUtf16, fmt});
      }
    }
    m_layoutCache.set_line_semantic_formats(ln, std::move(formats));
  }
}

void EditorViewport::set_inactive_lines(std::unordered_set<size_t> lines) {
  m_layoutCache.set_inactive_lines(std::move(lines));
  if (viewport()) viewport()->update();
}

void EditorViewport::set_inactive_ranges(const QVector<core::LspRange>& ranges) {
  const size_t maxLines = (m_buffer != nullptr) ? m_buffer->line_count() : SIZE_MAX;
  std::unordered_set<size_t> lineSet;
  for (const core::LspRange& r : ranges) {
    if (r.start.line < 0 || r.end.line < r.start.line) continue;
    if (r.start.line == r.end.line && r.start.character == 0 && r.end.character == 0) continue;
    const int lastInc =
        (r.end.line > r.start.line && r.end.character == 0) ? (r.end.line - 1) : r.end.line;
    for (int ln = r.start.line; ln <= lastInc; ++ln) {
      const auto zln = static_cast<size_t>(ln);
      if (zln < maxLines) lineSet.insert(zln);
    }
  }
  set_inactive_lines(std::move(lineSet));
}

void EditorViewport::clear_inactive_lines() {
  m_layoutCache.set_inactive_lines({});
  if (viewport()) viewport()->update();
}

void EditorViewport::shift_semantic_tokens_for_change(
    const core::editor::BufferChangeEvent& event) {
  if (m_semanticTokensByLine.empty() || m_buffer == nullptr) return;
  for (const auto& d : event.deltas) {
    const size_t first_line = d.start_point.line;
    const size_t old_line_count = (d.old_end_point.line - first_line) + 1;
    const size_t new_line_count = (d.new_end_point.line - first_line) + 1;
    const int64_t line_delta =
        static_cast<int64_t>(new_line_count) - static_cast<int64_t>(old_line_count);
    if (line_delta == 0) {
      // Single-line edits clear stale token spans on the edited line until the debounced delta arrives.
      for (size_t ln = first_line; ln < first_line + old_line_count; ++ln) {
        m_semanticTokensByLine.erase(ln);
      }
      continue;
    }

    std::unordered_map<size_t, std::vector<core::LspSemanticToken>> next_map;
    next_map.reserve(m_semanticTokensByLine.size());
    for (auto& [ln, vec] : m_semanticTokensByLine) {
      if (ln < first_line) {
        next_map.emplace(ln, std::move(vec));
      } else if (ln >= first_line + old_line_count) {
        const int64_t shifted = static_cast<int64_t>(ln) + line_delta;
        if (shifted >= 0 && static_cast<size_t>(shifted) < m_buffer->line_count()) {
          for (auto& tok : vec) tok.line = static_cast<int>(shifted);
          next_map.emplace(static_cast<size_t>(shifted), std::move(vec));
        }
      }
    }
    m_semanticTokensByLine = std::move(next_map);
  }
}

void EditorViewport::set_edge_column_config(int column, bool show_line, bool show_shadow,
                                            const QColor& shadow_color) {
  const int clamped = std::clamp(column, 1, 300);
  if (m_edgeColumn == clamped && m_showEdgeColumnLine == show_line &&
      m_showEdgeColumnShadow == show_shadow && m_edgeColumnShadowColor == shadow_color) {
    return;
  }
  m_edgeColumn = clamped;
  m_showEdgeColumnLine = show_line;
  m_showEdgeColumnShadow = show_shadow;
  m_edgeColumnShadowColor = shadow_color;
  if (viewport()) viewport()->update();
}

QColor EditorViewport::effective_edge_column_shadow_color() const noexcept {
  if (m_edgeColumnShadowColor.isValid()) return m_edgeColumnShadowColor;
  const int bg_l = m_palette.background.lightness();
  if (bg_l < 128) return (bg_l < 26) ? QColor(255, 255, 255, 16) : QColor(0, 0, 0, 56);
  return QColor(15, 23, 42, 20);
}

void EditorViewport::paint_edge_column_background(QPainter& painter, const QRect& clip_rect) const {
  if ((!m_showEdgeColumnShadow && !m_showEdgeColumnLine) || m_edgeColumn <= 0) return;
  const qreal char_w = m_layoutCache.space_advance();
  if (char_w <= 0.0) return;
  const int scroll_x = horizontalScrollBar() ? horizontalScrollBar()->value() : 0;
  const qreal edge_x =
      m_leftPaddingPx + static_cast<qreal>(m_edgeColumn) * char_w - static_cast<qreal>(scroll_x);
  const qreal rect_l = static_cast<qreal>(clip_rect.left());
  const qreal rect_r = static_cast<qreal>(clip_rect.right() + 1);
  const qreal rect_t = static_cast<qreal>(clip_rect.top());
  const qreal rect_h = static_cast<qreal>(clip_rect.height());
  if (m_showEdgeColumnShadow && edge_x < rect_r) {
    const qreal band_l = (std::max)(edge_x, rect_l);
    painter.fillRect(QRectF(band_l, rect_t, rect_r - band_l, rect_h),
                     effective_edge_column_shadow_color());
  }
  if (m_showEdgeColumnLine && edge_x >= rect_l - 1.0 && edge_x <= rect_r) {
    QColor line_col = m_palette.foreground;
    line_col.setAlpha(m_palette.background.lightness() < 128 ? 34 : 38);
    painter.fillRect(QRectF(std::floor(edge_x), rect_t, 1.0, rect_h), line_col);
  }
}

}  // namespace gridlock::ui::editor
