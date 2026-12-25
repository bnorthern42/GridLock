/**
 * @file CaliperTimelineWidget.cpp
 * @brief Pure-QPainter Swimlane Timeline rendering, cursor-anchored zoom/pan, and dt measurement.
 */

#include "CaliperTimelineWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#if defined(GRIDLOCK_HAS_QT_SVG) && GRIDLOCK_HAS_QT_SVG
#include <QSvgGenerator>
#endif

#include <algorithm>
#include <cmath>

namespace gridlock::ui {

namespace {
constexpr qreal kSidebarW = 168.0;
constexpr qreal kRulerH = 30.0;
constexpr qreal kLaneHeaderH = 22.0;
constexpr qreal kBarH = 20.0;
constexpr qreal kBarGap = 3.0;

QString formatTimeUs(double us) {
  const double a = std::abs(us);
  if (a >= 1e6) return QStringLiteral("%1 s").arg(us / 1e6, 0, 'f', 3);
  if (a >= 1000.0) return QStringLiteral("%1 ms").arg(us / 1000.0, 0, 'f', 2);
  return QStringLiteral("%1 us").arg(us, 0, 'f', 1);
}

QColor spanColorForPath(const QString& path, bool isDark) {
  const QString low = path.toLower();
  if (low.contains(QStringLiteral("mpi"))) {
    return isDark ? QColor(QStringLiteral("#2563EB")) : QColor(QStringLiteral("#60A5FA"));
  }
  if (low.contains(QStringLiteral("omp")) || low.contains(QStringLiteral("openmp"))) {
    return isDark ? QColor(QStringLiteral("#0D9488")) : QColor(QStringLiteral("#2DD4BF"));
  }
  static const char* const kDark[] = {"#D97706", "#059669", "#7C3AED", "#0284C7", "#DB2777", "#EA580C"};
  static const char* const kLight[] = {"#FBBF24", "#34D399", "#A78BFA", "#38BDF8", "#F472B6", "#FB923C"};
  uint32_t h = 2166136261u;
  for (QChar ch : path) {
    h ^= static_cast<uint32_t>(ch.unicode());
    h *= 16777619u;
  }
  return QColor(isDark ? kDark[h % 6u] : kLight[h % 6u]);
}

}  // namespace

CaliperTimelineWidget::CaliperTimelineWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("CaliperTimelineWidget"));
  const int minCanvasH = (std::max)(80, fontMetrics().height() * 5);
  setMinimumSize(240, minCanvasH);
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

  m_emptyOverlay = new QWidget(this);
  m_emptyOverlay->setObjectName(QStringLiteral("caliperTimelineEmptyOverlay"));
  auto* v = new QVBoxLayout(m_emptyOverlay);
  v->setAlignment(Qt::AlignCenter);
  v->setSpacing(10);

  m_emptyLabel = new QLabel(m_emptyOverlay);
  m_emptyLabel->setObjectName(QStringLiteral("caliperTimelineEmptyLabel"));
  m_emptyLabel->setAlignment(Qt::AlignCenter);
  m_emptyLabel->setWordWrap(true);
  m_emptyLabel->setMaximumWidth(520);
  v->addWidget(m_emptyLabel);

  m_switchFlameBtn = new QPushButton(tr("Switch to Flamegraph"), m_emptyOverlay);
  m_switchFlameBtn->setObjectName(QStringLiteral("caliperTimelineSwitchFlameBtn"));
  m_switchFlameBtn->setCursor(Qt::PointingHandCursor);
  connect(m_switchFlameBtn, &QPushButton::clicked, this,
          &CaliperTimelineWidget::switchToFlamegraphRequested);
  v->addWidget(m_switchFlameBtn, 0, Qt::AlignCenter);

  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeChanged, this, [this](const QString&) {
            update();
          });

  rebuildLanes();
}

void CaliperTimelineWidget::setRun(const CaliperRun& run) {
  m_run = run;
  m_collapsedLanes.clear();
  m_hoveredSpanIndex = -1;
  m_selectedSpanIndex = -1;
  m_hasMeasureRange = false;
  rebuildLanes();
}

void CaliperTimelineWidget::setSearchFilter(const QString& query) {
  const QString cleaned = query.trimmed();
  if (m_searchQuery == cleaned) return;
  m_searchQuery = cleaned;
  update();
}

void CaliperTimelineWidget::resetZoom() {
  m_viewStartUs = 0.0;
  m_viewEndUs = (std::max)(1.0, m_totalUs);
  m_hasMeasureRange = false;
  update();
}

void CaliperTimelineWidget::rebuildLanes() {
  m_lanes.clear();
  m_totalUs = (std::max)(1.0, m_run.totalDurationMs * 1000.0);

  if (m_run.hasTimestamps && !m_run.spans.isEmpty()) {
    QMap<QString, int> laneIndexByName;
    for (int i = 0; i < m_run.spans.size(); ++i) {
      const auto& sp = m_run.spans[i];
      const QString ln = sp.lane.isEmpty() ? QStringLiteral("Process 0") : sp.lane;
      auto it = laneIndexByName.find(ln);
      if (it == laneIndexByName.end()) {
        const int idx = static_cast<int>(m_lanes.size());
        laneIndexByName.insert(ln, idx);
        m_lanes.append(LaneGroup{ln, {}, 0});
      }
      auto& group = m_lanes[laneIndexByName.value(ln)];
      group.spanIndices.append(i);
      group.maxDepth = (std::max)(group.maxDepth, sp.depth);
      m_totalUs = (std::max)(m_totalUs, sp.endUs);
    }
  }

  m_viewStartUs = 0.0;
  m_viewEndUs = (std::max)(1.0, m_totalUs);

  const bool showEmpty = !hasTimelineData();
  if (m_emptyOverlay) {
    m_emptyOverlay->setVisible(showEmpty);
    if (showEmpty && m_emptyLabel) {
      if (m_run.isEmpty()) {
        m_emptyLabel->setText(
            tr("Open a .cali profiling capture to inspect its Swimlane Timeline."));
        if (m_switchFlameBtn) m_switchFlameBtn->setVisible(false);
      } else {
        m_emptyLabel->setText(
            tr("This .cali file contains an aggregate profile (no per-event timestamps).\n"
               "Use the Flamegraph tab to explore region hierarchies, or enable event-trace "
               "in Execution Center > Caliper Profiler to capture timestamped swimlanes."));
        if (m_switchFlameBtn) m_switchFlameBtn->setVisible(true);
      }
    }
    updateEmptyBannerGeometry();
  }
  update();
}

void CaliperTimelineWidget::updateEmptyBannerGeometry() {
  if (m_emptyOverlay) m_emptyOverlay->setGeometry(rect());
}

void CaliperTimelineWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  updateEmptyBannerGeometry();
}

qreal CaliperTimelineWidget::timeUsToX(double us, const QRectF& trackRect) const {
  const double span = (std::max)(1e-6, m_viewEndUs - m_viewStartUs);
  return trackRect.left() + ((us - m_viewStartUs) / span) * trackRect.width();
}

double CaliperTimelineWidget::xToTimeUs(qreal x, const QRectF& trackRect) const {
  const double span = (std::max)(1e-6, m_viewEndUs - m_viewStartUs);
  const double frac = (x - trackRect.left()) / (std::max)(1.0, trackRect.width());
  return m_viewStartUs + frac * span;
}

int CaliperTimelineWidget::hitTestLaneHeader(const QPointF& pos, const QRectF& bounds) const {
  if (pos.x() > bounds.left() + kSidebarW || pos.y() < bounds.top() + kRulerH) return -1;
  qreal y = bounds.top() + kRulerH;
  for (int li = 0; li < m_lanes.size(); ++li) {
    const bool collapsed = m_collapsedLanes.contains(m_lanes[li].name);
    const qreal bodyH = collapsed ? 0.0 : (m_lanes[li].maxDepth + 1) * (kBarH + kBarGap) + 6.0;
    const qreal laneH = kLaneHeaderH + bodyH;
    if (pos.y() >= y && pos.y() < y + kLaneHeaderH) return li;
    y += laneH;
  }
  return -1;
}

int CaliperTimelineWidget::hitTestSpan(const QPointF& pos, const QRectF& bounds) const {
  const QRectF trackRect(bounds.left() + kSidebarW, bounds.top() + kRulerH,
                         (std::max)(40.0, bounds.width() - kSidebarW),
                         (std::max)(40.0, bounds.height() - kRulerH));
  if (!trackRect.contains(pos)) return -1;

  qreal y = trackRect.top();
  for (const auto& lane : m_lanes) {
    const bool collapsed = m_collapsedLanes.contains(lane.name);
    const qreal bodyH = collapsed ? 0.0 : (lane.maxDepth + 1) * (kBarH + kBarGap) + 6.0;
    const qreal laneTop = y + kLaneHeaderH;
    if (!collapsed && pos.y() >= laneTop && pos.y() < laneTop + bodyH) {
      for (int idx : lane.spanIndices) {
        const auto& sp = m_run.spans[idx];
        const qreal bx1 = timeUsToX(sp.startUs, trackRect);
        const qreal bx2 = timeUsToX(sp.endUs, trackRect);
        const qreal bw = (std::max)(3.0, bx2 - bx1);
        const qreal by = laneTop + 3.0 + sp.depth * (kBarH + kBarGap);
        if (QRectF(bx1, by, bw, kBarH).contains(pos)) return idx;
      }
    }
    y += kLaneHeaderH + bodyH;
  }
  return -1;
}

QImage CaliperTimelineWidget::renderToImage(const QSize& logicalSize, qreal dpr) const {
  const QSize safeSize((std::max)(320, logicalSize.width()), (std::max)(200, logicalSize.height()));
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

bool CaliperTimelineWidget::renderToSvg(const QString& filePath, const QSize& logicalSize,
                                        QString* errorOut) const {
#if defined(GRIDLOCK_HAS_QT_SVG) && GRIDLOCK_HAS_QT_SVG
  if (filePath.trimmed().isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("SVG export path is empty.");
    return false;
  }
  const QSize safeSize((std::max)(320, logicalSize.width()), (std::max)(200, logicalSize.height()));
  QSvgGenerator gen;
  gen.setFileName(filePath);
  gen.setSize(safeSize);
  gen.setViewBox(QRect(0, 0, safeSize.width(), safeSize.height()));
  gen.setTitle(m_run.label.isEmpty() ? QStringLiteral("Caliper Timeline") : m_run.label);
  QPainter painter;
  if (!painter.begin(&gen)) {
    if (errorOut) *errorOut = QStringLiteral("Failed to write SVG file.");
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
  if (errorOut) *errorOut = QStringLiteral("SVG export requires Qt6::Svg.");
  return false;
#endif
}

void CaliperTimelineWidget::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  paintTo(painter, QRectF(rect()), true);
}

void CaliperTimelineWidget::paintTo(QPainter& painter, const QRectF& bounds, bool drawHover) const {
  const auto pal = core::ThemeManager::activePalette();
  const QColor bgCol(pal.canvasHex);
  const QColor surfaceCol(pal.surfaceHex);
  const QColor borderCol(pal.borderHex);
  const QColor textCol(pal.textHex);
  const QColor mutedCol(pal.mutedTextHex);
  const QColor accentCol(pal.accentHex);

  painter.fillRect(bounds, bgCol);
  if (!hasTimelineData()) return;

  QFont uiFont = core::ThemeManager::uiFont();
  QFont smallFont = uiFont;
  smallFont.setPointSize((std::max)(8, uiFont.pointSize() - 1));
  painter.setFont(smallFont);
  const QFontMetricsF fm(smallFont);

  const QRectF sidebarRect(bounds.left(), bounds.top(), kSidebarW, bounds.height());
  const QRectF rulerRect(bounds.left() + kSidebarW, bounds.top(),
                         (std::max)(40.0, bounds.width() - kSidebarW), kRulerH);
  const QRectF trackRect(bounds.left() + kSidebarW, bounds.top() + kRulerH,
                         (std::max)(40.0, bounds.width() - kSidebarW),
                         (std::max)(40.0, bounds.height() - kRulerH));

  // Header & sidebar backgrounds.
  painter.fillRect(QRectF(bounds.left(), bounds.top(), bounds.width(), kRulerH), surfaceCol);
  painter.fillRect(QRectF(bounds.left(), bounds.top() + kRulerH, kSidebarW, trackRect.height()),
                   surfaceCol);
  painter.setPen(QPen(borderCol, 1.0));
  painter.drawLine(QPointF(bounds.left(), bounds.top() + kRulerH),
                   QPointF(bounds.right(), bounds.top() + kRulerH));
  painter.drawLine(QPointF(bounds.left() + kSidebarW, bounds.top()),
                   QPointF(bounds.left() + kSidebarW, bounds.bottom()));

  painter.setPen(mutedCol);
  painter.drawText(QRectF(bounds.left() + 8.0, bounds.top(), kSidebarW - 12.0, kRulerH),
                   Qt::AlignLeft | Qt::AlignVCenter, tr("Process / Lane"));

  // Time ruler ticks.
  const int tickCount = 6;
  const double spanUs = (std::max)(1e-6, m_viewEndUs - m_viewStartUs);
  QColor gridCol = borderCol;
  gridCol.setAlpha(pal.isDark ? 90 : 120);
  for (int t = 0; t <= tickCount; ++t) {
    const double us = m_viewStartUs + (spanUs * t) / static_cast<double>(tickCount);
    const qreal x = timeUsToX(us, trackRect);
    painter.setPen(QPen(gridCol, 1.0, Qt::DashLine));
    painter.drawLine(QPointF(x, trackRect.top()), QPointF(x, trackRect.bottom()));
    painter.setPen(mutedCol);
    painter.drawText(QRectF(x + 3.0, rulerRect.top(), 84.0, kRulerH),
                     Qt::AlignLeft | Qt::AlignVCenter, formatTimeUs(us));
  }

  // Swimlanes and nested region bars.
  const bool hasSearch = !m_searchQuery.isEmpty();
  qreal y = trackRect.top();
  for (const auto& lane : m_lanes) {
    const bool collapsed = m_collapsedLanes.contains(lane.name);
    const qreal bodyH = collapsed ? 0.0 : (lane.maxDepth + 1) * (kBarH + kBarGap) + 6.0;
    const qreal laneH = kLaneHeaderH + bodyH;

    // Lane header strip.
    QColor hdrBg = surfaceCol;
    hdrBg.setAlpha(180);
    painter.fillRect(QRectF(trackRect.left() + 1.0, y, trackRect.width() - 1.0, kLaneHeaderH), hdrBg);
    painter.setPen(QPen(borderCol, 0.8));
    painter.drawLine(QPointF(bounds.left(), y + laneH), QPointF(bounds.right(), y + laneH));

    const QString chevron = collapsed ? QStringLiteral("+ ") : QStringLiteral("- ");
    painter.setPen(textCol);
    painter.drawText(QRectF(sidebarRect.left() + 8.0, y, kSidebarW - 14.0, kLaneHeaderH),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     fm.elidedText(chevron + lane.name, Qt::ElideRight, kSidebarW - 14.0));

    if (!collapsed) {
      painter.save();
      painter.setClipRect(QRectF(trackRect.left(), y + kLaneHeaderH, trackRect.width(), bodyH));
      for (int idx : lane.spanIndices) {
        const auto& sp = m_run.spans[idx];
        const qreal bx1 = timeUsToX(sp.startUs, trackRect);
        const qreal bx2 = timeUsToX(sp.endUs, trackRect);
        if (bx2 < trackRect.left() || bx1 > trackRect.right()) continue;
        const qreal bw = (std::max)(3.0, bx2 - bx1);
        const qreal by = y + kLaneHeaderH + 3.0 + sp.depth * (kBarH + kBarGap);
        const QRectF barRect(bx1, by, bw, kBarH);

        QColor fill = spanColorForPath(sp.path, pal.isDark);
        const bool matched = !hasSearch || sp.path.contains(m_searchQuery, Qt::CaseInsensitive);
        if (!matched) fill.setAlpha(60);
        else if (drawHover && idx == m_hoveredSpanIndex) fill = fill.lighter(115);

        const bool isSel = (idx == m_selectedSpanIndex);
        painter.setPen(QPen(isSel ? accentCol : borderCol, isSel ? 1.8 : 0.7));
        painter.setBrush(fill);
        painter.drawRoundedRect(barRect, 3.0, 3.0);

        if (bw >= 36.0) {
          painter.setPen(matched ? QColor(pal.contrastTextFor(fill.name())) : mutedCol);
          painter.drawText(barRect.adjusted(4.0, 0.0, -4.0, 0.0),
                           Qt::AlignLeft | Qt::AlignVCenter,
                           fm.elidedText(sp.name, Qt::ElideRight, bw - 8.0));
        }
      }
      painter.restore();
    }
    y += laneH;
  }

  // Range measurement overlay (Shift+drag).
  if (m_hasMeasureRange) {
    const double tLo = (std::min)(m_measureStartUs, m_measureEndUs);
    const double tHi = (std::max)(m_measureStartUs, m_measureEndUs);
    const qreal x1 = std::clamp(timeUsToX(tLo, trackRect), trackRect.left(), trackRect.right());
    const qreal x2 = std::clamp(timeUsToX(tHi, trackRect), trackRect.left(), trackRect.right());
    QColor selFill = accentCol;
    selFill.setAlpha(45);
    painter.fillRect(QRectF(x1, trackRect.top(), (std::max)(1.0, x2 - x1), trackRect.height()), selFill);
    painter.setPen(QPen(accentCol, 1.2));
    painter.drawLine(QPointF(x1, trackRect.top()), QPointF(x1, trackRect.bottom()));
    painter.drawLine(QPointF(x2, trackRect.top()), QPointF(x2, trackRect.bottom()));

    const QString dtLabel = QStringLiteral("dt = %1").arg(formatTimeUs(tHi - tLo));
    const qreal badgeW = fm.horizontalAdvance(dtLabel) + 14.0;
    const QRectF badgeRect(std::clamp((x1 + x2 - badgeW) * 0.5, trackRect.left() + 4.0,
                                      trackRect.right() - badgeW - 4.0),
                           rulerRect.top() + 5.0, badgeW, 20.0);
    painter.setBrush(accentCol);
    painter.setPen(Qt::NoPen);
    painter.drawRoundedRect(badgeRect, 4.0, 4.0);
    painter.setPen(QColor(pal.contrastTextFor(accentCol.name())));
    painter.drawText(badgeRect, Qt::AlignCenter, dtLabel);
  }

  // Vertical crosshair guide on hover.
  if (drawHover && m_hasHover && trackRect.contains(m_hoverPos)) {
    painter.setPen(QPen(accentCol, 1.0, Qt::DotLine));
    painter.drawLine(QPointF(m_hoverPos.x(), trackRect.top()),
                     QPointF(m_hoverPos.x(), trackRect.bottom()));
  }
}

void CaliperTimelineWidget::wheelEvent(QWheelEvent* event) {
  if (!event || !hasTimelineData()) return;
  const QRectF trackRect(kSidebarW, kRulerH, (std::max)(40.0, width() - kSidebarW),
                         (std::max)(40.0, height() - kRulerH));
  if (event->modifiers().testFlag(Qt::ControlModifier) || trackRect.contains(event->position())) {
    const double anchorUs = xToTimeUs(event->position().x(), trackRect);
    const double factor = (event->angleDelta().y() > 0) ? 0.8 : 1.25;
    const double curSpan = (std::max)(1.0, m_viewEndUs - m_viewStartUs);
    const double nextSpan = std::clamp(curSpan * factor, 1.0, (std::max)(1.0, m_totalUs));
    const double frac = (anchorUs - m_viewStartUs) / curSpan;
    m_viewStartUs = anchorUs - frac * nextSpan;
    m_viewEndUs = m_viewStartUs + nextSpan;
    if (m_viewStartUs < 0.0) {
      m_viewEndUs -= m_viewStartUs;
      m_viewStartUs = 0.0;
    }
    if (m_viewEndUs > m_totalUs) {
      m_viewStartUs = (std::max)(0.0, m_viewStartUs - (m_viewEndUs - m_totalUs));
      m_viewEndUs = m_totalUs;
    }
    update();
    event->accept();
    return;
  }
  QWidget::wheelEvent(event);
}

void CaliperTimelineWidget::mousePressEvent(QMouseEvent* event) {
  if (!event || !hasTimelineData()) return;
  const QRectF bounds(rect());
  const QRectF trackRect(kSidebarW, kRulerH, (std::max)(40.0, width() - kSidebarW),
                         (std::max)(40.0, height() - kRulerH));

  if (event->button() == Qt::LeftButton) {
    const int laneIdx = hitTestLaneHeader(event->position(), bounds);
    if (laneIdx >= 0 && laneIdx < m_lanes.size()) {
      const QString& name = m_lanes[laneIdx].name;
      if (m_collapsedLanes.contains(name)) m_collapsedLanes.remove(name);
      else m_collapsedLanes.insert(name);
      update();
      return;
    }
    if (event->modifiers().testFlag(Qt::ShiftModifier) && trackRect.contains(event->position())) {
      m_measuringRange = true;
      m_hasMeasureRange = true;
      m_measureStartUs = xToTimeUs(event->position().x(), trackRect);
      m_measureEndUs = m_measureStartUs;
      update();
      return;
    }
    const int spIdx = hitTestSpan(event->position(), bounds);
    if (spIdx >= 0 && spIdx < m_run.spans.size()) {
      m_selectedSpanIndex = spIdx;
      emit spanSelected(m_run.spans[spIdx]);
      update();
      return;
    }
  }

  if ((event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) &&
      trackRect.contains(event->position())) {
    m_panning = true;
    m_panStartPos = event->position();
    m_panStartViewStartUs = m_viewStartUs;
    m_panStartViewEndUs = m_viewEndUs;
    setCursor(Qt::ClosedHandCursor);
  }
}

void CaliperTimelineWidget::mouseMoveEvent(QMouseEvent* event) {
  if (!event || !hasTimelineData()) return;
  const QRectF trackRect(kSidebarW, kRulerH, (std::max)(40.0, width() - kSidebarW),
                         (std::max)(40.0, height() - kRulerH));
  m_hoverPos = event->position();
  m_hasHover = true;

  if (m_measuringRange) {
    m_measureEndUs = std::clamp(xToTimeUs(event->position().x(), trackRect), 0.0, m_totalUs);
    update();
    return;
  }
  if (m_panning) {
    const double span = m_panStartViewEndUs - m_panStartViewStartUs;
    const double dx = event->position().x() - m_panStartPos.x();
    const double deltaUs = -(dx / (std::max)(1.0, trackRect.width())) * span;
    double nextStart = std::clamp(m_panStartViewStartUs + deltaUs, 0.0, (std::max)(0.0, m_totalUs - span));
    m_viewStartUs = nextStart;
    m_viewEndUs = nextStart + span;
    update();
    return;
  }

  const int spIdx = hitTestSpan(event->position(), QRectF(rect()));
  if (spIdx != m_hoveredSpanIndex) {
    m_hoveredSpanIndex = spIdx;
    if (spIdx >= 0 && spIdx < m_run.spans.size()) {
      emit spanHovered(m_run.spans[spIdx], true);
    } else {
      emit spanHovered(CaliperSpan{}, false);
    }
  }
  update();
}

void CaliperTimelineWidget::mouseReleaseEvent(QMouseEvent* event) {
  if (!event) return;
  if (m_measuringRange) {
    m_measuringRange = false;
    update();
  }
  if (m_panning) {
    m_panning = false;
    unsetCursor();
  }
}

void CaliperTimelineWidget::leaveEvent(QEvent* event) {
  QWidget::leaveEvent(event);
  m_hasHover = false;
  if (m_hoveredSpanIndex != -1) {
    m_hoveredSpanIndex = -1;
    emit spanHovered(CaliperSpan{}, false);
  }
  update();
}

void CaliperTimelineWidget::keyPressEvent(QKeyEvent* event) {
  if (event && event->key() == Qt::Key_R) {
    resetZoom();
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

}  // namespace gridlock::ui
