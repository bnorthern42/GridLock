/**
 * @file EditorViewportSemanticTokens.cpp
 * @brief LSP semantic token modifier styling (`deduced`, `virtual`, `readonly`, `deprecated`,
 *        `usedAsMutableReference`) and inactive `#if 0` / `#ifdef` dimming for `EditorViewport`.
 */

#include "EditorViewport.hpp"

#include "core/managers/ThemeManager.hpp"

#include <QFont>
#include <QFontMetricsF>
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

void EditorViewport::set_prefer_lsp_semantic(bool prefer) {
  if (m_preferLspSemantic == prefer) return;
  m_preferLspSemantic = prefer;
  m_layoutCache.set_prefer_lsp_semantic(prefer);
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

void EditorViewport::set_edge_column_config(int column, bool show_line, const QColor& line_color) {
  const int clamped = std::clamp(column, 1, 300);
  if (m_edgeColumn == clamped && m_showEdgeColumnLine == show_line &&
      m_edgeColumnLineColor == line_color) {
    return;
  }
  m_edgeColumn = clamped;
  m_showEdgeColumnLine = show_line;
  m_edgeColumnLineColor = line_color;
  if (viewport()) viewport()->update();
}

QColor EditorViewport::effective_edge_column_line_color() const noexcept {
  if (m_edgeColumnLineColor.isValid()) return m_edgeColumnLineColor;
  QColor line_col = m_palette.foreground;
  line_col.setAlpha(m_palette.background.lightness() < 128 ? 38 : 42);
  return line_col;
}

qreal EditorViewport::edge_column_x() const noexcept {
  if (m_edgeColumn <= 0) return -1.0;
  const qreal char_w = QFontMetricsF(font()).horizontalAdvance(QLatin1Char('0'));
  const qreal advance = (char_w > 0.0) ? char_w : m_layoutCache.space_advance();
  if (advance <= 0.0) return -1.0;
  const int scroll_x = horizontalScrollBar() ? horizontalScrollBar()->value() : 0;
  return m_leftPaddingPx + static_cast<qreal>(m_edgeColumn) * advance - static_cast<qreal>(scroll_x);
}

void EditorViewport::paint_edge_column_background(QPainter& painter, const QRect& clip_rect) const {
  if (!m_showEdgeColumnLine || m_edgeColumn <= 0) return;
  const qreal edge_x = edge_column_x();
  if (edge_x < 0.0) return;
  const int x_px = qRound(edge_x);
  if (x_px < clip_rect.left() || x_px > clip_rect.right()) return;
  painter.fillRect(QRect(x_px, clip_rect.top(), 1, clip_rect.height()),
                   effective_edge_column_line_color());
}

std::vector<EditorViewport::RainbowBracketSpan> EditorViewport::classify_rainbow_brackets(
    const std::vector<std::string>& lines) {
  std::vector<RainbowBracketSpan> out;
  std::vector<char> stack;
  stack.reserve(32);
  bool in_block_comment = false;

  auto matching_open = [](char close_ch) noexcept -> char {
    if (close_ch == ')') return '(';
    if (close_ch == ']') return '[';
    if (close_ch == '}') return '{';
    return '\0';
  };

  for (size_t ln = 0; ln < lines.size(); ++ln) {
    const std::string_view line = lines[ln];
    const size_t n = line.size();
    bool in_str = false;
    char str_quote = '\0';
    for (size_t i = 0; i < n; ++i) {
      const char c = line[i];
      if (in_block_comment) {
        if (c == '*' && i + 1 < n && line[i + 1] == '/') {
          in_block_comment = false;
          ++i;
        }
        continue;
      }
      if (in_str) {
        if (c == '\\' && i + 1 < n) {
          ++i;
          continue;
        }
        if (c == str_quote) in_str = false;
        continue;
      }
      if (c == '/' && i + 1 < n) {
        if (line[i + 1] == '/') break;
        if (line[i + 1] == '*') {
          in_block_comment = true;
          ++i;
          continue;
        }
      }
      if (c == '"' || c == '\'') {
        in_str = true;
        str_quote = c;
        continue;
      }
      if (c == '(' || c == '[' || c == '{') {
        const int depth = static_cast<int>(stack.size());
        stack.push_back(c);
        out.push_back(RainbowBracketSpan{ln, i, depth, false});
      } else if (c == ')' || c == ']' || c == '}') {
        const char expected = matching_open(c);
        if (!stack.empty() && stack.back() == expected) {
          stack.pop_back();
          out.push_back(RainbowBracketSpan{ln, i, static_cast<int>(stack.size()), false});
        } else {
          out.push_back(RainbowBracketSpan{ln, i, 0, true});
        }
      }
    }
  }
  return out;
}

QColor EditorViewport::rainbow_bracket_color(int depth,
                                             bool unmatched,
                                             const EditorViewportPalette& palette) {
  const bool is_dark = palette.background.lightness() < 128;
  if (unmatched) {
    if (palette.virt_error_fg.isValid()) return palette.virt_error_fg;
    return QColor(is_dark ? QStringLiteral("#f87171") : QStringLiteral("#dc2626"));
  }
  static constexpr const char* kDarkColors[6] = {
      "#facc15", "#c084fc", "#38bdf8", "#4ade80", "#fb923c", "#f472b6",
  };
  static constexpr const char* kLightColors[6] = {
      "#b45309", "#7e22ce", "#0369a1", "#15803d", "#c2410c", "#be185d",
  };
  const int idx = ((depth % 6) + 6) % 6;
  return QColor(QLatin1String(is_dark ? kDarkColors[idx] : kLightColors[idx]));
}

std::vector<EditorViewport::WhitespaceMarker> EditorViewport::classify_line_whitespace(
    std::string_view utf8) {
  std::vector<WhitespaceMarker> out;
  size_t last_non_ws = 0;
  bool has_non_ws = false;
  for (size_t i = 0; i < utf8.size(); ++i) {
    if (utf8[i] != ' ' && utf8[i] != '\t' && utf8[i] != '\r') {
      last_non_ws = i;
      has_non_ws = true;
    }
  }
  for (size_t i = 0; i < utf8.size(); ++i) {
    if (utf8[i] == ' ' || utf8[i] == '\t') {
      const bool trailing = !has_non_ws || i > last_non_ws;
      out.push_back(WhitespaceMarker{
          i, utf8[i] == '\t' ? WhitespaceKind::Tab : WhitespaceKind::Space, trailing});
    }
  }
  return out;
}

void EditorViewport::set_rainbow_brackets_enabled(bool enabled) {
  if (m_rainbowBracketsEnabled == enabled) return;
  m_rainbowBracketsEnabled = enabled;
  m_layoutCache.set_rainbow_brackets_enabled(enabled);
  if (enabled) {
    refresh_rainbow_brackets();
  } else {
    m_layoutCache.clear_all_rainbow_formats();
  }
  if (viewport()) viewport()->update();
}

void EditorViewport::set_show_whitespace(bool enabled) {
  if (m_showWhitespace == enabled) return;
  m_showWhitespace = enabled;
  if (viewport()) viewport()->update();
}

void EditorViewport::refresh_rainbow_brackets() {
  m_layoutCache.clear_all_rainbow_formats();
  if (!m_rainbowBracketsEnabled || m_buffer == nullptr || m_buffer->line_count() == 0) return;
  constexpr size_t kMaxRainbowBytes = 2 * 1024 * 1024;
  if (m_buffer->byte_length() > kMaxRainbowBytes) return;

  const size_t line_cnt = m_buffer->line_count();
  std::vector<std::string> lines;
  lines.reserve(line_cnt);
  for (size_t ln = 0; ln < line_cnt; ++ln) {
    lines.push_back(m_buffer->line_text(ln));
  }
  const auto spans = classify_rainbow_brackets(lines);
  if (spans.empty()) return;

  std::unordered_map<size_t, QList<QTextLayout::FormatRange>> by_line;
  for (const auto& sp : spans) {
    const std::string_view lsv = lines[sp.line];
    int u16_col = 0;
    size_t pos = 0;
    while (pos < lsv.size() && pos < sp.byte_col) {
      size_t next = 0;
      const uint32_t cp = core::editor::utf8::decode_next(lsv, pos, &next);
      if (next > sp.byte_col) break;
      u16_col += (cp >= 0x10000u) ? 2 : 1;
      pos = next;
    }
    QTextCharFormat fmt;
    const QColor col = rainbow_bracket_color(sp.depth, sp.unmatched, m_palette);
    fmt.setForeground(col);
    if (sp.unmatched) {
      fmt.setFontWeight(QFont::Bold);
      QColor bg = col;
      bg.setAlpha(48);
      fmt.setBackground(bg);
    }
    by_line[sp.line].push_back(QTextLayout::FormatRange{u16_col, 1, fmt});
  }
  for (auto& [ln, fmts] : by_line) {
    m_layoutCache.set_line_rainbow_formats(ln, std::move(fmts));
  }
}

void EditorViewport::paint_line_whitespace(QPainter& painter,
                                           size_t line,
                                           QTextLayout& layout,
                                           qreal base_x_vp,
                                           qreal y_top_vp,
                                           qreal line_h) const {
  if (!m_showWhitespace || m_buffer == nullptr || line >= m_buffer->line_count() ||
      layout.lineCount() == 0) {
    return;
  }
  const std::string utf8 = m_buffer->line_text(line);
  const auto markers = classify_line_whitespace(utf8);
  if (markers.empty()) return;

  const bool is_dark = m_palette.background.lightness() < 128;
  QColor normal_col = m_palette.virtual_text_fg.isValid() ? m_palette.virtual_text_fg : m_palette.foreground;
  normal_col.setAlpha(is_dark ? 110 : 120);
  QColor trailing_col = m_palette.virt_warning_fg.isValid() ? m_palette.virt_warning_fg : normal_col;
  trailing_col.setAlpha(is_dark ? 165 : 175);

  const qreal space_w = std::max<qreal>(4.0, m_layoutCache.space_advance());
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);

  for (const auto& m : markers) {
    qreal x0_doc = 0.0;
    qreal x1_doc = 0.0;
    qreal sub_y = y_top_vp;
    if (m_wordWrapEnabled) {
      const auto p0 = m_layoutCache.utf8_byte_to_visual_pos(line, m.byte_col);
      const auto p1 = m_layoutCache.utf8_byte_to_visual_pos(line, m.byte_col + 1);
      x0_doc = p0.x;
      x1_doc = (p1.sub_line == p0.sub_line && p1.x > p0.x) ? p1.x : (p0.x + space_w);
      sub_y = y_top_vp + static_cast<qreal>(p0.sub_line) * line_h;
    } else {
      x0_doc = byte_to_visual_x(line, m.byte_col);
      const qreal next_x = byte_to_visual_x(line, m.byte_col + 1);
      x1_doc = (next_x > x0_doc) ? next_x : (x0_doc + space_w);
    }

    const qreal x0 = base_x_vp + x0_doc;
    const qreal x1 = base_x_vp + x1_doc;
    const qreal y_mid = sub_y + line_h * 0.52;
    const QColor col = m.trailing ? trailing_col : normal_col;

    if (m.kind == WhitespaceKind::Space) {
      const qreal cx = (x0 + x1) * 0.5;
      painter.setPen(Qt::NoPen);
      painter.setBrush(col);
      painter.drawEllipse(QPointF(cx, y_mid), 1.15, 1.15);
    } else {
      const qreal pad = std::min<qreal>(2.5, (x1 - x0) * 0.18);
      const qreal lx = x0 + pad;
      const qreal rx = (std::max)(lx + 3.0, x1 - pad);
      const qreal head = std::min<qreal>(3.0, (rx - lx) * 0.35);
      painter.setPen(QPen(col, 1.1));
      painter.setBrush(Qt::NoBrush);
      painter.drawLine(QPointF(lx, y_mid), QPointF(rx, y_mid));
      painter.drawLine(QPointF(rx - head, y_mid - head), QPointF(rx, y_mid));
      painter.drawLine(QPointF(rx - head, y_mid + head), QPointF(rx, y_mid));
    }
  }
  painter.restore();
}

}  // namespace gridlock::ui::editor
