/**
 * @file EditorGutter.hpp
 * @brief `QPainter`-rendered editor gutter synchronized with `EditorViewport`, `BufferEngine`,
 *        and `AnchorStore` for 1-based line numbers, breakpoints, and MPI rank execution badges.
 */

#pragma once

#include "EditorViewport.hpp"
#include "core/editor/AnchorStore.hpp"
#include "core/editor/BufferEngine.hpp"

#include <QColor>
#include <QFont>
#include <QPointer>
#include <QSize>
#include <QWidget>

#include <cstddef>
#include <vector>

namespace gridlock::ui::editor {

/**
 * @struct RankLocation
 * @brief Describes an MPI rank paused at a 0-based source `line` for gutter badge rendering.
 */
struct RankLocation {
  size_t line = 0;              ///< 0-based source line index.
  int rank_id = 0;              ///< MPI rank index (`0 .. N-1`).
  bool is_active_rank = false;  ///< True when this rank is currently focused in the debugger UI.

  constexpr RankLocation() noexcept = default;
  constexpr RankLocation(int rank, size_t ln, bool active = false) noexcept
      : line(ln), rank_id(rank), is_active_rank(active) {}

  constexpr bool operator==(const RankLocation&) const noexcept = default;
};

/**
 * @struct EditorGutterPalette
 * @brief Theme-ready color tokens used by `EditorGutter`.
 */
struct EditorGutterPalette {
  QColor background = {0x11, 0x14, 0x1B};
  QColor active_line_bg = {0x1E, 0x24, 0x32};
  QColor border = {0x26, 0x2C, 0x3A};
  QColor line_number_fg = {0x5C, 0x63, 0x70};
  QColor active_line_fg = {0xDC, 0xE2, 0xF0};
  QColor breakpoint_fill = {0xE0, 0x52, 0x52};
  QColor active_rank_bg = {0xE5, 0xC0, 0x7B};
  QColor active_rank_fg = {0x14, 0x17, 0x1F};
  QColor inactive_rank_bg = {0x2C, 0x42, 0x5E};
  QColor inactive_rank_fg = {0xD6, 0xE2, 0xF0};
  QColor lightbulb_fg = {0x61, 0xAF, 0xEF};
  QColor preferred_lightbulb_fg = {0xF5, 0x9E, 0x0B};
  QColor fold_chevron_fg = {0x7C, 0x86, 0x99};
  QColor fold_chevron_active_fg = {0x61, 0xAF, 0xEF};
};

/**
 * @struct CodeActionBulbLine
 * @brief Describes an available LSP quick-fix/code-action lightbulb on a 0-based buffer `line`.
 */
struct CodeActionBulbLine {
  size_t line = 0;
  bool is_preferred = false;

  constexpr bool operator==(const CodeActionBulbLine&) const noexcept = default;
};

/**
 * @class EditorGutter
 * @brief Left margin widget rendering line numbers, `AnchorStore`-tracked breakpoints, and rank pills.
 *
 * @par Coordinate & Layout Invariants
 * Maps 0-based `BufferEngine` lines to viewport pixel Y coordinates via `EditorViewport::first_visible_line()`,
 * `line_height_px()`, and `vertical_scroll_offset()`. Reserves distinct horizontal lanes for the
 * breakpoint/logpoint glyph, 1-based line number digits, and MPI rank execution pills (`RankLocation`),
 * updating `EditorViewport::setViewportMargins()` whenever digit count or active rank count changes.
 */
class EditorGutter : public QWidget {
  Q_OBJECT

 public:
  explicit EditorGutter(QWidget* parent = nullptr);
  EditorGutter(EditorViewport* viewport,
               core::editor::BufferEngine* buffer,
               QWidget* parent = nullptr);
  ~EditorGutter() override;

  /** @brief Binds the gutter to `viewport` and `buffer`, setting left viewport margins and listeners. */
  void attach_to(EditorViewport* viewport, core::editor::BufferEngine* buffer);

  /** @brief Updates gutter colors and schedules a repaint. */
  void set_palette_colors(const EditorGutterPalette& palette);
  [[nodiscard]] const EditorGutterPalette& palette_colors() const noexcept { return m_palette; }

  /// @name Breakpoints (AnchorStore-backed)
  /// @{

  /** @brief Toggles a breakpoint at 0-based `line` and emits `breakpointToggled(line, enabled)`. */
  bool toggle_breakpoint(size_t line);
  /// @brief Returns true if 0-based `line` has an active breakpoint anchor.
  [[nodiscard]] bool has_breakpoint(size_t line) const;
  /// @brief Returns all 0-based lines carrying active breakpoints.
  [[nodiscard]] std::vector<size_t> breakpoint_lines() const;
  /// @brief Removes all breakpoint anchors from the gutter.
  void clear_breakpoints();
  /// @brief Replaces the set of 0-based lines styled as logpoints.
  void set_logpoint_lines(std::vector<size_t> lines);
  /// @brief Returns all 0-based lines styled as logpoints.
  [[nodiscard]] std::vector<size_t> logpoint_lines() const;

  /// @}

  /// @name Multi-rank MPI execution badges (AnchorStore-backed)
  /// @{

  /// @brief Updates MPI rank execution badges anchored to 0-based source lines.
  void set_rank_locations(std::vector<RankLocation> ranks);
  /// @brief Clears all MPI rank execution badges.
  void clear_rank_locations();
  /// @brief Returns the currently displayed MPI rank execution badges.
  [[nodiscard]] std::vector<RankLocation> rank_locations() const;

  /// @}

  /// @name LSP Code Action Lightbulbs (AnchorStore-backed)
  /// @{

  /// @brief Updates 0-based lines carrying a `QtAwesome` lightbulb indicator (`is_preferred` highlighted).
  void set_code_action_lines(std::vector<CodeActionBulbLine> bulbs);
  /// @brief Clears all code-action lightbulb indicators.
  void clear_code_action_lines();
  /// @brief Returns true if 0-based `line` has a code-action lightbulb indicator.
  [[nodiscard]] bool has_code_action_bulb(size_t line, bool* is_preferred_out = nullptr) const;
  /// @brief Returns all active 0-based code-action lightbulb entries.
  [[nodiscard]] std::vector<CodeActionBulbLine> code_action_lines() const;
  /// @brief Returns the center point in gutter-local coordinates for clicking the lightbulb lane on `line`.
  [[nodiscard]] QPoint lightbulb_click_point(size_t line) const;

  /// @}

  /** @brief Returns the center point in gutter-local coordinates for clicking the breakpoint lane on `line`. */
  [[nodiscard]] QPoint breakpoint_click_point(size_t line) const;

  /** @brief Returns the center point in gutter-local coordinates for clicking the fold chevron lane on `line`. */
  [[nodiscard]] QPoint fold_click_point(size_t line) const;

  /** @brief Recomputes gutter width/margins and schedules a repaint after `FoldTree` updates. */
  void refresh_folds();

  [[nodiscard]] QSize sizeHint() const override;

 signals:
  void breakpointToggled(size_t line, bool enabled);
  void codeActionBulbClicked(size_t line, QPoint globalPos);
  void foldToggled(size_t line, bool collapsed);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;

 private:
  struct TrackedRank {
    int rank_id = 0;
    bool is_active_rank = false;
    core::editor::AnchorId anchor_id = core::editor::kInvalidAnchorId;
  };

  struct TrackedBulb {
    core::editor::AnchorId anchor_id = core::editor::kInvalidAnchorId;
    bool is_preferred = false;
  };

  void clear_owned_anchors();
  void detach_buffer_listener();
  void handle_buffer_change(const core::editor::BufferChangeEvent& event);
  [[nodiscard]] int compute_gutter_width() const;
  [[nodiscard]] int compute_rank_lane_width() const;
  [[nodiscard]] int compute_lightbulb_lane_width() const noexcept;
  [[nodiscard]] int compute_fold_lane_width() const noexcept;
  [[nodiscard]] QFont rank_pill_font() const;
  void sync_geometry_and_margins();
  [[nodiscard]] qreal line_height_px() const;
  [[nodiscard]] qreal top_padding_px() const;
  [[nodiscard]] int scroll_y_px() const;

  QPointer<EditorViewport> m_viewport;
  core::editor::BufferEngine* m_buffer = nullptr;
  core::editor::BufferEngine::ChangeListenerId m_listenerId = 0;
  EditorGutterPalette m_palette;
  std::vector<core::editor::AnchorId> m_breakpointAnchors;
  std::vector<core::editor::AnchorId> m_logpointAnchors;
  std::vector<TrackedRank> m_rankEntries;
  std::vector<TrackedBulb> m_codeActionBulbs;
  int m_cachedWidth = 44;
};

}  // namespace gridlock::ui::editor
