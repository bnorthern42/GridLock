/**
 * @file EditorViewport.hpp
 * @brief Pixel-scrolled `QAbstractScrollArea` viewport rendering `BufferEngine` via `TextLayoutCache`.
 */

#pragma once

#include "TextLayoutCache.hpp"
#include "core/editor/BufferEngine.hpp"
#include "core/editor/StickyScopeResolver.hpp"
#include "core/lsp/LspSemanticTokenTypes.hpp"

#include <QAbstractScrollArea>
#include <QColor>
#include <QFont>
#include <QPoint>
#include <QRect>
#include <QTimer>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gridlock::ui::editor {

/** @brief Classification for virtual inline LSP inlay pills (`Type = 1`, `Parameter = 2`). */
enum class InlayHintKind : uint8_t {
  Unspecified = 0,
  Type = 1,
  Parameter = 2,
};

/**
 * @struct EditorInlayHint
 * @brief Non-destructive virtual inline annotation rendered at `(line, byte_column)` without mutating `PieceTable`.
 */
struct EditorInlayHint {
  QString label;
  QString tooltip;
  size_t line = 0;         ///< 0-based buffer line index.
  size_t byte_column = 0;  ///< 0-based UTF-8 byte offset within `line`.
  InlayHintKind kind = InlayHintKind::Unspecified;
  bool padding_left = false;
  bool padding_right = false;

  bool operator==(const EditorInlayHint&) const noexcept = default;
};

/** @brief Caret visual shape painted by `EditorViewport` (`Bar` for Insert/standard, `Block` for Vim Normal/Visual). */
enum class EditorCursorStyle : uint8_t {
  Bar = 0,
  Block = 1,
};

/**
 * @struct EditorViewportPalette
 * @brief Theme-ready color tokens used by `EditorViewport` when painting backgrounds, selections, and carets.
 */
struct EditorViewportPalette {
  QColor background = {0x14, 0x17, 0x1F};
  QColor foreground = {0xDC, 0xE2, 0xF0};
  QColor current_line_bg = {0x1E, 0x24, 0x32};
  QColor selection_bg = {0x2B, 0x4C, 0x7E, 0xB8};
  QColor primary_caret = {0x61, 0xAF, 0xEF};
  QColor secondary_caret = {0x98, 0xC3, 0x79};
  QColor virtual_text_fg = {0x94, 0xA3, 0xB8};
  QColor virt_keyword_fg;
  QColor virt_string_fg;
  QColor virt_number_fg;
  QColor virt_function_fg;
  QColor virt_type_fg;
  QColor virt_error_fg;
  QColor virt_warning_fg;
  QColor virt_info_fg;
  QColor inlay_type_bg;
  QColor inlay_type_fg;
  QColor inlay_param_bg;
  QColor inlay_param_fg;
  QColor inlay_border;
};

/**
 * @class EditorViewport
 * @brief Sub-line pixel-scrolling editor canvas rendering visible lines, multi-selections, and carets.
 *
 * @par Coordinate & Layout Invariants
 * Tracks vertical scroll position in fractional pixels (`verticalScrollBar()->value()`) and maps
 * between viewport-local pixel coordinates and UTF-8 `BufferEngine` byte offsets while offsetting
 * `ensure_primary_caret_visible()` by `sticky_header_height_px()` so pinned Sticky Scroll headers
 * never occlude the active caret line.
 *
 * @par Rendering & Cache Behavior
 * Culls line painting to the visible vertical band and delegates `QTextLayout` shaping to
 * `TextLayoutCache`, invalidating cached layouts on font, palette, DPR, or `BufferEngine` revision changes.
 */
class EditorViewport : public QAbstractScrollArea {
  Q_OBJECT

 public:
  explicit EditorViewport(core::editor::BufferEngine* buffer = nullptr, QWidget* parent = nullptr);
  ~EditorViewport() override;

  /** @brief Attaches `buffer`, registers a change listener, and updates pixel scrollbars. */
  void set_buffer(core::editor::BufferEngine* buffer);
  [[nodiscard]] core::editor::BufferEngine* buffer() const noexcept { return m_buffer; }

  /** @brief Updates the editor font across the widget and `TextLayoutCache`. */
  void set_editor_font(const QFont& font);

  /** @brief Updates rendering colors and schedules a viewport repaint. */
  void set_palette_colors(const EditorViewportPalette& palette);
  [[nodiscard]] const EditorViewportPalette& palette_colors() const noexcept { return m_palette; }

  /** @brief Configures the faint vertical right-margin edge column guide line. */
  void set_edge_column_config(int column,
                              bool show_line,
                              const QColor& line_color = QColor());
  [[nodiscard]] int edge_column() const noexcept { return m_edgeColumn; }
  [[nodiscard]] bool show_edge_column_line() const noexcept { return m_showEdgeColumnLine; }
  [[nodiscard]] QColor effective_edge_column_line_color() const noexcept;
  /** @brief Returns the viewport X coordinate (px) of the configured edge column line. */
  [[nodiscard]] qreal edge_column_x() const noexcept;

  /** @brief Enables or disables soft word wrapping to the active viewport width. */
  void setWordWrapEnabled(bool enabled);
  [[nodiscard]] bool wordWrapEnabled() const noexcept { return m_wordWrapEnabled; }
  /** @brief Returns the number of visual sub-lines (`>= 1`) occupied by 0-based `zero_based_line`. */
  [[nodiscard]] size_t visual_line_count_for_line(size_t zero_based_line) const;
  /** @brief Moves the primary caret up (`delta_rows < 0`) or down (`delta_rows > 0`) by visual sub-lines when wrapped. */
  bool move_caret_visually(int delta_rows, bool extend_selection);

  /** @brief Configures caret blink interval (`<= 0 ms` disables blinking) and reduced-motion mode. */
  void set_caret_blink_interval(std::chrono::milliseconds interval);
  void set_reduced_motion(bool reduced);
  [[nodiscard]] bool reduced_motion() const noexcept { return m_reducedMotion; }
  [[nodiscard]] bool is_caret_blink_active() const noexcept { return m_blinkTimer.isActive(); }

  /** @brief Selects thin vertical bar (`Insert`) vs character-cell block (`Normal`/`Visual*`) cursor rendering. */
  void set_cursor_style(EditorCursorStyle style);
  [[nodiscard]] EditorCursorStyle cursor_style() const noexcept { return m_cursorStyle; }

  /** @brief Maps a viewport-local pixel position `pos` to a clamped document UTF-8 byte offset. */
  [[nodiscard]] size_t point_to_byte(QPoint pos) const;

  /** @brief Computes the viewport-local caret rectangle for `byte_offset`. */
  [[nodiscard]] QRect byte_to_cursor_rect(size_t byte_offset) const;

  /** @brief Maps a 0-based UTF-8 `byte_col` on `line` to its document-space visual X coordinate (accounting for inlay pills). */
  [[nodiscard]] qreal byte_to_visual_x(size_t line, size_t byte_col) const;

  /** @brief Maps a document-space visual X coordinate `doc_x` on `line` back to a 0-based UTF-8 byte column. */
  [[nodiscard]] size_t visual_x_to_byte(size_t line, qreal doc_x) const;

  /** @brief Returns total document-space visual width of `line` (natural text width plus active inlay pills). */
  [[nodiscard]] qreal line_visual_width(size_t line) const;

  /// @name Non-destructive LSP Inlay Hints
  /// @{

  /** @brief Enables or disables rendering of virtual LSP inlay-hint pills. */
  void set_inlay_hints_enabled(bool enabled);
  [[nodiscard]] bool inlay_hints_enabled() const noexcept { return m_inlayHintsEnabled; }

  /** @brief Temporarily suppresses inlay hints while ZEN mode is active (when configured). */
  void set_inlay_hints_zen_suppressed(bool suppressed);
  [[nodiscard]] bool inlay_hints_zen_suppressed() const noexcept { return m_inlayZenSuppressed; }

  /** @brief Replaces all virtual inlay hints in `[start_line, end_line]` with `hints`. */
  void set_inlay_hints_for_range(size_t start_line,
                                 size_t end_line,
                                 const std::vector<EditorInlayHint>& hints);

  /** @brief Replaces the entire viewport inlay-hint set with `hints`. */
  void set_inlay_hints(const std::vector<EditorInlayHint>& hints);

  /** @brief Clears all cached virtual inlay hints. */
  void clear_inlay_hints();

  /** @brief Updates 0-based lines where active debugger variable lenses suppress overlapping inlay pills. */
  void set_inlay_suppressed_lines(std::unordered_set<size_t> lines);

  /** @brief Returns active (unsuppressed) inlay hints on 0-based `line`, or empty if disabled/suppressed. */
  [[nodiscard]] std::vector<EditorInlayHint> effective_inlay_hints_for_line(size_t line) const;

  /** @brief Returns the tooltip of an inlay pill under viewport-local position `vp_pos`, or empty string. */
  [[nodiscard]] QString inlay_hint_tooltip_at(QPoint vp_pos) const;

  /// @}

  /// @name LSP Semantic Token Modifiers & Inactive Preprocessor Dimming
  /// @{

  /** @brief Enables or disables LSP semantic token modifier styling and inactive `#if 0` / `#ifdef` dimming. */
  void set_semantic_highlighting_enabled(bool enabled);
  [[nodiscard]] bool semantic_highlighting_enabled() const noexcept { return m_semanticHighlightingEnabled; }

  /** @brief Controls whether LSP semantic tokens layer over Tree-sitter/syntax tokens (`true`) or yield to them (`false`). */
  void set_prefer_lsp_semantic(bool prefer);
  [[nodiscard]] bool prefer_lsp_semantic() const noexcept { return m_preferLspSemantic; }

  /** @brief Applies decoded LSP semantic tokens (full document or scoped `[range_start_line, range_end_line]`). */
  void apply_semantic_tokens(const QVector<core::LspSemanticToken>& tokens,
                             bool is_range = false,
                             size_t range_start_line = 0,
                             size_t range_end_line = 0);

  /** @brief Clears all cached LSP semantic token overlays. */
  void clear_semantic_tokens();

  /** @brief Replaces the 0-based inactive preprocessor line set (`~45%` alpha foreground dimming). */
  void set_inactive_lines(std::unordered_set<size_t> lines);

  /** @brief Replaces inactive preprocessor lines from `clangd` `textDocument/inactiveRegions` ranges. */
  void set_inactive_ranges(const QVector<core::LspRange>& ranges);

  /** @brief Clears all inactive preprocessor line dimming ranges. */
  void clear_inactive_lines();

  /** @brief Returns true if 0-based `line` is currently dimmed as an inactive preprocessor region. */
  [[nodiscard]] bool is_line_inactive(size_t line) const noexcept {
    return m_layoutCache.is_line_inactive_effective(line);
  }

  /** @brief Builds the theme-polarity-aware `QTextCharFormat` overlay for `token`. */
  [[nodiscard]] QTextCharFormat build_semantic_token_format(
      const core::LspSemanticToken& token) const;

  /// @name Rainbow Brackets & Visible Whitespace Glyphs
  /// @{
  struct RainbowBracketSpan {
    size_t line = 0;
    size_t byte_col = 0;
    int depth = 0;
    bool unmatched = false;
  };
  enum class WhitespaceKind : uint8_t { Space = 0, Tab = 1 };
  struct WhitespaceMarker {
    size_t byte_col = 0;
    WhitespaceKind kind = WhitespaceKind::Space;
    bool trailing = false;
  };

  /** @brief Enables or disables theme-adaptive Rainbow Brackets depth coloring. */
  void set_rainbow_brackets_enabled(bool enabled);
  [[nodiscard]] bool rainbow_brackets_enabled() const noexcept { return m_rainbowBracketsEnabled; }

  /** @brief Enables or disables rendering of subtle space dots and tab arrows on visible lines. */
  void set_show_whitespace(bool enabled);
  [[nodiscard]] bool show_whitespace() const noexcept { return m_showWhitespace; }

  /** @brief Classifies nested `()`, `[]`, `{}` bracket depths while skipping string/comment literals. */
  [[nodiscard]] static std::vector<RainbowBracketSpan> classify_rainbow_brackets(
      const std::vector<std::string>& lines);

  /** @brief Resolves a contrast-safe foreground color for bracket nesting `depth` or unmatched closers. */
  [[nodiscard]] static QColor rainbow_bracket_color(int depth,
                                                    bool unmatched,
                                                    const EditorViewportPalette& palette);

  /** @brief Classifies spaces and tabs on a single UTF-8 line, flagging trailing whitespace. */
  [[nodiscard]] static std::vector<WhitespaceMarker> classify_line_whitespace(std::string_view utf8);
  /// @}

  /// @}

  /** @brief Scrolls pixel scrollbars minimally so the primary caret is fully visible in `viewport()`. */
  void ensure_primary_caret_visible();

  /** @brief Returns the 0-based index of the first visible line at the current vertical pixel scroll. */
  [[nodiscard]] size_t first_visible_line() const;

  /** @brief Returns the 0-based index of the last visible line at the current vertical pixel scroll. */
  [[nodiscard]] size_t last_visible_line() const;

  /** @brief Maps a 0-based real buffer line to its 0-based visual row (accounting for `virt_lines`). */
  [[nodiscard]] size_t buffer_line_to_visual_row(size_t zero_based_line) const;

  /** @brief Maps a 0-based visual row to its owning 0-based real buffer line (`*is_virtual_out` true for `virt_lines`). */
  [[nodiscard]] size_t visual_row_to_buffer_line(size_t visual_row,
                                                 bool* is_virtual_out = nullptr,
                                                 size_t* virt_line_index_out = nullptr) const;

  /** @brief Total visual rows (`line_count() - hidden_fold_lines + visible_virtual_lines()`). */
  [[nodiscard]] size_t total_visual_rows() const noexcept;

  /** @brief Recomputes scrollbars and repaints after external anchor, fold, or `virt_lines` updates. */
  void refresh_virtual_layout();

  /** @brief Jumps to 0-based `(zero_based_line, byte_col)`, unfolding any collapsed fold hiding `zero_based_line`. */
  void jump_to_line(size_t zero_based_line, size_t byte_col = 0);

  /** @brief Returns the inline `... (N lines)` summary badge text for a collapsed header `zero_based_line` (empty if expanded). */
  [[nodiscard]] QString collapsed_fold_badge_text(size_t zero_based_line) const;

  /** @brief Returns the horizontal advance (including padding/gap) of the inline collapsed fold badge on `zero_based_line` (`0.0` if expanded). */
  [[nodiscard]] qreal collapsed_fold_badge_width(size_t zero_based_line) const;

  /** @brief Exposes the underlying `TextLayoutCache` for syntax/diagnostic format attachment and tests. */
  [[nodiscard]] TextLayoutCache& layout_cache() noexcept { return m_layoutCache; }
  [[nodiscard]] const TextLayoutCache& layout_cache() const noexcept { return m_layoutCache; }

  /** @brief Reserves `width_px` on the left side of the scroll area for an attached `EditorGutter`. */
  void set_left_gutter_margin(int width_px) {
    const int target = width_px > 0 ? width_px : 0;
    if (viewportMargins().left() != target) {
      setViewportMargins(target, 0, 0, 0);
      if (m_wordWrapEnabled) recompute_wrap_layout();
    }
  }

  /** @brief Returns top and left document padding in pixels so attached gutters/overlays align. */
  [[nodiscard]] qreal top_padding_px() const noexcept { return m_topPaddingPx; }
  [[nodiscard]] qreal left_padding_px() const noexcept { return m_leftPaddingPx; }

  using OverlayPainter = std::function<void(QPainter&, const QRect&)>;
  /** @brief Installs an optional post-pass painter invoked at the end of `paintEvent`. */
  void set_overlay_painter(OverlayPainter painter) { m_overlayPainter = std::move(painter); }

  using StickyScopeExtractor =
      std::function<std::vector<core::editor::StickyScopeRange>(const core::editor::PieceTable&)>;
  /** @brief Installs a language-aware sticky scope extractor (defaults to `StickyScopeResolver::extract_scopes`). */
  void set_sticky_scope_extractor(StickyScopeExtractor extractor);

  /** @brief Enables or disables pinned sticky scope headers at the top of the viewport. */
  void set_sticky_scroll_enabled(bool enabled);
  [[nodiscard]] bool sticky_scroll_enabled() const noexcept { return m_stickyScrollEnabled; }

  /** @brief Sets the maximum number of pinned sticky scope header rows (default 4). */
  void set_max_sticky_lines(size_t max_lines);

  /** @brief Returns the currently pinned sticky scope headers resolved for the latest paint. */
  [[nodiscard]] const std::vector<core::editor::StickyScopeHeader>& active_sticky_headers() const noexcept {
    return m_activeStickyHeaders;
  }

  /** @brief Returns the pixel height currently occupied by pinned sticky scope headers (`0` if none). */
  [[nodiscard]] int sticky_header_height_px() const noexcept;

  /** @brief Handles a left-click in viewport coordinates, jumping to the clicked sticky scope line if hit. */
  bool handle_sticky_header_click(QPoint vp_pos);

  /** @brief Enables per-pane independent `SelectionSet` tracking when sharing one `BufferEngine` across split views. */
  void set_independent_selections(bool enabled);
  [[nodiscard]] bool has_independent_selections() const noexcept { return m_independentSelections; }

  /** @brief Returns the active `SelectionSet` for this viewport (per-pane when independent, else `m_buffer->selections()`). */
  [[nodiscard]] const core::editor::SelectionSet& active_selections() const noexcept;
  [[nodiscard]] core::editor::SelectionSet& local_selections() noexcept { return m_localSelections; }

  /** @brief Loads this pane's `local_selections()` into `m_buffer` prior to executing an edit. */
  void push_local_selections_to_engine();

  /** @brief Captures `m_buffer->selections()` back into this pane's `local_selections()` after an edit. */
  void pull_local_selections_from_engine();

  /** @brief Guards a local edit so `handle_buffer_change` does not double-shift this pane's own cursors. */
  void set_suppress_delta_shift(bool suppress) noexcept { m_suppressDeltaShift = suppress; }
  [[nodiscard]] bool is_suppressing_delta_shift() const noexcept { return m_suppressDeltaShift; }

 signals:
  /** @brief Emitted when a user clicks a pinned sticky scope header to jump to `zero_based_line`. */
  void stickyHeaderClicked(size_t zero_based_line);

 protected:
  bool viewportEvent(QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void scrollContentsBy(int dx, int dy) override;
  void resizeEvent(QResizeEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;

 private:
  void handle_buffer_change(const core::editor::BufferChangeEvent& event);
  void update_scrollbars();
  void refresh_blink_state();
  void repaint_carets();
  void refresh_sticky_headers();
  void paint_sticky_headers(QPainter& painter);
  void paint_edge_column_background(QPainter& painter, const QRect& clip_rect) const;
  void reapply_cached_semantic_tokens();
  void shift_semantic_tokens_for_change(const core::editor::BufferChangeEvent& event);
  void refresh_rainbow_brackets();
  void paint_line_whitespace(QPainter& painter,
                             size_t line,
                             QTextLayout& layout,
                             qreal base_x_vp,
                             qreal y_top_vp,
                             qreal line_h) const;

  struct PositionedInlayPill {
    QString label;
    QString tooltip;
    size_t anchor_byte_col = 0;
    qreal raw_anchor_x = 0.0;
    qreal visual_start_x = 0.0;
    qreal pill_draw_x = 0.0;
    qreal pill_width = 0.0;
    qreal total_advance = 0.0;
    InlayHintKind kind = InlayHintKind::Unspecified;
  };

  [[nodiscard]] QFont inlay_pill_font() const;
  [[nodiscard]] std::vector<PositionedInlayPill> compute_line_inlay_pills(size_t line) const;
  [[nodiscard]] qreal paint_line_with_inlay_hints(QPainter& painter,
                                                  size_t line,
                                                  QTextLayout& layout,
                                                  qreal base_x_vp,
                                                  qreal y_top_vp,
                                                  qreal line_h) const;

  core::editor::BufferEngine* m_buffer = nullptr;
  core::editor::BufferEngine::ChangeListenerId m_listenerId = 0;
  mutable TextLayoutCache m_layoutCache;
  EditorViewportPalette m_palette;
  QTimer m_blinkTimer;
  std::chrono::milliseconds m_blinkInterval = std::chrono::milliseconds(530);
  bool m_reducedMotion = false;
  bool m_caretVisible = true;
  EditorCursorStyle m_cursorStyle = EditorCursorStyle::Bar;
  bool m_stickyScrollEnabled = true;
  bool m_independentSelections = false;
  bool m_suppressDeltaShift = false;
  core::editor::SelectionSet m_localSelections;
  size_t m_maxStickyLines = core::editor::StickyScopeResolver::kDefaultMaxStickyLines;
  StickyScopeExtractor m_stickyScopeExtractor;
  std::vector<core::editor::StickyScopeHeader> m_activeStickyHeaders;
  std::vector<core::editor::StickyScopeRange> m_cachedStickyScopes;
  uint64_t m_stickyScopesRevision = 0;
  bool m_stickyScopesValid = false;
  uint64_t m_stickyCacheRevision = 0;
  size_t m_stickyCacheFirstLine = 0;
  size_t m_stickyCacheMaxLines = 0;
  bool m_stickyCacheValid = false;
  qreal m_leftPaddingPx = 6.0;
  qreal m_rightPaddingPx = 24.0;
  qreal m_topPaddingPx = 7.0;
  qreal m_bottomPaddingPx = 12.0;
  mutable qreal m_maxKnownWidthPx = 0.0;
  OverlayPainter m_overlayPainter;
  std::unordered_map<size_t, std::vector<EditorInlayHint>> m_inlayHintsByLine;
  std::unordered_set<size_t> m_inlaySuppressedLines;
  std::unordered_map<size_t, std::vector<core::LspSemanticToken>> m_semanticTokensByLine;
  bool m_inlayHintsEnabled = true;
  bool m_inlayZenSuppressed = false;
  bool m_semanticHighlightingEnabled = true;
  bool m_preferLspSemantic = true;
  bool m_rainbowBracketsEnabled = false;
  bool m_showWhitespace = false;
  void recompute_wrap_layout();
  void ensure_wrap_prefix_fresh() const;
  [[nodiscard]] size_t visual_row_to_buffer_line_sub(size_t visual_row,
                                                     size_t* sub_line_out,
                                                     bool* is_virtual_out = nullptr,
                                                     size_t* virt_line_index_out = nullptr) const;

  int m_edgeColumn = 80;
  bool m_showEdgeColumnLine = false;
  QColor m_edgeColumnLineColor;
  bool m_wordWrapEnabled = false;
  mutable bool m_wrapPrefixDirty = true;
  mutable std::vector<size_t> m_wrapPrefixRows;
};

}  // namespace gridlock::ui::editor
