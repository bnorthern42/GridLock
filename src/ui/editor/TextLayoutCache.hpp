/**
 * @file TextLayoutCache.hpp
 * @brief Line-keyed `QTextLayout` cache with selective delta invalidation and UTF-8 <-> pixel mapping.
 */

#pragma once

#include "core/editor/BufferEngine.hpp"
#include "core/editor/EditorTypes.hpp"

#include <QColor>
#include <QFont>
#include <QList>
#include <QTextCharFormat>
#include <QTextLayout>

#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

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

  /** @brief Configures soft-wrap pixel width (`<= 0.0` disables wrapping and uses single-line layout). */
  void set_wrap_width(qreal width_px);
  [[nodiscard]] qreal wrap_width() const noexcept { return m_wrapWidthPx; }
  [[nodiscard]] bool is_wrapping() const noexcept { return m_wrapWidthPx > 0.0; }

  /** @brief Returns the number of wrapped visual sub-lines (`>= 1`) occupied by 0-based `line`. */
  [[nodiscard]] size_t visual_line_count(size_t line);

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

  /** @brief Attaches base syntax `QTextLayout::FormatRange` spans to `line` without reallocating other lines. */
  void set_line_formats(size_t line, QList<QTextLayout::FormatRange> formats);
  [[nodiscard]] QList<QTextLayout::FormatRange> line_formats(size_t line) const;
  void clear_all_base_formats();

  /** @brief Layers Rainbow Bracket depth `FormatRange` spans on top of syntax/semantic formats. */
  void set_rainbow_brackets_enabled(bool enabled);
  [[nodiscard]] bool rainbow_brackets_enabled() const noexcept { return m_rainbowEnabled; }
  void set_line_rainbow_formats(size_t line, QList<QTextLayout::FormatRange> formats);
  [[nodiscard]] QList<QTextLayout::FormatRange> line_rainbow_formats(size_t line) const;
  void clear_all_rainbow_formats();

  /** @brief Layers LSP semantic token `FormatRange` spans on top of `line`'s base syntax formats. */
  void set_line_semantic_formats(size_t line, QList<QTextLayout::FormatRange> formats);
  [[nodiscard]] QList<QTextLayout::FormatRange> line_semantic_formats(size_t line) const;
  void clear_all_semantic_formats();
  void clear_semantic_formats_in_range(size_t first_line, size_t last_line);

  /** @brief Configures 0-based inactive preprocessor lines (`#if 0` / disabled `#ifdef`) for `~45%` alpha dimming. */
  void set_inactive_lines(std::unordered_set<size_t> inactive_lines);
  [[nodiscard]] const std::unordered_set<size_t>& inactive_lines() const noexcept { return m_inactiveLines; }
  [[nodiscard]] bool is_line_inactive_effective(size_t line) const noexcept {
    return m_semanticOverlaysEnabled && m_inactiveLines.contains(line);
  }

  /** @brief Enables or disables LSP semantic token format overlays and inactive preprocessor dimming. */
  void set_semantic_overlays_enabled(bool enabled);
  [[nodiscard]] bool semantic_overlays_enabled() const noexcept { return m_semanticOverlaysEnabled; }

  /** @brief Controls overlay precedence: when true, LSP semantic tokens layer over syntax/TS tokens; when false, syntax/TS wins. */
  void set_prefer_lsp_semantic(bool prefer);
  [[nodiscard]] bool prefer_lsp_semantic() const noexcept { return m_preferLspSemantic; }

  /** @brief Sets the default unformatted text foreground and inactive dimming alpha (`0..255`, default `115` ~45%). */
  void set_default_foreground(const QColor& fg, int inactive_alpha = 115);
  [[nodiscard]] int inactive_alpha() const noexcept { return m_inactiveAlpha; }

  /** @brief Returns the composed (base + semantic + inactive dimming) `FormatRange` list applied to `QTextLayout`. */
  [[nodiscard]] QList<QTextLayout::FormatRange> effective_line_formats(size_t line) const;

  /** @brief Merges all `effective_line_formats(line)` covering 0-based `utf16_offset` in Qt `QTextLayout` order. */
  [[nodiscard]] QTextCharFormat resolved_char_format_at(size_t line, int utf16_offset) const;

  /** @brief Returns true if `line` currently holds a valid shaped `QTextLayout` in the cache. */
  [[nodiscard]] bool is_line_cached(size_t line) const noexcept;

  /** @brief Returns the number of currently shaped lines in the cache. */
  [[nodiscard]] size_t cached_line_count() const noexcept;

  /** @brief Retrieves (or shapes and caches on demand) the `QTextLayout` for 0-based `line`. */
  [[nodiscard]] std::shared_ptr<QTextLayout> layout_for_line(size_t line);

  /** @brief Visual `(x_px, sub_line)` position of a UTF-8 byte offset within a logical line. */
  struct ByteVisualPos {
    qreal x = 0.0;
    size_t sub_line = 0;
  };

  /** @brief Maps horizontal line pixel coordinate `x_px` to a 0-based UTF-8 byte offset within `line`. */
  [[nodiscard]] size_t x_to_utf8_byte(size_t line, qreal x_px);

  /** @brief Maps `(x_px, sub_line)` on a wrapped logical line to a 0-based UTF-8 byte offset. */
  [[nodiscard]] size_t xy_to_utf8_byte(size_t line, qreal x_px, size_t sub_line);

  /** @brief Maps a 0-based UTF-8 byte offset within `line` to its horizontal `x` pixel position. */
  [[nodiscard]] qreal utf8_byte_to_x(size_t line, size_t byte_offset);

  /** @brief Maps a 0-based UTF-8 byte offset within `line` to its wrapped `(x_px, sub_line)`. */
  [[nodiscard]] ByteVisualPos utf8_byte_to_visual_pos(size_t line, size_t byte_offset);

 private:
  struct CachedLine {
    std::string utf8_text;
    QList<QTextLayout::FormatRange> formats;
    QList<QTextLayout::FormatRange> semantic_formats;
    QList<QTextLayout::FormatRange> rainbow_formats;
    std::shared_ptr<QTextLayout> layout;
    bool ascii_only = true;
  };

  CachedLine& ensure_line(size_t line);
  void rebuild_line_layout(size_t line, CachedLine& entry);
  [[nodiscard]] QList<QTextLayout::FormatRange> compose_formats(size_t line,
                                                                const CachedLine& entry,
                                                                qsizetype utf16_len) const;
  void apply_composed_formats_if_shaped(size_t line, CachedLine& entry);
  void layout_lines_into(QTextLayout& layout);
  void refresh_all_shaped_formats();
  void refresh_metrics();

  const core::editor::BufferEngine* m_buffer = nullptr;
  QFont m_font;
  QColor m_defaultForeground = {0xDC, 0xE2, 0xF0};
  size_t m_tabWidth = 4;
  qreal m_wrapWidthPx = 0.0;
  qreal m_lineHeight = 16.0;
  qreal m_spaceAdvance = 8.0;
  qreal m_maxCachedWidth = 0.0;
  std::unordered_map<size_t, CachedLine> m_entries;
  std::unordered_set<size_t> m_inactiveLines;
  int m_inactiveAlpha = 115;
  bool m_semanticOverlaysEnabled = true;
  bool m_preferLspSemantic = true;
  bool m_rainbowEnabled = false;
};

}  // namespace gridlock::ui::editor
