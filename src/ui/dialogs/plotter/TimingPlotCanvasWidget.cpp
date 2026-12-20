/**
 * @file TimingPlotCanvasWidget.cpp
 * @brief Pure-QPainter rendering, hover crosshair, and PNG/SVG export for `TimingPlotCanvasWidget`.
 */

#include "TimingPlotCanvasWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#if defined(GRIDLOCK_HAS_QT_SVG) && GRIDLOCK_HAS_QT_SVG
#include <QSvgGenerator>
#endif

#include <algorithm>
#include <cmath>
#include <limits>

namespace gridlock::ui {

namespace {

struct NiceAxis {
  double minVal = 0.0;
  double maxVal = 1.0;
  double step = 0.2;
  int tickCount = 5;
};

double niceStep(double rawStep) {
  if (!std::isfinite(rawStep) || rawStep <= 0.0) return 1.0;
  const double exp10 = std::pow(10.0, std::floor(std::log10(rawStep)));
  const double frac = rawStep / exp10;
  double nice = 1.0;
  if (frac <= 1.0) nice = 1.0;
  else if (frac <= 2.0) nice = 2.0;
  else if (frac <= 2.5) nice = 2.5;
  else if (frac <= 5.0) nice = 5.0;
  else nice = 10.0;
  return nice * exp10;
}

NiceAxis computeNiceYAxis(double minVal, double maxVal, bool includeZero) {
  double lo = includeZero ? (std::min)(0.0, minVal) : minVal;
  double hi = includeZero ? (std::max)(0.0, maxVal) : maxVal;
  if (!std::isfinite(lo) || !std::isfinite(hi) || hi <= lo) {
    lo = 0.0;
    hi = 1.0;
  }
  const double pad = (hi - lo) * 0.08;
  hi += pad;
  if (!includeZero && lo > 0.0) lo = (std::max)(0.0, lo - pad);
  const double step = niceStep((hi - lo) / 5.0);
  const double niceLo = std::floor(lo / step) * step;
  const double niceHi = std::ceil(hi / step) * step;
  const int ticks = std::clamp(static_cast<int>(std::round((niceHi - niceLo) / step)), 2, 10);
  return {niceLo, niceHi, step, ticks};
}

QString formatTickValue(double v) {
  if (std::abs(v) < 1e-12) return QStringLiteral("0");
  const double av = std::abs(v);
  if (av >= 10000.0 || av < 0.001) return QString::number(v, 'e', 2);
  if (av >= 100.0) return QString::number(v, 'f', 1);
  if (av >= 1.0) return QString::number(v, 'f', 2);
  return QString::number(v, 'f', 4);
}

QString elideLabel(const QString& text, int maxChars) {
  if (text.size() <= maxChars) return text;
  if (maxChars <= 3) return text.left(maxChars);
  return text.left(maxChars - 3) + QStringLiteral("...");
}

}  // namespace

TimingPlotCanvasWidget::TimingPlotCanvasWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("TimingPlotCanvasWidget"));
  setMinimumSize(460, 300);
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeChanged, this, [this](const QString&) {
            update();
          });
}

void TimingPlotCanvasWidget::setDataset(const PlotDataset& dataset) {
  m_dataset = dataset;
  m_chartType = dataset.recommendedChartType;
  m_hasHover = false;
  update();
}

void TimingPlotCanvasWidget::setChartType(PlotChartType type) {
  if (m_chartType == type) return;
  m_chartType = type;
  m_hasHover = false;
  update();
}

bool TimingPlotCanvasWidget::isSvgExportAvailable() noexcept {
#if defined(GRIDLOCK_HAS_QT_SVG) && GRIDLOCK_HAS_QT_SVG
  return true;
#else
  return false;
#endif
}

QImage TimingPlotCanvasWidget::renderToImage(const QSize& logicalSize, qreal dpr) const {
  const QSize safeSize((std::max)(240, logicalSize.width()), (std::max)(180, logicalSize.height()));
  const qreal safeDpr = std::clamp(dpr, 1.0, 4.0);
  QImage img(QSize(static_cast<int>(std::round(safeSize.width() * safeDpr)),
                   static_cast<int>(std::round(safeSize.height() * safeDpr))),
             QImage::Format_ARGB32_Premultiplied);
  img.setDevicePixelRatio(safeDpr);
  img.fill(Qt::transparent);

  QPainter painter(&img);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  paintTo(painter, QRectF(0.0, 0.0, safeSize.width(), safeSize.height()), false);
  return img;
}

bool TimingPlotCanvasWidget::renderToPng(const QString& filePath, const QSize& logicalSize,
                                         qreal dpr, QString* errorOut) const {
  if (filePath.trimmed().isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("PNG export path is empty.");
    return false;
  }
  const QImage img = renderToImage(logicalSize, dpr);
  if (img.isNull() || !img.save(filePath, "PNG")) {
    if (errorOut) *errorOut = QStringLiteral("Failed to write PNG image to %1.").arg(filePath);
    return false;
  }
  return true;
}

bool TimingPlotCanvasWidget::renderToSvg(const QString& filePath, const QSize& logicalSize,
                                         QString* errorOut) const {
#if defined(GRIDLOCK_HAS_QT_SVG) && GRIDLOCK_HAS_QT_SVG
  if (filePath.trimmed().isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("SVG export path is empty.");
    return false;
  }
  const QSize safeSize((std::max)(240, logicalSize.width()), (std::max)(180, logicalSize.height()));
  QSvgGenerator gen;
  gen.setFileName(filePath);
  gen.setSize(safeSize);
  gen.setViewBox(QRect(0, 0, safeSize.width(), safeSize.height()));
  gen.setTitle(m_dataset.title.isEmpty() ? QStringLiteral("GridLock Plot") : m_dataset.title);
  gen.setDescription(QStringLiteral("Exported by GridLock Array & Timing Plotter"));

  QPainter painter;
  if (!painter.begin(&gen)) {
    if (errorOut) *errorOut = QStringLiteral("Failed to open SVG generator for %1.").arg(filePath);
    return false;
  }
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  paintTo(painter, QRectF(0.0, 0.0, safeSize.width(), safeSize.height()), false);
  painter.end();
  return true;
#else
  Q_UNUSED(filePath);
  Q_UNUSED(logicalSize);
  if (errorOut) *errorOut = QStringLiteral("SVG export requires Qt6::Svg, which is not enabled in this build.");
  return false;
#endif
}

QColor TimingPlotCanvasWidget::seriesColor(int index, bool isDark) {
  static const char* const kDarkColors[] = {
      "#60A5FA", "#34D399", "#FBBF24", "#F472B6", "#A78BFA", "#22D3EE", "#FB923C", "#F87171"};
  static const char* const kLightColors[] = {
      "#2563EB", "#059669", "#D97706", "#DB2777", "#7C3AED", "#0891B2", "#EA580C", "#DC2626"};
  const int slot = (index >= 0 ? index : 0) % 8;
  return QColor(isDark ? kDarkColors[slot] : kLightColors[slot]);
}

QRectF TimingPlotCanvasWidget::computePlotRect(const QRectF& bounds, bool hasLegend,
                                               bool hasSubtitle) const {
  const QFontMetrics fm(core::ThemeManager::uiFont());
  const qreal lineH = (std::max)(14.0, static_cast<qreal>(fm.height()));
  const qreal topPad = (hasSubtitle ? (lineH * 3.6) : (lineH * 2.6)) + (hasLegend ? (lineH * 1.6) : 0.0);
  const qreal leftPad = (std::max)(74.0, static_cast<qreal>(fm.horizontalAdvance(QStringLiteral("000.00 ms"))) + 18.0);
  const qreal rightPad = (std::max)(24.0, lineH * 1.5);
  const qreal bottomPad = m_dataset.isCategorical() ? (std::max)(72.0, lineH * 4.8)
                                                    : (std::max)(52.0, lineH * 3.4);
  return QRectF(bounds.left() + leftPad, bounds.top() + topPad,
                (std::max)(80.0, bounds.width() - leftPad - rightPad),
                (std::max)(60.0, bounds.height() - topPad - bottomPad));
}

void TimingPlotCanvasWidget::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  paintTo(painter, QRectF(rect()), true);
}

void TimingPlotCanvasWidget::mouseMoveEvent(QMouseEvent* event) {
  if (!event) return;
  m_hoverPos = event->position();
  m_hasHover = true;
  const HoverHit hit = findNearestHover(m_hoverPos, QRectF(rect()));
  if (hit.valid) {
    const QString unitSuffix = hit.unit.isEmpty() ? QString() : QStringLiteral(" %1").arg(hit.unit);
    emit hoverSummaryChanged(QStringLiteral("%1 | %2: %3%4")
                                 .arg(hit.seriesName, hit.xLabel, formatTickValue(hit.yValue), unitSuffix));
  } else {
    emit hoverSummaryChanged(QString());
  }
  update();
}

void TimingPlotCanvasWidget::leaveEvent(QEvent* event) {
  QWidget::leaveEvent(event);
  m_hasHover = false;
  emit hoverSummaryChanged(QString());
  update();
}

TimingPlotCanvasWidget::HoverHit TimingPlotCanvasWidget::findNearestHover(
    const QPointF& pos, const QRectF& bounds) const {
  HoverHit best;
  if (m_dataset.isEmpty()) return best;

  const bool hasLegend = !m_dataset.series.isEmpty();
  const bool hasSub = !m_dataset.subtitle.trimmed().isEmpty();
  const QRectF plotRect = computePlotRect(bounds, hasLegend, hasSub);
  if (!plotRect.contains(pos)) return best;

  double minY = 0.0, maxY = 1.0, minX = 0.0, maxX = 1.0;
  m_dataset.computeYBounds(minY, maxY);
  m_dataset.computeXBounds(minX, maxX);
  const NiceAxis yAxis = computeNiceYAxis(minY, maxY, m_chartType == PlotChartType::Bar);
  const double ySpan = (std::max)(1e-12, yAxis.maxVal - yAxis.minVal);
  const double xSpan = (std::max)(1e-12, maxX - minX);
  const bool categorical = m_dataset.isCategorical();
  const int seriesCount = static_cast<int>(m_dataset.series.size());
  int catCount = 0;
  for (const auto& s : m_dataset.series) catCount = (std::max)(catCount, s.pointCount());
  catCount = (std::max)(1, catCount);

  double bestDistSq = 36.0 * 36.0;
  for (int si = 0; si < seriesCount; ++si) {
    const auto& s = m_dataset.series[si];
    const int n = s.pointCount();
    for (int pi = 0; pi < n; ++pi) {
      const double yv = s.yValues[pi];
      if (!std::isfinite(yv)) continue;
      qreal sx = plotRect.left();
      if (m_chartType == PlotChartType::Bar) {
        const qreal groupW = plotRect.width() / static_cast<qreal>(catCount);
        const qreal usableW = groupW * 0.76;
        const qreal barW = usableW / static_cast<qreal>((std::max)(1, seriesCount));
        const qreal groupLeft = plotRect.left() + pi * groupW + (groupW - usableW) * 0.5;
        sx = groupLeft + (si + 0.5) * barW;
      } else if (categorical) {
        sx = plotRect.left() + (pi + 0.5) * (plotRect.width() / static_cast<qreal>(catCount));
      } else {
        const double xv = (pi < s.xValues.size()) ? s.xValues[pi] : static_cast<double>(pi);
        sx = plotRect.left() + ((xv - minX) / xSpan) * plotRect.width();
      }
      const qreal sy = plotRect.bottom() - ((yv - yAxis.minVal) / ySpan) * plotRect.height();
      const qreal dx = pos.x() - sx;
      const qreal dy = pos.y() - sy;
      const double distSq = dx * dx + dy * dy;
      if (distSq < bestDistSq) {
        bestDistSq = distSq;
        best.valid = true;
        best.seriesIndex = si;
        best.pointIndex = pi;
        best.screenPos = QPointF(sx, sy);
        best.seriesName = s.name;
        if (pi < s.categories.size()) {
          best.xLabel = s.categories[pi];
        } else if (pi < s.xValues.size()) {
          best.xLabel = QStringLiteral("X=%1").arg(formatTickValue(s.xValues[pi]));
        } else {
          best.xLabel = QStringLiteral("#%1").arg(pi + 1);
        }
        best.yValue = yv;
        best.unit = !s.unit.isEmpty() ? s.unit : m_dataset.unit;
      }
    }
  }
  return best;
}

void TimingPlotCanvasWidget::paintTo(QPainter& painter, const QRectF& bounds, bool drawHover) const {
  const auto pal = core::ThemeManager::activePalette();
  const QColor bgCol(pal.canvasHex);
  const QColor surfaceCol(pal.surfaceHex);
  const QColor borderCol(pal.borderHex);
  const QColor textCol(pal.textHex);
  const QColor mutedCol(pal.mutedTextHex);

  painter.fillRect(bounds, bgCol);

  QFont uiFont = core::ThemeManager::uiFont();
  QFont titleFont = uiFont;
  titleFont.setBold(true);
  titleFont.setPointSize((std::max)(10, uiFont.pointSize() + 2));

  QFont smallFont = uiFont;
  smallFont.setPointSize((std::max)(8, uiFont.pointSize() - 1));

  // Title & subtitle.
  const QString titleText = m_dataset.title.isEmpty() ? tr("Array & Timing Plot") : m_dataset.title;
  painter.setFont(titleFont);
  painter.setPen(textCol);
  painter.drawText(QRectF(bounds.left() + 18.0, bounds.top() + 8.0, bounds.width() - 36.0, 24.0),
                   Qt::AlignLeft | Qt::AlignVCenter, titleText);

  const bool hasSubtitle = !m_dataset.subtitle.trimmed().isEmpty();
  if (hasSubtitle) {
    painter.setFont(smallFont);
    painter.setPen(mutedCol);
    painter.drawText(QRectF(bounds.left() + 18.0, bounds.top() + 31.0, bounds.width() - 36.0, 18.0),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetricsF(smallFont).elidedText(m_dataset.subtitle, Qt::ElideRight,
                                                         bounds.width() - 36.0));
  }

  if (m_dataset.isEmpty()) {
    painter.setFont(uiFont);
    painter.setPen(mutedCol);
    painter.drawText(bounds, Qt::AlignCenter,
                     tr("No numeric data available to plot.\nRecord Timepoint hits or load a .cali report first."));
    return;
  }

  const bool hasLegend = !m_dataset.series.isEmpty();
  const QRectF plotRect = computePlotRect(bounds, hasLegend, hasSubtitle);

  // Legend row above plot area.
  if (hasLegend) {
    painter.setFont(smallFont);
    const QFontMetricsF fm(smallFont);
    qreal lx = plotRect.left();
    const qreal ly = plotRect.top() - 20.0;
    for (int si = 0; si < m_dataset.series.size(); ++si) {
      const QColor col = seriesColor(si, pal.isDark);
      const QString label = elideLabel(m_dataset.series[si].name, 26);
      const qreal itemW = 16.0 + fm.horizontalAdvance(label) + 14.0;
      if (lx + itemW > bounds.right() - 12.0) break;
      painter.setPen(Qt::NoPen);
      painter.setBrush(col);
      painter.drawRoundedRect(QRectF(lx, ly + 3.0, 10.0, 10.0), 2.0, 2.0);
      painter.setPen(textCol);
      painter.drawText(QRectF(lx + 14.0, ly, fm.horizontalAdvance(label) + 4.0, 16.0),
                       Qt::AlignLeft | Qt::AlignVCenter, label);
      lx += itemW;
    }
  }

  // Plot frame background.
  painter.setPen(QPen(borderCol, 1.0));
  painter.setBrush(surfaceCol);
  painter.drawRoundedRect(plotRect, 4.0, 4.0);

  double minY = 0.0, maxY = 1.0, minX = 0.0, maxX = 1.0;
  m_dataset.computeYBounds(minY, maxY);
  m_dataset.computeXBounds(minX, maxX);
  const NiceAxis yAxis = computeNiceYAxis(minY, maxY, m_chartType == PlotChartType::Bar);
  const double ySpan = (std::max)(1e-12, yAxis.maxVal - yAxis.minVal);
  const double xSpan = (std::max)(1e-12, maxX - minX);

  // Horizontal gridlines & Y ticks.
  painter.setFont(smallFont);
  QColor gridCol = borderCol;
  gridCol.setAlpha(pal.isDark ? 110 : 140);
  QPen gridPen(gridCol, 1.0, Qt::DashLine);
  for (int i = 0; i <= yAxis.tickCount; ++i) {
    const double val = yAxis.minVal + (ySpan * i) / static_cast<double>(yAxis.tickCount);
    const qreal y = plotRect.bottom() - ((val - yAxis.minVal) / ySpan) * plotRect.height();
    if (i > 0 && i < yAxis.tickCount) {
      painter.setPen(gridPen);
      painter.drawLine(QPointF(plotRect.left() + 1.0, y), QPointF(plotRect.right() - 1.0, y));
    }
    painter.setPen(mutedCol);
    painter.drawText(QRectF(bounds.left() + 6.0, y - 9.0, plotRect.left() - bounds.left() - 12.0, 18.0),
                     Qt::AlignRight | Qt::AlignVCenter, formatTickValue(val));
  }

  // Rotated Y-axis label.
  if (!m_dataset.yAxisLabel.isEmpty()) {
    painter.save();
    painter.translate(bounds.left() + 14.0, plotRect.center().y());
    painter.rotate(-90.0);
    painter.setPen(mutedCol);
    painter.drawText(QRectF(-plotRect.height() * 0.5, -10.0, plotRect.height(), 20.0),
                     Qt::AlignCenter, m_dataset.yAxisLabel);
    painter.restore();
  }

  const bool categorical = m_dataset.isCategorical();
  const int seriesCount = static_cast<int>(m_dataset.series.size());
  int catCount = 0;
  for (const auto& s : m_dataset.series) catCount = (std::max)(catCount, s.pointCount());
  catCount = (std::max)(1, catCount);

  // X-axis tick labels.
  painter.setFont(smallFont);
  painter.setPen(mutedCol);
  if (categorical || m_chartType == PlotChartType::Bar) {
    const QStringList& cats = m_dataset.series.first().categories;
    const qreal groupW = plotRect.width() / static_cast<qreal>(catCount);
    const int labelStride = (std::max)(1, static_cast<int>(std::ceil(64.0 / (std::max)(1.0, groupW))));
    for (int i = 0; i < catCount; i += labelStride) {
      const QString lbl = (i < cats.size()) ? elideLabel(cats[i], 18) : QString::number(i + 1);
      const qreal cx = plotRect.left() + (i + 0.5) * groupW;
      painter.save();
      if (groupW < 90.0) {
        painter.translate(cx, plotRect.bottom() + 8.0);
        painter.rotate(24.0);
        painter.drawText(QRectF(-10.0, 0.0, 110.0, 18.0), Qt::AlignLeft | Qt::AlignTop, lbl);
      } else {
        painter.drawText(QRectF(cx - groupW * 0.5, plotRect.bottom() + 6.0, groupW, 20.0),
                         Qt::AlignHCenter | Qt::AlignTop, lbl);
      }
      painter.restore();
    }
  } else {
    const int xTicks = 5;
    for (int i = 0; i <= xTicks; ++i) {
      const double xv = minX + (xSpan * i) / static_cast<double>(xTicks);
      const qreal x = plotRect.left() + ((xv - minX) / xSpan) * plotRect.width();
      if (i > 0 && i < xTicks) {
        painter.setPen(gridPen);
        painter.drawLine(QPointF(x, plotRect.top() + 1.0), QPointF(x, plotRect.bottom() - 1.0));
      }
      painter.setPen(mutedCol);
      painter.drawText(QRectF(x - 36.0, plotRect.bottom() + 6.0, 72.0, 18.0),
                       Qt::AlignHCenter | Qt::AlignTop, formatTickValue(xv));
    }
  }

  // X-axis title.
  if (!m_dataset.xAxisLabel.isEmpty()) {
    painter.setPen(mutedCol);
    painter.drawText(QRectF(plotRect.left(), bounds.bottom() - 22.0, plotRect.width(), 18.0),
                     Qt::AlignHCenter | Qt::AlignVCenter, m_dataset.xAxisLabel);
  }

  // Clip to plot interior and draw series.
  painter.save();
  painter.setClipRect(plotRect.adjusted(1.0, 1.0, -1.0, -1.0));

  if (m_chartType == PlotChartType::Bar) {
    const qreal groupW = plotRect.width() / static_cast<qreal>(catCount);
    const qreal usableW = groupW * 0.76;
    const qreal barW = (std::max)(3.0, usableW / static_cast<qreal>((std::max)(1, seriesCount)) - 2.0);
    const qreal zeroY = plotRect.bottom() - ((0.0 - yAxis.minVal) / ySpan) * plotRect.height();

    for (int si = 0; si < seriesCount; ++si) {
      const auto& s = m_dataset.series[si];
      const QColor col = seriesColor(si, pal.isDark);
      painter.setPen(Qt::NoPen);
      painter.setBrush(col);
      for (int pi = 0; pi < s.pointCount(); ++pi) {
        const double yv = s.yValues[pi];
        if (!std::isfinite(yv)) continue;
        const qreal groupLeft = plotRect.left() + pi * groupW + (groupW - usableW) * 0.5;
        const qreal bx = groupLeft + si * (usableW / static_cast<qreal>((std::max)(1, seriesCount))) + 1.0;
        const qreal by = plotRect.bottom() - ((yv - yAxis.minVal) / ySpan) * plotRect.height();
        const qreal topY = (std::min)(by, zeroY);
        const qreal h = (std::max)(2.0, std::abs(zeroY - by));
        painter.drawRoundedRect(QRectF(bx, topY, barW, h), 2.5, 2.5);
      }
    }
  } else {
    for (int si = 0; si < seriesCount; ++si) {
      const auto& s = m_dataset.series[si];
      const QColor col = seriesColor(si, pal.isDark);
      QVector<QPointF> pts;
      pts.reserve(s.pointCount());
      for (int pi = 0; pi < s.pointCount(); ++pi) {
        const double yv = s.yValues[pi];
        if (!std::isfinite(yv)) continue;
        qreal sx = plotRect.left();
        if (categorical) {
          sx = plotRect.left() + (pi + 0.5) * (plotRect.width() / static_cast<qreal>(catCount));
        } else {
          const double xv = (pi < s.xValues.size()) ? s.xValues[pi] : static_cast<double>(pi);
          sx = plotRect.left() + ((xv - minX) / xSpan) * plotRect.width();
        }
        const qreal sy = plotRect.bottom() - ((yv - yAxis.minVal) / ySpan) * plotRect.height();
        pts.append(QPointF(sx, sy));
      }
      if (m_chartType == PlotChartType::Line && pts.size() >= 2) {
        painter.setPen(QPen(col, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolyline(pts.constData(), static_cast<int>(pts.size()));
      }
      const qreal radius = (m_chartType == PlotChartType::Scatter) ? 4.5 : 3.5;
      painter.setPen(QPen(bgCol, 1.2));
      painter.setBrush(col);
      for (const QPointF& pt : pts) {
        painter.drawEllipse(pt, radius, radius);
      }
    }
  }
  painter.restore();

  // Interactive hover crosshair & tooltip badge.
  if (drawHover && m_hasHover) {
    const HoverHit hit = findNearestHover(m_hoverPos, bounds);
    if (hit.valid) {
      QColor accentCol(pal.accentHex);
      QPen crossPen(accentCol, 1.0, Qt::DotLine);
      painter.setPen(crossPen);
      painter.drawLine(QPointF(hit.screenPos.x(), plotRect.top()),
                       QPointF(hit.screenPos.x(), plotRect.bottom()));
      painter.drawLine(QPointF(plotRect.left(), hit.screenPos.y()),
                       QPointF(plotRect.right(), hit.screenPos.y()));

      painter.setPen(QPen(bgCol, 1.5));
      painter.setBrush(accentCol);
      painter.drawEllipse(hit.screenPos, 5.0, 5.0);

      const QString unitStr = hit.unit.isEmpty() ? QString() : QStringLiteral(" %1").arg(hit.unit);
      const QString tipLine1 = hit.seriesName;
      const QString tipLine2 =
          QStringLiteral("%1: %2%3").arg(hit.xLabel, formatTickValue(hit.yValue), unitStr);
      painter.setFont(smallFont);
      const QFontMetricsF fm(smallFont);
      const qreal tipW = (std::max)(fm.horizontalAdvance(tipLine1), fm.horizontalAdvance(tipLine2)) + 18.0;
      const qreal tipH = 38.0;
      qreal tx = hit.screenPos.x() + 12.0;
      qreal ty = hit.screenPos.y() - tipH - 8.0;
      if (tx + tipW > plotRect.right() - 4.0) tx = hit.screenPos.x() - tipW - 12.0;
      if (ty < plotRect.top() + 4.0) ty = hit.screenPos.y() + 12.0;
      const QRectF tipRect(tx, ty, tipW, tipH);
      painter.setPen(QPen(borderCol, 1.0));
      painter.setBrush(bgCol);
      painter.drawRoundedRect(tipRect, 5.0, 5.0);
      painter.setPen(textCol);
      painter.drawText(QRectF(tx + 9.0, ty + 4.0, tipW - 18.0, 15.0), Qt::AlignLeft | Qt::AlignVCenter, tipLine1);
      painter.setPen(accentCol);
      painter.drawText(QRectF(tx + 9.0, ty + 19.0, tipW - 18.0, 15.0), Qt::AlignLeft | Qt::AlignVCenter, tipLine2);
    }
  }
}

}  // namespace gridlock::ui
