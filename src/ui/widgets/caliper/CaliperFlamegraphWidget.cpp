/**
 * @file CaliperFlamegraphWidget.cpp
 * @brief Pure-QPainter Flamegraph / Icicle rendering, hover/click zoom, search dimming, and export.
 */

#include "CaliperFlamegraphWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <QClipboard>
#include <QContextMenuEvent>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSet>

#if defined(GRIDLOCK_HAS_QT_SVG) && GRIDLOCK_HAS_QT_SVG
#include <QSvgGenerator>
#endif

#include <algorithm>
#include <cmath>

namespace gridlock::ui {

namespace {
constexpr qreal kFrameHeight = 24.0;
constexpr qreal kFrameGap = 2.0;
constexpr qreal kMargin = 12.0;

QString formatDurationMs(double ms) {
  if (ms >= 1000.0) return QStringLiteral("%1 s").arg(ms / 1000.0, 0, 'f', 3);
  if (ms >= 1.0) return QStringLiteral("%1 ms").arg(ms, 0, 'f', 3);
  return QStringLiteral("%1 us").arg(ms * 1000.0, 0, 'f', 1);
}

uint32_t fnv1aHash(const QString& s) {
  uint32_t h = 2166136261u;
  for (QChar ch : s) {
    h ^= static_cast<uint32_t>(ch.unicode());
    h *= 16777619u;
  }
  return h;
}

}  // namespace

CaliperFlamegraphWidget::CaliperFlamegraphWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("CaliperFlamegraphWidget"));
  const int minCanvasH = (std::max)(80, fontMetrics().height() * 5);
  setMinimumSize(240, minCanvasH);
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

  connect(&core::managers::ThemeManager::instance(),
          &core::managers::ThemeManager::themeChanged, this, [this](const QString&) {
            update();
          });
}

void CaliperFlamegraphWidget::setRun(const CaliperRun& run) {
  m_run = run;
  m_zoomRootPath.clear();
  m_hoveredIndex = -1;
  m_selectedIndex = -1;
  rebuildFrames();
  emit zoomPathChanged(m_zoomRootPath);
}

void CaliperFlamegraphWidget::setDeltaMap(const QMap<QString, double>& deltaPctByPath) {
  m_deltaMap = deltaPctByPath;
  rebuildFrames();
}

void CaliperFlamegraphWidget::setIcicleMode(bool icicle) {
  if (m_icicleMode == icicle) return;
  m_icicleMode = icicle;
  update();
}

void CaliperFlamegraphWidget::setColorByDelta(bool enabled) {
  if (m_colorByDelta == enabled) return;
  m_colorByDelta = enabled;
  update();
}

void CaliperFlamegraphWidget::setSearchFilter(const QString& query) {
  const QString cleaned = query.trimmed();
  if (m_searchQuery == cleaned) return;
  m_searchQuery = cleaned;
  // Compute matched total % avoiding double-counting nested matched descendants.
  m_matchedTotalPct = 0.0;
  if (!m_searchQuery.isEmpty()) {
    QSet<QString> matchedPaths;
    for (const auto& f : m_frames) {
      if (frameMatchesSearch(f)) matchedPaths.insert(f.path);
    }
    for (const auto& f : m_frames) {
      if (!matchedPaths.contains(f.path)) continue;
      bool ancestorMatched = false;
      QString p = CaliperProfileModel::parentPathOf(f.path);
      while (!p.isEmpty()) {
        if (matchedPaths.contains(p)) {
          ancestorMatched = true;
          break;
        }
        p = CaliperProfileModel::parentPathOf(p);
      }
      if (!ancestorMatched) m_matchedTotalPct += f.pctOfTotal;
    }
    m_matchedTotalPct = std::clamp(m_matchedTotalPct, 0.0, 100.0);
  }
  emit searchMatchPercentChanged(m_matchedTotalPct);
  update();
}

void CaliperFlamegraphWidget::zoomToPath(const QString& path) {
  const QString cleaned = (path == QLatin1String("All")) ? QString() : path.trimmed();
  if (m_zoomRootPath == cleaned) return;
  m_zoomRootPath = cleaned;
  m_hoveredIndex = -1;
  m_selectedIndex = -1;
  rebuildFrames();
  emit zoomPathChanged(m_zoomRootPath);
}

void CaliperFlamegraphWidget::resetZoom() { zoomToPath(QString()); }

void CaliperFlamegraphWidget::rebuildFrames() {
  m_frames = CaliperProfileModel::buildFlamegraphFrames(
      m_run, m_zoomRootPath, m_deltaMap.isEmpty() ? nullptr : &m_deltaMap);
  m_maxDepth = 0;
  for (const auto& f : m_frames) m_maxDepth = (std::max)(m_maxDepth, f.depth);
  update();
}

bool CaliperFlamegraphWidget::frameMatchesSearch(const CaliperFlameFrame& frame) const {
  if (m_searchQuery.isEmpty()) return true;
  return frame.path.contains(m_searchQuery, Qt::CaseInsensitive) ||
         frame.name.contains(m_searchQuery, Qt::CaseInsensitive);
}

QColor CaliperFlamegraphWidget::frameColor(const CaliperFlameFrame& frame, bool isDark) const {
  if (m_colorByDelta && frame.deltaPct.has_value()) {
    const double d = std::clamp(*frame.deltaPct, -50.0, 50.0);
    if (d > 1.0) {
      const qreal t = static_cast<qreal>(d / 50.0);
      return isDark ? QColor::fromRgbF(0.35 + 0.55 * t, 0.20 * (1.0 - t * 0.5), 0.22 * (1.0 - t * 0.5))
                    : QColor::fromRgbF(0.95, 0.78 - 0.40 * t, 0.78 - 0.40 * t);
    }
    if (d < -1.0) {
      const qreal t = static_cast<qreal>((-d) / 50.0);
      return isDark ? QColor::fromRgbF(0.16 * (1.0 - t * 0.4), 0.36 + 0.40 * t, 0.28)
                    : QColor::fromRgbF(0.75 - 0.35 * t, 0.93, 0.80 - 0.25 * t);
    }
    return isDark ? QColor(QStringLiteral("#3B4252")) : QColor(QStringLiteral("#CBD5E1"));
  }

  // Semantic category coloring (MPI = blue/indigo, OpenMP = teal/emerald, Kernel/GEMM = warm amber/orange).
  const QString low = frame.path.toLower();
  if (low.contains(QStringLiteral("mpi"))) {
    return isDark ? QColor(QStringLiteral("#2563EB")) : QColor(QStringLiteral("#60A5FA"));
  }
  if (low.contains(QStringLiteral("omp")) || low.contains(QStringLiteral("openmp"))) {
    return isDark ? QColor(QStringLiteral("#0D9488")) : QColor(QStringLiteral("#2DD4BF"));
  }
  if (frame.path == QLatin1String("All")) {
    return isDark ? QColor(QStringLiteral("#334155")) : QColor(QStringLiteral("#CBD5E1"));
  }

  static const char* const kDarkPalette[] = {
      "#D97706", "#C2410C", "#B45309", "#0284C7", "#4F46E5", "#059669", "#9333EA", "#BE185D"};
  static const char* const kLightPalette[] = {
      "#FBBF24", "#FB923C", "#F59E0B", "#38BDF8", "#818CF8", "#34D399", "#C084FC", "#F472B6"};
  const uint32_t idx = (fnv1aHash(frame.name) + static_cast<uint32_t>(frame.depth)) % 8u;
  return QColor(isDark ? kDarkPalette[idx] : kLightPalette[idx]);
}

QRectF CaliperFlamegraphWidget::frameRect(const CaliperFlameFrame& frame, const QRectF& bounds,
                                          int maxDepth) const {
  Q_UNUSED(maxDepth);
  const qreal availW = (std::max)(40.0, bounds.width() - 2.0 * kMargin);
  const qreal x = bounds.left() + kMargin + frame.startFrac * availW;
  const qreal w = (std::max)(1.5, frame.widthFrac * availW - 1.0);
  const qreal rowStep = kFrameHeight + kFrameGap;
  const qreal y = m_icicleMode ? (bounds.top() + kMargin + frame.depth * rowStep)
                               : (bounds.bottom() - kMargin - (frame.depth + 1) * rowStep + kFrameGap);
  return QRectF(x, y, w, kFrameHeight);
}

int CaliperFlamegraphWidget::hitTestFrame(const QPointF& pos, const QRectF& bounds) const {
  for (int i = static_cast<int>(m_frames.size()) - 1; i >= 0; --i) {
    if (frameRect(m_frames[i], bounds, m_maxDepth).contains(pos)) return i;
  }
  return -1;
}

QImage CaliperFlamegraphWidget::renderToImage(const QSize& logicalSize, qreal dpr) const {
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

bool CaliperFlamegraphWidget::renderToSvg(const QString& filePath, const QSize& logicalSize,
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
  gen.setTitle(m_run.label.isEmpty() ? QStringLiteral("Caliper Flamegraph") : m_run.label);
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

void CaliperFlamegraphWidget::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  paintTo(painter, QRectF(rect()), true);
}

void CaliperFlamegraphWidget::keyPressEvent(QKeyEvent* event) {
  if (!event || m_frames.isEmpty()) {
    QWidget::keyPressEvent(event);
    return;
  }
  const int count = static_cast<int>(m_frames.size());
  switch (event->key()) {
    case Qt::Key_Right:
    case Qt::Key_Down:
      m_selectedIndex = (m_selectedIndex < 0) ? 0 : (m_selectedIndex + 1) % count;
      emit frameSelected(m_frames[m_selectedIndex]);
      update();
      event->accept();
      return;
    case Qt::Key_Left:
    case Qt::Key_Up:
      m_selectedIndex = (m_selectedIndex <= 0) ? (count - 1) : (m_selectedIndex - 1);
      emit frameSelected(m_frames[m_selectedIndex]);
      update();
      event->accept();
      return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space:
      if (m_selectedIndex >= 0 && m_selectedIndex < count) {
        zoomToPath(m_frames[m_selectedIndex].path);
        event->accept();
        return;
      }
      break;
    case Qt::Key_Escape:
      if (!m_zoomRootPath.isEmpty()) {
        resetZoom();
      } else {
        m_selectedIndex = -1;
        update();
      }
      event->accept();
      return;
    default:
      break;
  }
  QWidget::keyPressEvent(event);
}

void CaliperFlamegraphWidget::paintTo(QPainter& painter, const QRectF& bounds,
                                      bool drawHover) const {
  const auto pal = core::ThemeManager::activePalette();
  const QColor bgCol(pal.canvasHex);
  const QColor borderCol(pal.borderHex);
  const QColor textCol(pal.textHex);
  const QColor mutedCol(pal.mutedTextHex);
  const QColor accentCol(pal.accentHex);

  painter.fillRect(bounds, bgCol);
  if (drawHover && hasFocus()) {
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(accentCol, 2.0));
    painter.drawRect(bounds.adjusted(1.0, 1.0, -1.0, -1.0));
  }

  QFont uiFont = core::ThemeManager::uiFont();
  QFont smallFont = uiFont;
  smallFont.setPointSize((std::max)(8, uiFont.pointSize() - 1));

  if (m_frames.isEmpty()) {
    painter.setFont(uiFont);
    painter.setPen(mutedCol);
    painter.drawText(bounds, Qt::AlignCenter,
                     tr("Open a .cali profiling capture to inspect its interactive Flamegraph / Icicle view."));
    return;
  }

  painter.setFont(smallFont);
  const QFontMetricsF fm(smallFont);
  const bool hasSearch = !m_searchQuery.isEmpty();

  for (int i = 0; i < m_frames.size(); ++i) {
    const auto& f = m_frames[i];
    const QRectF r = frameRect(f, bounds, m_maxDepth);
    if (!r.intersects(bounds)) continue;

    QColor fill = frameColor(f, pal.isDark);
    const bool matched = frameMatchesSearch(f);
    if (hasSearch && !matched) {
      fill.setAlpha(pal.isDark ? 60 : 75);
    } else if (drawHover && i == m_hoveredIndex) {
      fill = fill.lighter(pal.isDark ? 118 : 108);
    }

    const bool isSel = (i == m_selectedIndex);
    painter.setPen(QPen(isSel ? accentCol : borderCol, isSel ? 1.8 : 0.8));
    painter.setBrush(fill);
    painter.drawRoundedRect(r, 3.0, 3.0);

    if (r.width() >= 36.0) {
      const QString label = QStringLiteral("%1 (%2%)")
                                .arg(f.name, QString::number(f.pctOfTotal, 'f', 1));
      const QString elided = fm.elidedText(label, Qt::ElideRight, r.width() - 8.0);
      const QColor fgCol = (hasSearch && !matched)
                               ? mutedCol
                               : QColor(pal.contrastTextFor(fill.name()));
      painter.setPen(fgCol);
      painter.drawText(r.adjusted(4.0, 0.0, -4.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, elided);
    }
  }

  // Hover tooltip overlay.
  if (drawHover && m_hoveredIndex >= 0 && m_hoveredIndex < m_frames.size()) {
    const auto& f = m_frames[m_hoveredIndex];
    const QRectF fr = frameRect(f, bounds, m_maxDepth);
    QStringList lines;
    lines.append(f.path);
    lines.append(tr("Inclusive: %1 (%2% of total, %3% of parent)")
                     .arg(formatDurationMs(f.inclusiveMs),
                          QString::number(f.pctOfTotal, 'f', 1),
                          QString::number(f.pctOfParent, 'f', 1)));
    lines.append(tr("Exclusive: %1  |  Calls: %2")
                     .arg(formatDurationMs(f.exclusiveMs))
                     .arg(f.count));
    if (f.deltaPct.has_value()) {
      const double d = *f.deltaPct;
      lines.append(tr("Compare Delta: %1%2%")
                       .arg(d >= 0.0 ? QStringLiteral("+") : QString())
                       .arg(d, 0, 'f', 1));
    }

    qreal maxW = 140.0;
    for (const QString& ln : lines) maxW = (std::max)(maxW, fm.horizontalAdvance(ln) + 18.0);
    const qreal tipH = lines.size() * 16.0 + 10.0;
    qreal tx = std::clamp(fr.left() + 8.0, bounds.left() + 8.0,
                          (std::max)(bounds.left() + 8.0, bounds.right() - maxW - 8.0));
    qreal ty = fr.top() - tipH - 6.0;
    if (ty < bounds.top() + 6.0) ty = fr.bottom() + 6.0;
    const QRectF tipRect(tx, ty, maxW, tipH);

    painter.setPen(QPen(borderCol, 1.0));
    painter.setBrush(QColor(pal.surfaceHex));
    painter.drawRoundedRect(tipRect, 5.0, 5.0);
    for (int li = 0; li < lines.size(); ++li) {
      painter.setPen(li == 0 ? textCol : mutedCol);
      painter.drawText(QRectF(tx + 9.0, ty + 5.0 + li * 16.0, maxW - 18.0, 16.0),
                       Qt::AlignLeft | Qt::AlignVCenter, lines[li]);
    }
  }
}

void CaliperFlamegraphWidget::mouseMoveEvent(QMouseEvent* event) {
  if (!event) return;
  const int idx = hitTestFrame(event->position(), QRectF(rect()));
  if (idx != m_hoveredIndex) {
    m_hoveredIndex = idx;
    if (idx >= 0 && idx < m_frames.size()) {
      emit frameHovered(m_frames[idx], true);
    } else {
      emit frameHovered(CaliperFlameFrame{}, false);
    }
    update();
  }
}

void CaliperFlamegraphWidget::mousePressEvent(QMouseEvent* event) {
  if (!event || event->button() != Qt::LeftButton) return;
  const int idx = hitTestFrame(event->position(), QRectF(rect()));
  if (idx >= 0 && idx < m_frames.size()) {
    m_selectedIndex = idx;
    const CaliperFlameFrame clicked = m_frames[idx];
    emit frameSelected(clicked);
    zoomToPath(clicked.path);
  }
}

void CaliperFlamegraphWidget::mouseDoubleClickEvent(QMouseEvent* event) {
  if (!event) return;
  const int idx = hitTestFrame(event->position(), QRectF(rect()));
  if (idx >= 0 && idx < m_frames.size() && m_frames[idx].path != QLatin1String("All")) {
    emit filterTableByRegionRequested(m_frames[idx].path);
  }
}

void CaliperFlamegraphWidget::leaveEvent(QEvent* event) {
  QWidget::leaveEvent(event);
  if (m_hoveredIndex != -1) {
    m_hoveredIndex = -1;
    emit frameHovered(CaliperFlameFrame{}, false);
    update();
  }
}

void CaliperFlamegraphWidget::contextMenuEvent(QContextMenuEvent* event) {
  if (!event) return;
  const int idx = hitTestFrame(QPointF(event->pos()), QRectF(rect()));
  QMenu menu(this);
  if (idx >= 0 && idx < m_frames.size()) {
    const QString path = m_frames[idx].path;
    menu.addAction(tr("Zoom Into Frame"), this, [this, path]() { zoomToPath(path); });
    menu.addAction(tr("Copy Region Path"), this, [path]() {
      if (QClipboard* cb = QGuiApplication::clipboard()) cb->setText(path);
    });
    if (path != QLatin1String("All")) {
      menu.addAction(tr("Filter Table by Region"), this,
                     [this, path]() { emit filterTableByRegionRequested(path); });
    }
    menu.addSeparator();
  }
  QAction* resetAct = menu.addAction(tr("Reset Zoom"), this, &CaliperFlamegraphWidget::resetZoom);
  resetAct->setEnabled(!m_zoomRootPath.isEmpty());
  menu.exec(event->globalPos());
}

}  // namespace gridlock::ui
