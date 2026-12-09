/**
 * @file EventPointVisuals.cpp
 * @brief Shared geometric event-point glyph and MPI-rank color rendering implementation.
 */

#include "EventPointVisuals.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <QPen>
#include <QPolygonF>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace gridlock::ui {

namespace {

using core::execution::EventPointType;
using core::execution::TriggerScope;
using core::execution::TriggerScopeKind;

[[nodiscard]] QColor contrastInkForFill(const QColor& fill) {
  const double luma = 0.2126 * fill.red() + 0.7152 * fill.green() + 0.0722 * fill.blue();
  return (luma > 152.0) ? QColor(QStringLiteral("#0F172A")) : QColor(QStringLiteral("#FFFFFF"));
}

}  // namespace

EventPointShape shapeForEventPointType(EventPointType type) noexcept {
  switch (type) {
    case EventPointType::SourceBreakpoint:
    case EventPointType::SymbolicBreakpoint:
      return EventPointShape::Circle;
    case EventPointType::Timepoint:
      return EventPointShape::Diamond;
    case EventPointType::Catchpoint:
      return EventPointShape::Triangle;
    case EventPointType::Watchpoint:
      return EventPointShape::RoundedSquare;
    case EventPointType::Tracepoint:
    case EventPointType::MpiEvent:
      return EventPointShape::Hexagon;
  }
  return EventPointShape::Circle;
}

QString unicodeGlyphForShape(EventPointShape shape) {
  switch (shape) {
    case EventPointShape::Circle:
      return QStringLiteral("\u25CF");  // ●
    case EventPointShape::Diamond:
      return QStringLiteral("\u25C6");  // ◆
    case EventPointShape::Triangle:
      return QStringLiteral("\u25B2");  // ▲
    case EventPointShape::RoundedSquare:
      return QStringLiteral("\u25A0");  // ■
    case EventPointShape::Hexagon:
      return QStringLiteral("\u2B21");  // ⬡
  }
  return QStringLiteral("\u25CF");
}

QColor rankColor(int rankId) {
  if (rankId < 0) return allRanksColor();
  static const QColor kPalette[8] = {
      QColor(QStringLiteral("#06B6D4")),  // Rank 0: Cyan
      QColor(QStringLiteral("#F59E0B")),  // Rank 1: Amber
      QColor(QStringLiteral("#10B981")),  // Rank 2: Emerald
      QColor(QStringLiteral("#A855F7")),  // Rank 3: Purple
      QColor(QStringLiteral("#EC4899")),  // Rank 4: Pink
      QColor(QStringLiteral("#84CC16")),  // Rank 5: Lime
      QColor(QStringLiteral("#3B82F6")),  // Rank 6: Blue
      QColor(QStringLiteral("#F97316")),  // Rank 7: Orange
  };
  return (rankId < 8) ? kPalette[rankId]
                      : QColor::fromHsl((45 + rankId * 137) % 330 + 20, 215, 135);
}

QColor allRanksColor() noexcept {
  return QColor(QStringLiteral("#38BDF8"));
}

EventPointColorStyle colorStyleForScope(const TriggerScope& scope) {
  EventPointColorStyle style;
  const auto& pal = core::ThemeManager::activePalette();
  style.border = pal.isDark ? QColor(QStringLiteral("#F8FAFC")) : QColor(QStringLiteral("#1E293B"));
  switch (scope.kind) {
    case TriggerScopeKind::AllRanks:
      style.fill = allRanksColor();
      style.isAllRanks = true;
      style.isSubsetAccent = false;
      style.primaryRank = -1;
      return style;
    case TriggerScopeKind::RankList:
      if (scope.ranks.isEmpty()) {
        style.fill = allRanksColor();
        style.isAllRanks = true;
        return style;
      }
      style.primaryRank = (std::max)(0, scope.ranks.front());
      style.fill = rankColor(style.primaryRank);
      style.isAllRanks = false;
      style.isSubsetAccent = (scope.ranks.size() > 1);
      return style;
    case TriggerScopeKind::RankRange: {
      const int lo = (std::max)(0, (std::min)(scope.rangeStart, scope.rangeEnd));
      const int hi = (std::max)(lo, (std::max)(scope.rangeStart, scope.rangeEnd));
      style.primaryRank = lo;
      style.fill = rankColor(lo);
      style.isAllRanks = false;
      style.isSubsetAccent = (hi > lo);
      return style;
    }
    case TriggerScopeKind::CurrentThread:
      style.primaryRank = (std::max)(0, scope.targetRank);
      style.fill = rankColor(style.primaryRank);
      style.isAllRanks = false;
      style.isSubsetAccent = false;
      return style;
  }
  style.fill = allRanksColor();
  return style;
}

EventPointColorStyle colorStyleForLegacyRank(int rankFilter) {
  return colorStyleForScope(TriggerScope::fromLegacyRankFilter(rankFilter));
}

QPainterPath buildEventPointShapePath(EventPointShape shape,
                                      const QPointF& center,
                                      qreal radius) {
  QPainterPath path;
  const qreal cx = center.x();
  const qreal cy = center.y();
  switch (shape) {
    case EventPointShape::Circle:
      path.addEllipse(center, radius, radius);
      break;
    case EventPointShape::Diamond: {
      const qreal d = radius * 1.12;
      QPolygonF poly({QPointF(cx, cy - d), QPointF(cx + d, cy),
                      QPointF(cx, cy + d), QPointF(cx - d, cy)});
      path.addPolygon(poly);
      path.closeSubpath();
      break;
    }
    case EventPointShape::Triangle: {
      const qreal topY = cy - radius * 1.05;
      const qreal botY = cy + radius * 0.92;
      const qreal halfW = radius * 1.08;
      QPolygonF poly({QPointF(cx, topY), QPointF(cx + halfW, botY), QPointF(cx - halfW, botY)});
      path.addPolygon(poly);
      path.closeSubpath();
      break;
    }
    case EventPointShape::RoundedSquare: {
      const qreal s = radius * 0.96;
      path.addRoundedRect(QRectF(cx - s, cy - s, s * 2.0, s * 2.0), 2.3, 2.3);
      break;
    }
    case EventPointShape::Hexagon: {
      QPolygonF poly;
      const qreal r = radius * 1.06;
      for (int i = 0; i < 6; ++i) {
        const double ang = (static_cast<double>(i) * 60.0 - 30.0) * 3.14159265358979323846 / 180.0;
        poly << QPointF(cx + r * std::cos(ang), cy + r * std::sin(ang));
      }
      path.addPolygon(poly);
      path.closeSubpath();
      break;
    }
  }
  return path;
}

void paintEventPointGlyph(QPainter& painter,
                          const QPointF& center,
                          qreal radius,
                          EventPointShape shape,
                          const EventPointColorStyle& colorStyle,
                          bool enabled,
                          const QFont& baseFont,
                          const QString& badgeText,
                          bool dashedBorder,
                          bool conditionalDot) {
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);

  if (enabled && colorStyle.isSubsetAccent) {
    const QPainterPath outerHalo = buildEventPointShapePath(shape, center, radius + 1.6);
    painter.setPen(QPen(colorStyle.border, 1.0, Qt::SolidLine));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(outerHalo);
  }

  const QPainterPath shapePath = buildEventPointShapePath(shape, center, radius);
  if (!enabled) {
    painter.setPen(QPen(colorStyle.fill, 1.8, dashedBorder ? Qt::DashLine : Qt::SolidLine,
                        Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(shapePath);
  } else {
    painter.setPen(QPen(colorStyle.border, 1.25, dashedBorder ? Qt::DashLine : Qt::SolidLine,
                        Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(colorStyle.fill);
    painter.drawPath(shapePath);
  }

  QString label = badgeText.trimmed();
  if (label.isEmpty() && !colorStyle.isAllRanks && colorStyle.primaryRank >= 0 &&
      shape != EventPointShape::Triangle) {
    label = QString::number(colorStyle.primaryRank);
  }
  if (!label.isEmpty()) {
    QFont f = baseFont;
    f.setBold(true);
    f.setPixelSize(label.size() >= 2 ? 7 : 8);
    painter.setFont(f);
    painter.setPen(enabled ? contrastInkForFill(colorStyle.fill) : colorStyle.fill);
    const qreal box = radius * 2.1;
    painter.drawText(QRectF(center.x() - box * 0.5, center.y() - box * 0.5, box, box),
                     Qt::AlignCenter, label);
  }

  if (conditionalDot) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(QStringLiteral("#FBBF24")));
    painter.drawEllipse(QPointF(center.x() + radius * 0.72, center.y() - radius * 0.72), 1.7, 1.7);
  }

  painter.restore();
}

int gutterMarkerSlotCapacity(int iconLaneW) noexcept {
  if (iconLaneW <= kDefaultGutterMinWidthPx) return 1;
  return (std::max)(1, 1 + (iconLaneW - kDefaultGutterMinWidthPx) / kGutterMarkerPitchPx);
}

int computeDynamicGutterLaneWidth(int peakMarkersOnLine,
                                  int minWidthPx,
                                  int maxWidthPx) noexcept {
  const int safeMin = std::clamp(minWidthPx, kMinAllowedGutterWidthPx, kMaxAllowedGutterMinPx);
  const int safeMax = std::clamp(maxWidthPx, safeMin, kMaxAllowedGutterMaxPx);
  const int count = (std::max)(1, peakMarkersOnLine);
  const int desired = safeMin + (count - 1) * kGutterMarkerPitchPx;
  return std::clamp(desired, safeMin, safeMax);
}

int paintGutterEventMarkerRow(QPainter& painter,
                              const QVector<GutterEventMarker>& markers,
                              int iconLaneW,
                              qreal cy,
                              const QFont& baseFont) {
  if (markers.isEmpty()) return 0;
  const int slotCap = (std::max)(1, (iconLaneW - 4) / kGutterMarkerPitchPx);
  const bool hasOverflow = (markers.size() > slotCap);
  const int visibleCount = hasOverflow ? (std::max)(1, slotCap - 1) : static_cast<int>(markers.size());
  const int overflowCount = hasOverflow ? (static_cast<int>(markers.size()) - visibleCount) : 0;

  const qreal startX = (visibleCount == 1 && !hasOverflow) ? (iconLaneW * 0.5) : 10.5;
  for (int i = 0; i < visibleCount; ++i) {
    const auto& m = markers[i];
    const qreal cx = startX + static_cast<qreal>(i) * static_cast<qreal>(kGutterMarkerPitchPx);
    paintEventPointGlyph(painter, QPointF(cx, cy), 5.6, shapeForEventPointType(m.type),
                         colorStyleForScope(m.scope), m.enabled, baseFont, m.badgeText,
                         m.dashedBorder, m.conditionalDot);
  }

  if (overflowCount > 0) {
    const qreal badgeX =
        startX + static_cast<qreal>(visibleCount) * static_cast<qreal>(kGutterMarkerPitchPx) - 6.0;
    const QRectF pillRect(badgeX, cy - 6.0, 18.0, 12.0);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(QColor(QStringLiteral("#94A3B8")), 1.0));
    painter.setBrush(QColor(QStringLiteral("#1E293B")));
    painter.drawRoundedRect(pillRect, 3.0, 3.0);
    QFont pf = baseFont;
    pf.setBold(true);
    pf.setPixelSize(8);
    painter.setFont(pf);
    painter.setPen(QColor(QStringLiteral("#F8FAFC")));
    painter.drawText(pillRect, Qt::AlignCenter, QStringLiteral("+%1").arg(overflowCount));
    painter.restore();
  }
  return overflowCount;
}

QString buildGutterMultiMarkerTooltip(int lineOneBased,
                                      const QVector<GutterEventMarker>& markers) {
  if (markers.isEmpty()) return {};
  QStringList lines;
  lines.append(QStringLiteral("Line %1 (%2 event point%3):")
                   .arg(lineOneBased)
                   .arg(markers.size())
                   .arg(markers.size() == 1 ? QString() : QStringLiteral("s")));
  for (const auto& m : markers) {
    if (!m.tooltipLine.trimmed().isEmpty()) {
      lines.append(QStringLiteral("  %1 %2").arg(unicodeGlyphForShape(shapeForEventPointType(m.type)),
                                                 m.tooltipLine.trimmed()));
    } else {
      const QString code = m.displayCode.isEmpty()
                               ? core::execution::eventPointTypeToString(m.type)
                               : m.displayCode;
      lines.append(QStringLiteral("  %1 %2 [Scope: %3]%4")
                       .arg(unicodeGlyphForShape(shapeForEventPointType(m.type)), code,
                            m.scope.toDisplayString(),
                            m.enabled ? QString() : QStringLiteral(" (disabled)")));
    }
  }
  return lines.join(QLatin1Char('\n'));
}

QPixmap buildEventPointPixmap(EventPointShape shape,
                              const EventPointColorStyle& colorStyle,
                              bool enabled,
                              const QString& badgeText,
                              int pxSize) {
  const int sz = (std::max)(12, pxSize);
  QPixmap pm(sz, sz);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  QFont f;
  f.setFamily(QStringLiteral("JetBrains Mono"));
  paintEventPointGlyph(p, QPointF(sz * 0.5, sz * 0.5), sz * 0.36, shape, colorStyle, enabled, f,
                       badgeText);
  p.end();
  return pm;
}

QIcon buildEventPointIcon(EventPointShape shape,
                          const EventPointColorStyle& colorStyle,
                          bool enabled,
                          const QString& badgeText,
                          int pxSize) {
  return QIcon(buildEventPointPixmap(shape, colorStyle, enabled, badgeText, pxSize));
}

}  // namespace gridlock::ui
