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
  if (entry.layout != nullptr) {
    entry.layout->setFormats(entry.formats);
    entry.layout->beginLayout();
    QTextLine tl = entry.layout->createLine();
    if (tl.isValid()) {
      tl.setPosition(QPointF(0.0, 0.0));
      m_maxCachedWidth = (std::max)(m_maxCachedWidth, tl.naturalTextWidth());
    }
    entry.layout->endLayout();
  }
}

QList<QTextLayout::FormatRange> TextLayoutCache::line_formats(size_t line) const {
  const auto it = m_entries.find(line);
  if (it == m_entries.end()) {
    return {};
  }
  return it->second.formats;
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
  CachedLine& entry = ensure_line(line);
  if (!entry.layout || entry.layout->lineCount() == 0) {
    return 0;
  }
  const QTextLine tl = entry.layout->lineAt(0);
  const int u16_cursor = tl.xToCursor(std::max<qreal>(0.0, x_px), QTextLine::CursorBetweenCharacters);
  return utf16_index_to_utf8_byte(entry.utf8_text, entry.ascii_only, u16_cursor);
}

qreal TextLayoutCache::utf8_byte_to_x(size_t line, size_t byte_offset) {
  CachedLine& entry = ensure_line(line);
  if (!entry.layout || entry.layout->lineCount() == 0) {
    return 0.0;
  }
  const QTextLine tl = entry.layout->lineAt(0);
  const int u16_cursor = utf8_byte_to_utf16_index(entry.utf8_text, entry.ascii_only, byte_offset);
  return tl.cursorToX(u16_cursor, QTextLine::Leading);
}

TextLayoutCache::CachedLine& TextLayoutCache::ensure_line(size_t line) {
  CachedLine& entry = m_entries[line];
  if (entry.layout == nullptr) {
    entry.utf8_text = (m_buffer != nullptr && line < m_buffer->line_count())
                          ? m_buffer->line_text(line)
                          : std::string{};
    entry.ascii_only = check_ascii_only(entry.utf8_text);
    rebuild_line_layout(entry);
  }
  return entry;
}

void TextLayoutCache::rebuild_line_layout(CachedLine& entry) {
  const QString qtext = QString::fromUtf8(entry.utf8_text.data(),
                                          static_cast<qsizetype>(entry.utf8_text.size()));
  auto layout = std::make_shared<QTextLayout>(qtext, m_font);

  QTextOption opt;
  opt.setWrapMode(QTextOption::NoWrap);
  opt.setTabStopDistance(std::max<qreal>(1.0, m_spaceAdvance * static_cast<qreal>(m_tabWidth)));
  layout->setTextOption(opt);
  layout->setCacheEnabled(true);
  if (!entry.formats.isEmpty()) {
    layout->setFormats(entry.formats);
  }

  layout->beginLayout();
  QTextLine tl = layout->createLine();
  if (tl.isValid()) {
    tl.setPosition(QPointF(0.0, 0.0));
    m_maxCachedWidth = (std::max)(m_maxCachedWidth, tl.naturalTextWidth());
  }
  layout->endLayout();

  entry.layout = std::move(layout);
}

void TextLayoutCache::refresh_metrics() {
  const QFontMetricsF fm(m_font);
  m_lineHeight = std::max<qreal>(1.0, std::ceil(fm.height()));
  m_spaceAdvance = std::max<qreal>(1.0, fm.horizontalAdvance(QLatin1Char(' ')));
}

}  // namespace gridlock::ui::editor
