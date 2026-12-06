/**
 * @file TextLayoutCache.hpp
 * @brief Line-keyed `QTextLayout` cache with selective delta invalidation and UTF-8 <-> pixel mapping.
 */

#pragma once

#include "core/editor/BufferEngine.hpp"
#include "core/editor/EditorTypes.hpp"

#include <QFont>
#include <QList>
#include <QTextLayout>

#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>

namespace gridlock::ui::editor {

/**
 * @class TextLayoutCache
 * @brief Caches shaped `QTextLayout` instances per 0-based line and maps pixels <-> UTF-8 byte columns.
 */
class TextLayoutCache {
 public:
  explicit TextLayoutCache(const core::editor::BufferEngine* buffer = nullptr);

  /** @brief Binds the cache to `buffer` and clears existing cached line layouts. */
  void set_buffer(const core::editor::BufferEngine* buffer);
  [[nodiscard]] const core::editor::BufferEngine* buffer() const noexcept { return m_buffer; }

  /** @brief Updates the font used for shaping and clears cached layouts if changed. */
  void set_font(const QFont& font);
  [[nodiscard]] const QFont& font() const noexcept { return m_font; }

  /** @brief Updates tab stop width (in spaces) and clears cached layouts if changed. */
  void set_tab_width(size_t tab_width);
  [[nodiscard]] size_t tab_width() const noexcept { return m_tabWidth; }

  /** @brief Returns pixel line height derived from `QFontMetricsF(font())`. */
  [[nodiscard]] qreal line_height() const noexcept { return m_lineHeight; }

  /** @brief Returns horizontal pixel advance of a single space `' '` in `font()`. */
  [[nodiscard]] qreal space_advance() const noexcept { return m_spaceAdvance; }

  /** @brief Returns the maximum natural text width (in pixels) observed among shaped lines. */
  [[nodiscard]] qreal max_cached_width() const noexcept { return m_maxCachedWidth; }

  /** @brief Evicts all cached line layouts and format spans. */
  void clear();

  /** @brief Invalidates shaped `QTextLayout` geometry while preserving cached syntax format spans. */
  void invalidate_layouts_preserving_formats();

  /**
   * @brief Invalidates `[first_line, first_line + old_line_count)` and shifts subsequent lines
   *        by `new_line_count - old_line_count` without reallocating unchanged `QTextLayout`s.
   */
  void invalidate_lines(size_t first_line, size_t old_line_count, size_t new_line_count);

  /** @brief Applies selective line invalidation for every delta in `event.deltas`. */
  void invalidate_for_change(const core::editor::BufferChangeEvent& event);

  /** @brief Attaches `QTextLayout::FormatRange` spans to `line` without reallocating other lines. */
  void set_line_formats(size_t line, QList<QTextLayout::FormatRange> formats);
  [[nodiscard]] QList<QTextLayout::FormatRange> line_formats(size_t line) const;

  /** @brief Returns true if `line` currently holds a valid shaped `QTextLayout` in the cache. */
  [[nodiscard]] bool is_line_cached(size_t line) const noexcept;

  /** @brief Returns the number of currently shaped lines in the cache. */
  [[nodiscard]] size_t cached_line_count() const noexcept;

  /** @brief Retrieves (or shapes and caches on demand) the `QTextLayout` for 0-based `line`. */
  [[nodiscard]] std::shared_ptr<QTextLayout> layout_for_line(size_t line);

  /** @brief Maps horizontal line pixel coordinate `x_px` to a 0-based UTF-8 byte offset within `line`. */
  [[nodiscard]] size_t x_to_utf8_byte(size_t line, qreal x_px);

  /** @brief Maps a 0-based UTF-8 byte offset within `line` to its horizontal `x` pixel position. */
  [[nodiscard]] qreal utf8_byte_to_x(size_t line, size_t byte_offset);

 private:
  struct CachedLine {
    std::string utf8_text;
    bool ascii_only = true;
    QList<QTextLayout::FormatRange> formats;
    std::shared_ptr<QTextLayout> layout;
  };

  CachedLine& ensure_line(size_t line);
  void rebuild_line_layout(CachedLine& entry);
  void refresh_metrics();

  const core::editor::BufferEngine* m_buffer = nullptr;
  QFont m_font;
  size_t m_tabWidth = 4;
  qreal m_lineHeight = 16.0;
  qreal m_spaceAdvance = 8.0;
  qreal m_maxCachedWidth = 0.0;
  std::unordered_map<size_t, CachedLine> m_entries;
};

}  // namespace gridlock::ui::editor
