/**
 * @file TextLayoutCache.cpp
 * @brief Line-keyed `QTextLayout` cache with selective delta invalidation and UTF-8 <-> pixel mapping.
 */

#include "TextLayoutCache.hpp"

#include <QFontMetricsF>
#include <QPointF>
#include <QString>
#include <QTextLine>
#include <QTextOption>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace gridlock::ui::editor {

namespace {

[[nodiscard]] bool check_ascii_only(std::string_view utf8) noexcept {
  for (unsigned char ch : utf8) {
    if (ch >= 0x80u) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] int utf8_byte_to_utf16_index(std::string_view utf8,
                                           bool ascii_only,
                                           size_t target_byte) noexcept {
  const size_t clamped = (std::min)(target_byte, utf8.size());
  if (ascii_only) {
    return static_cast<int>(clamped);
  }
  size_t pos = 0;
  int u16 = 0;
  while (pos < utf8.size() && pos < clamped) {
    size_t next = 0;
    const uint32_t cp = core::editor::utf8::decode_next(utf8, pos, &next);
    if (next > clamped) {
      break;
    }
    u16 += (cp >= 0x10000u) ? 2 : 1;
    pos = next;
  }
  return u16;
}

[[nodiscard]] size_t utf16_index_to_utf8_byte(std::string_view utf8,
                                              bool ascii_only,
                                              int target_u16) noexcept {
  if (target_u16 <= 0) {
    return 0;
  }
  if (ascii_only) {
    return (std::min)(static_cast<size_t>(target_u16), utf8.size());
  }
  size_t pos = 0;
  int u16 = 0;
  while (pos < utf8.size() && u16 < target_u16) {
    size_t next = 0;
    const uint32_t cp = core::editor::utf8::decode_next(utf8, pos, &next);
    const int step16 = (cp >= 0x10000u) ? 2 : 1;
    if (u16 + step16 > target_u16) {
      return pos;
    }
    u16 += step16;
    pos = next;
  }
  return pos;
}

}  // namespace

TextLayoutCache::TextLayoutCache(const core::editor::BufferEngine* buffer) : m_buffer(buffer) {
  refresh_metrics();
}

void TextLayoutCache::set_buffer(const core::editor::BufferEngine* buffer) {
  if (m_buffer == buffer) {
    invalidate_layouts_preserving_formats();
    return;
  }
  m_buffer = buffer;
  if (m_buffer != nullptr) {
    m_tabWidth = m_buffer->tab_width();
  }
  clear();
}

void TextLayoutCache::set_font(const QFont& font) {
  if (m_font == font) {
    return;
  }
  m_font = font;
  refresh_metrics();
  invalidate_layouts_preserving_formats();
}

void TextLayoutCache::set_tab_width(size_t tab_width) {
  const size_t normalized = (tab_width == 0) ? 4 : tab_width;
  if (m_tabWidth == normalized) {
    return;
  }
  m_tabWidth = normalized;
  invalidate_layouts_preserving_formats();
}

void TextLayoutCache::clear() {
  m_entries.clear();
  m_inactiveLines.clear();
  m_maxCachedWidth = 0.0;
}

void TextLayoutCache::invalidate_layouts_preserving_formats() {
  for (auto& [idx, entry] : m_entries) {
    (void)idx;
    entry.layout.reset();
  }
  m_maxCachedWidth = 0.0;
}

void TextLayoutCache::invalidate_lines(size_t first_line,
                                       size_t old_line_count,
                                       size_t new_line_count) {
  const size_t old_end = first_line + old_line_count;
  if (old_line_count == new_line_count) {
    for (size_t line = first_line; line < old_end; ++line) {
      m_entries.erase(line);
    }
    return;
  }

  std::unordered_map<size_t, CachedLine> shifted;
  shifted.reserve(m_entries.size());
  for (auto& [idx, entry] : m_entries) {
    if (idx < first_line) {
      shifted.emplace(idx, std::move(entry));
    } else if (idx >= old_end) {
      const size_t new_idx = (idx - old_line_count) + new_line_count;
      shifted.emplace(new_idx, std::move(entry));
    }
  }
  m_entries = std::move(shifted);

  if (!m_inactiveLines.empty()) {
    std::unordered_set<size_t> shifted_inactive;
    shifted_inactive.reserve(m_inactiveLines.size());
    for (size_t ln : m_inactiveLines) {
      if (ln < first_line) {
        shifted_inactive.insert(ln);
      } else if (ln >= old_end) {
        shifted_inactive.insert((ln - old_line_count) + new_line_count);
      }
    }
    m_inactiveLines = std::move(shifted_inactive);
  }
}

void TextLayoutCache::invalidate_for_change(const core::editor::BufferChangeEvent& event) {
  for (const auto& delta : event.deltas) {
    const size_t first_line = delta.start_point.line;
    const size_t old_lines = (delta.old_end_point.line - first_line) + 1;
    const size_t new_lines = (delta.new_end_point.line - first_line) + 1;
    invalidate_lines(first_line, old_lines, new_lines);
  }
}

void TextLayoutCache::set_line_formats(size_t line, QList<QTextLayout::FormatRange> formats) {
  auto it = m_entries.find(line);
  if (it == m_entries.end()) {
    CachedLine pending;
    pending.formats = std::move(formats);
    m_entries.emplace(line, std::move(pending));
    return;
  }

  CachedLine& entry = it->second;
  entry.formats = std::move(formats);
  apply_composed_formats_if_shaped(line, entry);
}

QList<QTextLayout::FormatRange> TextLayoutCache::line_formats(size_t line) const {
  const auto it = m_entries.find(line);
  if (it == m_entries.end()) {
    return {};
  }
  return it->second.formats;
}

void TextLayoutCache::clear_all_base_formats() {
  for (auto& [ln, entry] : m_entries) {
    if (!entry.formats.isEmpty()) {
      entry.formats.clear();
      apply_composed_formats_if_shaped(ln, entry);
    }
  }
}

void TextLayoutCache::set_rainbow_brackets_enabled(bool enabled) {
  if (m_rainbowEnabled == enabled) return;
  m_rainbowEnabled = enabled;
  refresh_all_shaped_formats();
}

void TextLayoutCache::set_line_rainbow_formats(size_t line, QList<QTextLayout::FormatRange> formats) {
  auto it = m_entries.find(line);
  if (it == m_entries.end()) {
    if (formats.isEmpty()) return;
    CachedLine pending;
    pending.rainbow_formats = std::move(formats);
    m_entries.emplace(line, std::move(pending));
    return;
  }
  CachedLine& entry = it->second;
  entry.rainbow_formats = std::move(formats);
  apply_composed_formats_if_shaped(line, entry);
}

QList<QTextLayout::FormatRange> TextLayoutCache::line_rainbow_formats(size_t line) const {
  const auto it = m_entries.find(line);
  return (it != m_entries.end()) ? it->second.rainbow_formats : QList<QTextLayout::FormatRange>{};
}

void TextLayoutCache::clear_all_rainbow_formats() {
  for (auto& [ln, entry] : m_entries) {
    if (!entry.rainbow_formats.isEmpty()) {
      entry.rainbow_formats.clear();
      apply_composed_formats_if_shaped(ln, entry);
    }
  }
}

void TextLayoutCache::set_line_semantic_formats(size_t line,
                                                QList<QTextLayout::FormatRange> formats) {
  auto it = m_entries.find(line);
  if (it == m_entries.end()) {
    if (formats.isEmpty()) return;
    CachedLine pending;
    pending.semantic_formats = std::move(formats);
    m_entries.emplace(line, std::move(pending));
    return;
  }
  CachedLine& entry = it->second;
  entry.semantic_formats = std::move(formats);
  apply_composed_formats_if_shaped(line, entry);
}

QList<QTextLayout::FormatRange> TextLayoutCache::line_semantic_formats(size_t line) const {
  const auto it = m_entries.find(line);
  return (it != m_entries.end()) ? it->second.semantic_formats : QList<QTextLayout::FormatRange>{};
}

void TextLayoutCache::clear_all_semantic_formats() {
  for (auto& [ln, entry] : m_entries) {
    if (!entry.semantic_formats.isEmpty()) {
      entry.semantic_formats.clear();
      apply_composed_formats_if_shaped(ln, entry);
    }
  }
}

void TextLayoutCache::clear_semantic_formats_in_range(size_t first_line, size_t last_line) {
  for (auto& [ln, entry] : m_entries) {
    if (ln >= first_line && ln <= last_line && !entry.semantic_formats.isEmpty()) {
      entry.semantic_formats.clear();
      apply_composed_formats_if_shaped(ln, entry);
    }
  }
}

void TextLayoutCache::set_inactive_lines(std::unordered_set<size_t> inactive_lines) {
  if (m_inactiveLines == inactive_lines) return;
  std::unordered_set<size_t> dirty = m_inactiveLines;
  for (size_t ln : inactive_lines) {
    if (!dirty.erase(ln)) dirty.insert(ln);
  }
  m_inactiveLines = std::move(inactive_lines);
  for (size_t ln : dirty) {
    if (auto it = m_entries.find(ln); it != m_entries.end()) {
      apply_composed_formats_if_shaped(ln, it->second);
    }
  }
}

void TextLayoutCache::set_semantic_overlays_enabled(bool enabled) {
  if (m_semanticOverlaysEnabled == enabled) return;
  m_semanticOverlaysEnabled = enabled;
  refresh_all_shaped_formats();
}

void TextLayoutCache::set_prefer_lsp_semantic(bool prefer) {
  if (m_preferLspSemantic == prefer) return;
  m_preferLspSemantic = prefer;
  refresh_all_shaped_formats();
}

void TextLayoutCache::set_default_foreground(const QColor& fg, int inactive_alpha) {
  const int clampedAlpha = std::clamp(inactive_alpha, 16, 255);
  if (m_defaultForeground == fg && m_inactiveAlpha == clampedAlpha) return;
  m_defaultForeground = fg;
  m_inactiveAlpha = clampedAlpha;
  if (!m_inactiveLines.empty()) {
    for (size_t ln : m_inactiveLines) {
      if (auto it = m_entries.find(ln); it != m_entries.end()) {
        apply_composed_formats_if_shaped(ln, it->second);
      }
    }
  }
}

QList<QTextLayout::FormatRange> TextLayoutCache::effective_line_formats(size_t line) const {
  const std::string lineUtf8 =
      (m_buffer != nullptr && line < m_buffer->line_count()) ? m_buffer->line_text(line) : std::string{};
  const qsizetype u16Len = QString::fromUtf8(lineUtf8.data(), static_cast<qsizetype>(lineUtf8.size())).size();
  const auto it = m_entries.find(line);
  if (it == m_entries.end()) {
    CachedLine emptyEntry;
    return compose_formats(line, emptyEntry, u16Len);
  }
  return compose_formats(line, it->second, u16Len);
}

QTextCharFormat TextLayoutCache::resolved_char_format_at(size_t line, int utf16_offset) const {
  QTextCharFormat merged;
  if (utf16_offset < 0) return merged;
  const QList<QTextLayout::FormatRange> ranges = effective_line_formats(line);
  for (const auto& r : ranges) {
    if (utf16_offset >= r.start && utf16_offset < r.start + r.length) {
      merged.merge(r.format);
    }
  }
  return merged;
}

bool TextLayoutCache::is_line_cached(size_t line) const noexcept {
  const auto it = m_entries.find(line);
  return it != m_entries.end() && it->second.layout != nullptr;
}

size_t TextLayoutCache::cached_line_count() const noexcept {
  size_t count = 0;
  for (const auto& [idx, entry] : m_entries) {
    (void)idx;
    if (entry.layout != nullptr) {
      ++count;
    }
  }
  return count;
}

std::shared_ptr<QTextLayout> TextLayoutCache::layout_for_line(size_t line) {
  return ensure_line(line).layout;
}

size_t TextLayoutCache::x_to_utf8_byte(size_t line, qreal x_px) {
  return xy_to_utf8_byte(line, x_px, 0);
}

size_t TextLayoutCache::xy_to_utf8_byte(size_t line, qreal x_px, size_t sub_line) {
  CachedLine& entry = ensure_line(line);
  if (!entry.layout || entry.layout->lineCount() == 0) {
    return 0;
  }
  const int clamped_sub = std::clamp(static_cast<int>(sub_line), 0, entry.layout->lineCount() - 1);
  const QTextLine tl = entry.layout->lineAt(clamped_sub);
  const int u16_cursor = tl.xToCursor(std::max<qreal>(0.0, x_px), QTextLine::CursorBetweenCharacters);
  return utf16_index_to_utf8_byte(entry.utf8_text, entry.ascii_only, u16_cursor);
}

qreal TextLayoutCache::utf8_byte_to_x(size_t line, size_t byte_offset) {
  return utf8_byte_to_visual_pos(line, byte_offset).x;
}

TextLayoutCache::ByteVisualPos TextLayoutCache::utf8_byte_to_visual_pos(size_t line, size_t byte_offset) {
  CachedLine& entry = ensure_line(line);
  if (!entry.layout || entry.layout->lineCount() == 0) {
    return {};
  }
  const int u16_cursor = utf8_byte_to_utf16_index(entry.utf8_text, entry.ascii_only, byte_offset);
  QTextLine tl = entry.layout->lineForTextPosition(u16_cursor);
  if (!tl.isValid()) {
    tl = entry.layout->lineAt(entry.layout->lineCount() - 1);
  }
  return ByteVisualPos{tl.cursorToX(u16_cursor, QTextLine::Leading),
                       static_cast<size_t>((std::max)(0, tl.lineNumber()))};
}

void TextLayoutCache::set_wrap_width(qreal width_px) {
  const qreal normalized = (width_px > 0.0) ? std::floor(width_px) : 0.0;
  if (std::abs(m_wrapWidthPx - normalized) < 0.5) return;
  m_wrapWidthPx = normalized;
  invalidate_layouts_preserving_formats();
}

size_t TextLayoutCache::visual_line_count(size_t line) {
  if (!is_wrapping()) return 1;
  CachedLine& entry = ensure_line(line);
  return (entry.layout && entry.layout->lineCount() > 0)
             ? static_cast<size_t>(entry.layout->lineCount())
             : 1;
}

TextLayoutCache::CachedLine& TextLayoutCache::ensure_line(size_t line) {
  CachedLine& entry = m_entries[line];
  if (entry.layout == nullptr) {
    entry.utf8_text = (m_buffer != nullptr && line < m_buffer->line_count())
                          ? m_buffer->line_text(line)
                          : std::string{};
    entry.ascii_only = check_ascii_only(entry.utf8_text);
    rebuild_line_layout(line, entry);
  }
  return entry;
}

QList<QTextLayout::FormatRange> TextLayoutCache::compose_formats(size_t line,
                                                                 const CachedLine& entry,
                                                                 qsizetype utf16_len) const {
  const bool inactive = is_line_inactive_effective(line);
  const bool withSem = m_semanticOverlaysEnabled && !entry.semantic_formats.isEmpty();
  const bool withRainbow = m_rainbowEnabled && !entry.rainbow_formats.isEmpty();
  if (!inactive && !withSem && !withRainbow) {
    return entry.formats;
  }

  auto dimColor = [alpha = m_inactiveAlpha](QColor c) noexcept {
    if (!c.isValid()) return c;
    c.setAlpha((c.alpha() * alpha) / 255);
    return c;
  };
  auto maybeDimFormat = [&](QTextCharFormat fmt) {
    if (!inactive) return fmt;
    if (fmt.hasProperty(QTextFormat::ForegroundBrush)) {
      fmt.setForeground(dimColor(fmt.foreground().color()));
    }
    if (fmt.hasProperty(QTextFormat::TextUnderlineColor)) {
      fmt.setUnderlineColor(dimColor(fmt.underlineColor()));
    }
    return fmt;
  };

  QList<QTextLayout::FormatRange> out;
  out.reserve(entry.formats.size() + (withSem ? entry.semantic_formats.size() : 0) +
              (withRainbow ? entry.rainbow_formats.size() : 0) + (inactive ? 1 : 0));

  if (inactive && utf16_len > 0) {
    QTextCharFormat baseDim;
    baseDim.setForeground(dimColor(m_defaultForeground));
    out.push_back(QTextLayout::FormatRange{0, static_cast<int>(utf16_len), baseDim});
  }
  if (withSem && !m_preferLspSemantic) {
    for (const auto& r : entry.semantic_formats) {
      out.push_back(QTextLayout::FormatRange{r.start, r.length, maybeDimFormat(r.format)});
    }
  }
  for (const auto& r : entry.formats) {
    out.push_back(QTextLayout::FormatRange{r.start, r.length, maybeDimFormat(r.format)});
  }
  if (withSem && m_preferLspSemantic) {
    for (const auto& r : entry.semantic_formats) {
      out.push_back(QTextLayout::FormatRange{r.start, r.length, maybeDimFormat(r.format)});
    }
  }
  if (withRainbow) {
    for (const auto& r : entry.rainbow_formats) {
      out.push_back(QTextLayout::FormatRange{r.start, r.length, maybeDimFormat(r.format)});
    }
  }
  return out;
}

void TextLayoutCache::layout_lines_into(QTextLayout& layout) {
  QTextOption opt = layout.textOption();
  opt.setWrapMode(is_wrapping() ? QTextOption::WrapAtWordBoundaryOrAnywhere : QTextOption::NoWrap);
  opt.setTabStopDistance(std::max<qreal>(1.0, m_spaceAdvance * static_cast<qreal>(m_tabWidth)));
  layout.setTextOption(opt);

  layout.beginLayout();
  if (is_wrapping()) {
    qreal y = 0.0;
    while (true) {
      QTextLine tl = layout.createLine();
      if (!tl.isValid()) break;
      tl.setLineWidth(m_wrapWidthPx);
      tl.setPosition(QPointF(0.0, y));
      y += m_lineHeight;
    }
  } else {
    QTextLine tl = layout.createLine();
    if (tl.isValid()) {
      tl.setPosition(QPointF(0.0, 0.0));
      m_maxCachedWidth = (std::max)(m_maxCachedWidth, tl.naturalTextWidth());
    }
  }
  layout.endLayout();
}

void TextLayoutCache::apply_composed_formats_if_shaped(size_t line, CachedLine& entry) {
  if (entry.layout == nullptr) return;
  const QList<QTextLayout::FormatRange> composed =
      compose_formats(line, entry, entry.layout->text().size());
  entry.layout->setFormats(composed);
  layout_lines_into(*entry.layout);
}

void TextLayoutCache::refresh_all_shaped_formats() {
  for (auto& [ln, entry] : m_entries) {
    apply_composed_formats_if_shaped(ln, entry);
  }
}

void TextLayoutCache::rebuild_line_layout(size_t line, CachedLine& entry) {
  const QString qtext = QString::fromUtf8(entry.utf8_text.data(),
                                          static_cast<qsizetype>(entry.utf8_text.size()));
  auto layout = std::make_shared<QTextLayout>(qtext, m_font);
  layout->setCacheEnabled(true);
  const QList<QTextLayout::FormatRange> composed = compose_formats(line, entry, qtext.size());
  if (!composed.isEmpty()) {
    layout->setFormats(composed);
  }
  layout_lines_into(*layout);

  entry.layout = std::move(layout);
}

void TextLayoutCache::refresh_metrics() {
  const QFontMetricsF fm(m_font);
  m_lineHeight = std::max<qreal>(1.0, std::ceil(fm.height()));
  m_spaceAdvance = std::max<qreal>(1.0, fm.horizontalAdvance(QLatin1Char(' ')));
}

}  // namespace gridlock::ui::editor
