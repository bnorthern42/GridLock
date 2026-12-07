/**
 * @file EventPointVisuals.hpp
 * @brief Shared shape-by-event-type and color-by-rank visual renderer used identically
 *        by the source editor gutter (`SourceCodeView`) and `ExecutionControlDock`.
 */

#pragma once

#include "../../../core/execution_control/EventPointTypes.hpp"

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointF>
#include <QString>
#include <QVector>

#include <cstdint>

namespace gridlock::ui {

/** @brief Geometric glyph shape encoding the event point category. */
enum class EventPointShape {
  Circle = 0,     ///< Breakpoint (`●`)
  Diamond,        ///< Timepoint `T0` / `T1` (`◆`)
  Triangle,       ///< Catchpoint (`▲`)
  RoundedSquare,  ///< Watchpoint (`■`)
  Hexagon,        ///< Tracepoint / Logpoint / MPI Event (`⬡`)
};

/** @brief Rank-scoped color specification for event point rendering. */
struct EventPointColorStyle {
  QColor fill;
  QColor border;
  bool isSubsetAccent = false;  ///< True for multi-rank ranges/lists (draws dual-ring halo).
  bool isAllRanks = true;       ///< True when targeting `All` ranks (`#38BDF8` sky/cyan).
  int primaryRank = -1;         ///< Primary rank ID when rank-scoped, or `-1` for `All`.
};

/** @brief Renderable descriptor for one event point stacked on a source gutter line. */
struct GutterEventMarker {
  uint64_t eventPointId = 0;
  QString displayCode;
  core::execution::EventPointType type = core::execution::EventPointType::SourceBreakpoint;
  core::execution::TriggerScope scope;
  bool enabled = true;
  bool dashedBorder = false;
  bool conditionalDot = false;
  QString badgeText;
  QString tooltipLine;
};

/** @brief Horizontal pitch in pixels between side-by-side event markers on the same line. */
inline constexpr int kGutterMarkerPitchPx = 15;
inline constexpr int kDefaultGutterMinWidthPx = 28;
inline constexpr int kDefaultGutterMaxWidthPx = 72;
inline constexpr int kMinAllowedGutterWidthPx = 20;
inline constexpr int kMaxAllowedGutterMinPx = 64;
inline constexpr int kMaxAllowedGutterMaxPx = 160;

/** @brief Maps an `EventPointType` to its canonical geometric shape. */
[[nodiscard]] EventPointShape shapeForEventPointType(core::execution::EventPointType type) noexcept;

/** @brief Returns the canonical Unicode symbol for an `EventPointShape`. */
[[nodiscard]] QString unicodeGlyphForShape(EventPointShape shape);

/** @brief Returns the deterministic GridLock rank palette color for `rankId` (`>= 0`). */
[[nodiscard]] QColor rankColor(int rankId);

/** @brief Returns the canonical `All`-ranks sky/cyan color (`#38BDF8`). */
[[nodiscard]] QColor allRanksColor() noexcept;

/** @brief Resolves fill, border, and subset accent colors from an event point's `TriggerScope`. */
[[nodiscard]] EventPointColorStyle colorStyleForScope(const core::execution::TriggerScope& scope);

/** @brief Convenience overload resolving color style from a legacy `rankFilter` (`< 0` = All). */
[[nodiscard]] EventPointColorStyle colorStyleForLegacyRank(int rankFilter);

/** @brief Builds the `QPainterPath` for `shape` centered at `center` with half-extent `radius`. */
[[nodiscard]] QPainterPath buildEventPointShapePath(EventPointShape shape,
                                                    const QPointF& center,
                                                    qreal radius);

/**
 * @brief Renders a single event point glyph with shape-by-type and color-by-rank styling.
 *        Disabled points render as crisp hollow outlines; subset scopes draw a dual-ring halo.
 */
void paintEventPointGlyph(QPainter& painter,
                          const QPointF& center,
                          qreal radius,
                          EventPointShape shape,
                          const EventPointColorStyle& colorStyle,
                          bool enabled,
                          const QFont& baseFont,
                          const QString& badgeText = QString(),
                          bool dashedBorder = false,
                          bool conditionalDot = false);

/**
 * @brief Computes how many horizontal marker slots fit inside `iconLaneW` pixels.
 */
[[nodiscard]] int gutterMarkerSlotCapacity(int iconLaneW) noexcept;

/**
 * @brief Computes the clamped marker lane width for `peakMarkersOnLine` given user bounds.
 */
[[nodiscard]] int computeDynamicGutterLaneWidth(int peakMarkersOnLine,
                                                int minWidthPx,
                                                int maxWidthPx) noexcept;

/**
 * @brief Paints one or more event markers side-by-side in `[0, iconLaneW]` at vertical center `cy`,
 *        collapsing excess markers into a `+N` overflow badge when `markers.size()` exceeds capacity.
 * @return Number of markers collapsed into the `+N` overflow badge (`0` if all markers fit).
 */
int paintGutterEventMarkerRow(QPainter& painter,
                              const QVector<GutterEventMarker>& markers,
                              int iconLaneW,
                              qreal cy,
                              const QFont& baseFont);

/** @brief Formats a rich multi-line tooltip summarizing all markers on a gutter line. */
[[nodiscard]] QString buildGutterMultiMarkerTooltip(int lineOneBased,
                                                    const QVector<GutterEventMarker>& markers);

/** @brief Renders a crisp `pxSize x pxSize` pixmap for Execution Control Center tables/headers. */
[[nodiscard]] QPixmap buildEventPointPixmap(EventPointShape shape,
                                            const EventPointColorStyle& colorStyle,
                                            bool enabled,
                                            const QString& badgeText = QString(),
                                            int pxSize = 18);

/** @brief Renders a `QIcon` wrapping `buildEventPointPixmap(...)`. */
[[nodiscard]] QIcon buildEventPointIcon(EventPointShape shape,
                                        const EventPointColorStyle& colorStyle,
                                        bool enabled,
                                        const QString& badgeText = QString(),
                                        int pxSize = 18);

}  // namespace gridlock::ui
