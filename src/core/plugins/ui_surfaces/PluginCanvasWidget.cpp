/**
 * @file PluginCanvasWidget.cpp
 * @brief Retained-mode 2D vector, colormap LUT heatmap, and RGBA pixel-blit renderer.
 */

#include "PluginCanvasWidget.hpp"

#include "../../managers/ThemeManager.hpp"

#include <algorithm>
#include <cmath>

#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QWheelEvent>

namespace gridlock::core::plugins {

namespace {

constexpr int kReadoutBarHeightPx = 22;
constexpr int kPlotMarginPx = 8;

QColor unpackRgba(uint32_t rgba, const QColor& fallback) {
  if (rgba == 0u) return fallback;
  const int r = static_cast<int>((rgba >> 24) & 0xFFu);
  const int g = static_cast<int>((rgba >> 16) & 0xFFu);
  const int b = static_cast<int>((rgba >> 8) & 0xFFu);
  const int a = static_cast<int>(rgba & 0xFFu);
  return QColor(r, g, b, a);
}

}  // namespace

QImage PluginCanvasWidget::scalarGridToImage(const float* data,
                                             uint32_t rows,
                                             uint32_t cols,
                                             float vmin,
                                             float vmax,
                                             gridlock_colormap_t cmap) {
  return DeclarativeUiRegistry::scalarGridToImage(data, rows, cols, vmin, vmax, cmap);
}

PluginCanvasWidget::PluginCanvasWidget(uint64_t panelId,
                                       DeclarativeUiRegistry* registry,
                                       QWidget* parent)
    : QWidget(parent), m_panelId(panelId), m_registry(registry) {
  setMouseTracking(true);
  setMinimumSize(180, 120);
  setFocusPolicy(Qt::StrongFocus);
  syncFromRegistry();
  if (m_registry) {
    connect(m_registry, &DeclarativeUiRegistry::canvasUpdated, this, [this](uint64_t updatedId) {
      if (updatedId == m_panelId) syncFromRegistry();
    });
  }
}

void PluginCanvasWidget::syncFromRegistry() {
  if (!m_registry) return;
  if (const auto snap = m_registry->canvasSnapshot(m_panelId); snap.has_value()) {
    m_snapshot = *snap;
    update();
  }
}

void PluginCanvasWidget::resetView() {
  m_zoom = 1.0;
  m_panPx = QPointF(0.0, 0.0);
  update();
}

QRectF PluginCanvasWidget::plotRect() const {
  const double w = (std::max)(16.0, static_cast<double>(width() - 2 * kPlotMarginPx));
  const double h = (std::max)(16.0, static_cast<double>(height() - 2 * kPlotMarginPx - kReadoutBarHeightPx));
  return QRectF(kPlotMarginPx, kPlotMarginPx, w, h);
}

QRectF PluginCanvasWidget::computeWorldBounds() const {
  bool hasBounds = false;
  double minX = 0.0, minY = 0.0, maxX = 1.0, maxY = 1.0;
  auto expand = [&](double x, double y) {
    if (!std::isfinite(x) || !std::isfinite(y)) return;
    if (!hasBounds) {
      minX = maxX = x;
      minY = maxY = y;
      hasBounds = true;
    } else {
      minX = (std::min)(minX, x);
      maxX = (std::max)(maxX, x);
      minY = (std::min)(minY, y);
      maxY = (std::max)(maxY, y);
    }
  };

  if (!m_snapshot.backingImage.isNull()) {
    expand(0.0, 0.0);
    expand(static_cast<double>(m_snapshot.backingImage.width()),
           static_cast<double>(m_snapshot.backingImage.height()));
  }

  for (const auto& cmd : m_snapshot.drawCommands) {
    switch (cmd.op) {
      case GRIDLOCK_DRAW_LINE:
        expand(cmd.x, cmd.y);
        expand(cmd.w, cmd.h);
        break;
      case GRIDLOCK_DRAW_POLYLINE:
        for (const QPointF& pt : cmd.points) expand(pt.x(), pt.y());
        break;
      case GRIDLOCK_DRAW_RECT:
        expand(cmd.x, cmd.y);
        expand(cmd.x + cmd.w, cmd.y + cmd.h);
        break;
      case GRIDLOCK_DRAW_CIRCLE:
        expand(cmd.x - cmd.radius, cmd.y - cmd.radius);
        expand(cmd.x + cmd.radius, cmd.y + cmd.radius);
        break;
      case GRIDLOCK_DRAW_TEXT:
        expand(cmd.x, cmd.y);
        break;
      default:
        break;
    }
  }

  if (!hasBounds) return QRectF(0.0, 0.0, 1.0, 1.0);
  double dx = maxX - minX;
  double dy = maxY - minY;
  if (dx < 1e-6) { minX -= 0.5; maxX += 0.5; dx = 1.0; }
  if (dy < 1e-6) { minY -= 0.5; maxY += 0.5; dy = 1.0; }
  if (m_snapshot.backingImage.isNull()) {
    const double padX = dx * 0.05;
    const double padY = dy * 0.05;
    minX -= padX; maxX += padX;
    minY -= padY; maxY += padY;
  }
  return QRectF(minX, minY, maxX - minX, maxY - minY);
}

QPointF PluginCanvasWidget::worldToScreen(const QPointF& worldPt,
                                          const QRectF& plot,
                                          const QRectF& world) const {
  const double nx = (worldPt.x() - world.left()) / (std::max)(1e-9, world.width());
  const double ny = (worldPt.y() - world.top()) / (std::max)(1e-9, world.height());
  const QPointF center = plot.center();
  const double baseX = plot.left() + nx * plot.width();
  const double baseY = plot.top() + ny * plot.height();
  return QPointF(center.x() + (baseX - center.x()) * m_zoom + m_panPx.x(),
                 center.y() + (baseY - center.y()) * m_zoom + m_panPx.y());
}

QPointF PluginCanvasWidget::screenToWorld(const QPointF& screenPt,
                                          const QRectF& plot,
                                          const QRectF& world) const {
  const QPointF center = plot.center();
  const double baseX = center.x() + (screenPt.x() - center.x() - m_panPx.x()) / (std::max)(1e-6, m_zoom);
  const double baseY = center.y() + (screenPt.y() - center.y() - m_panPx.y()) / (std::max)(1e-6, m_zoom);
  const double nx = (baseX - plot.left()) / (std::max)(1e-9, plot.width());
  const double ny = (baseY - plot.top()) / (std::max)(1e-9, plot.height());
  return QPointF(world.left() + nx * world.width(), world.top() + ny * world.height());
}

bool PluginCanvasWidget::mapWorldToGridCell(const QPointF& worldPt,
                                            int32_t* outRow,
                                            int32_t* outCol,
                                            float* outVal) const {
  const uint32_t rows = m_snapshot.gridRows > 0u
                            ? m_snapshot.gridRows
                            : static_cast<uint32_t>((std::max)(0, m_snapshot.backingImage.height()));
  const uint32_t cols = m_snapshot.gridCols > 0u
                            ? m_snapshot.gridCols
                            : static_cast<uint32_t>((std::max)(0, m_snapshot.backingImage.width()));
  if (rows == 0u || cols == 0u) return false;
  const int32_t col = static_cast<int32_t>(std::floor(worldPt.x()));
  const int32_t row = static_cast<int32_t>(std::floor(worldPt.y()));
  if (row < 0 || col < 0 || row >= static_cast<int32_t>(rows) || col >= static_cast<int32_t>(cols)) {
    return false;
  }
  if (outRow) *outRow = row;
  if (outCol) *outCol = col;
  if (outVal) {
    const qsizetype idx = static_cast<qsizetype>(row) * static_cast<qsizetype>(cols) + col;
    if (idx >= 0 && idx < m_snapshot.scalarGrid.size()) *outVal = m_snapshot.scalarGrid.at(idx);
  }
  return true;
}

void PluginCanvasWidget::paintEvent(QPaintEvent* /*event*/) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  const auto pal = ThemeManager::activePalette();
  QColor bgColor(pal.canvasHex);
  for (const auto& cmd : m_snapshot.drawCommands) {
    if (cmd.op == GRIDLOCK_DRAW_CLEAR) {
      bgColor = unpackRgba(cmd.rgbaFill != 0u ? cmd.rgbaFill : cmd.rgbaStroke, bgColor);
    }
  }
  p.fillRect(rect(), bgColor);

  const QRectF plot = plotRect();
  const QRectF world = computeWorldBounds();

  p.save();
  p.setClipRect(plot);

  if (!m_snapshot.backingImage.isNull()) {
    const QPointF tl = worldToScreen(QPointF(0.0, 0.0), plot, world);
    const QPointF br = worldToScreen(QPointF(static_cast<double>(m_snapshot.backingImage.width()),
                                             static_cast<double>(m_snapshot.backingImage.height())),
                                     plot, world);
    const QRectF imgRect(tl, br);
    const bool crispPixels = (m_snapshot.backingImage.width() <= 128 && m_snapshot.backingImage.height() <= 128);
    p.setRenderHint(QPainter::SmoothPixmapTransform, !crispPixels);
    p.drawImage(imgRect, m_snapshot.backingImage);
  }

  const QColor defaultStroke(pal.accentHex);
  const QColor defaultText(pal.textHex);
  for (const auto& cmd : m_snapshot.drawCommands) {
    if (cmd.op == GRIDLOCK_DRAW_CLEAR) continue;
    const QColor stroke = unpackRgba(cmd.rgbaStroke, defaultStroke);
    const QColor fill = (cmd.rgbaFill != 0u) ? unpackRgba(cmd.rgbaFill, Qt::transparent) : Qt::transparent;
    QPen pen(stroke, (std::max)(0.5, static_cast<double>(cmd.strokeWidth)));
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);

    switch (cmd.op) {
      case GRIDLOCK_DRAW_LINE: {
        p.setPen(pen);
        p.drawLine(worldToScreen(QPointF(cmd.x, cmd.y), plot, world),
                   worldToScreen(QPointF(cmd.w, cmd.h), plot, world));
        break;
      }
      case GRIDLOCK_DRAW_POLYLINE: {
        if (cmd.points.size() >= 2) {
          QPainterPath path;
          path.moveTo(worldToScreen(cmd.points.first(), plot, world));
          for (int i = 1; i < cmd.points.size(); ++i) {
            path.lineTo(worldToScreen(cmd.points.at(i), plot, world));
          }
          p.setPen(pen);
          p.setBrush(Qt::NoBrush);
          p.drawPath(path);
        }
        break;
      }
      case GRIDLOCK_DRAW_RECT: {
        const QPointF p0 = worldToScreen(QPointF(cmd.x, cmd.y), plot, world);
        const QPointF p1 = worldToScreen(QPointF(cmd.x + cmd.w, cmd.y + cmd.h), plot, world);
        p.setPen(cmd.rgbaStroke != 0u ? pen : QPen(Qt::NoPen));
        p.setBrush(fill.alpha() > 0 ? QBrush(fill) : Qt::NoBrush);
        p.drawRect(QRectF(p0, p1).normalized());
        break;
      }
      case GRIDLOCK_DRAW_CIRCLE: {
        const QPointF c = worldToScreen(QPointF(cmd.x, cmd.y), plot, world);
        const QPointF edge = worldToScreen(QPointF(cmd.x + cmd.radius, cmd.y + cmd.radius), plot, world);
        const double rx = (std::max)(1.0, std::abs(edge.x() - c.x()));
        const double ry = (std::max)(1.0, std::abs(edge.y() - c.y()));
        p.setPen(cmd.rgbaStroke != 0u ? pen : QPen(Qt::NoPen));
        p.setBrush(fill.alpha() > 0 ? QBrush(fill) : Qt::NoBrush);
        p.drawEllipse(c, rx, ry);
        break;
      }
      case GRIDLOCK_DRAW_TEXT: {
        if (!cmd.text.isEmpty()) {
          p.setPen(unpackRgba(cmd.rgbaStroke, defaultText));
          p.setFont(ThemeManager::uiFont(std::clamp(static_cast<double>(cmd.fontPt), 6.5, 28.0)));
          p.drawText(worldToScreen(QPointF(cmd.x, cmd.y), plot, world), cmd.text);
        }
        break;
      }
      default:
        break;
    }
  }
  p.restore();

  p.setPen(QPen(QColor(pal.borderHex), 1.0));
  p.setBrush(Qt::NoBrush);
  p.drawRect(plot);

  const QRect readoutRect(0, height() - kReadoutBarHeightPx, width(), kReadoutBarHeightPx);
  p.fillRect(readoutRect, QColor(pal.headerHex));
  p.setPen(QColor(pal.borderHex));
  p.drawLine(readoutRect.topLeft(), readoutRect.topRight());

  QString readoutText;
  if (m_hoverActive && plot.contains(m_hoverScreenPos)) {
    const QPointF wp = screenToWorld(m_hoverScreenPos, plot, world);
    int32_t row = -1, col = -1;
    float val = 0.0f;
    if (mapWorldToGridCell(wp, &row, &col, &val) && !m_snapshot.scalarGrid.isEmpty()) {
      readoutText = QStringLiteral("x=%1  y=%2  cell=[%3,%4]  val=%5  zoom=%6%")
                        .arg(wp.x(), 0, 'f', 2)
                        .arg(wp.y(), 0, 'f', 2)
                        .arg(row)
                        .arg(col)
                        .arg(static_cast<double>(val), 0, 'g', 4)
                        .arg(std::lround(m_zoom * 100.0));
    } else if (row >= 0 && col >= 0) {
      readoutText = QStringLiteral("x=%1  y=%2  px=[%3,%4]  zoom=%5%")
                        .arg(wp.x(), 0, 'f', 2)
                        .arg(wp.y(), 0, 'f', 2)
                        .arg(row)
                        .arg(col)
                        .arg(std::lround(m_zoom * 100.0));
    } else {
      readoutText = QStringLiteral("x=%1  y=%2  zoom=%3%")
                        .arg(wp.x(), 0, 'f', 2)
                        .arg(wp.y(), 0, 'f', 2)
                        .arg(std::lround(m_zoom * 100.0));
    }
  } else {
    readoutText = QStringLiteral("zoom=%1%  (wheel: zoom, drag: pan, double-click: reset)")
                      .arg(std::lround(m_zoom * 100.0));
  }
  p.setPen(QColor(pal.mutedTextHex));
  p.setFont(ThemeManager::codeFont(8.5));
  p.drawText(readoutRect.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, readoutText);
}

void PluginCanvasWidget::wheelEvent(QWheelEvent* event) {
  if (!event) return;
  const double step = (event->angleDelta().y() > 0) ? 1.15 : (1.0 / 1.15);
  const double nextZoom = std::clamp(m_zoom * step, 0.25, 64.0);
  if (std::abs(nextZoom - m_zoom) > 1e-6) {
    const QPointF cursor = event->position();
    const QPointF center = plotRect().center();
    const double ratio = nextZoom / m_zoom;
    m_panPx = (m_panPx + center - cursor) * ratio + cursor - center;
    m_zoom = nextZoom;
    update();
  }
  event->accept();
}

void PluginCanvasWidget::mousePressEvent(QMouseEvent* event) {
  if (!event) return;
  if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton) {
    m_panning = true;
    m_lastPanPos = event->pos();
    setCursor(Qt::ClosedHandCursor);
    event->accept();
    return;
  }
  if (event->button() == Qt::LeftButton) {
    setFocus(Qt::MouseFocusReason);
    m_leftPressed = true;
    m_leftPressPos = event->position();
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void PluginCanvasWidget::mouseMoveEvent(QMouseEvent* event) {
  if (!event) return;
  m_hoverActive = true;
  m_hoverScreenPos = event->position();
  if (m_panning) {
    const QPoint delta = event->pos() - m_lastPanPos;
    m_lastPanPos = event->pos();
    m_panPx += QPointF(delta.x(), delta.y());
  }
  update();
  event->accept();
}

void PluginCanvasWidget::mouseReleaseEvent(QMouseEvent* event) {
  if (!event) return;
  if (m_panning && (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton)) {
    m_panning = false;
    unsetCursor();
    event->accept();
    return;
  }
  if (m_leftPressed && event->button() == Qt::LeftButton) {
    m_leftPressed = false;
    const QPointF delta = event->position() - m_leftPressPos;
    if (m_registry && (delta.x() * delta.x() + delta.y() * delta.y()) < 16.0) {
      const QRectF plot = plotRect();
      const QRectF world = computeWorldBounds();
      const QPointF wp = screenToWorld(event->position(), plot, world);
      int32_t row = -1, col = -1;
      (void)mapWorldToGridCell(wp, &row, &col, nullptr);
      m_registry->invokeCanvasClick(
          m_panelId, static_cast<float>(wp.x()), static_cast<float>(wp.y()), row, col, 1);
    }
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

bool PluginCanvasWidget::event(QEvent* event) {
  if (event && event->type() == QEvent::ShortcutOverride && m_registry &&
      m_registry->hasCanvasKeyHandler(m_panelId)) {
    const auto* ke = static_cast<const QKeyEvent*>(event);
    switch (ke->key()) {
      case Qt::Key_Escape:
      case Qt::Key_Left:
      case Qt::Key_Right:
      case Qt::Key_Up:
      case Qt::Key_Down:
      case Qt::Key_Space:
      case Qt::Key_Return:
      case Qt::Key_Enter:
      case Qt::Key_Tab:
      case Qt::Key_Backspace:
        event->accept();
        return true;
      default:
        if (!ke->text().isEmpty() && ke->text().at(0).isPrint()) {
          event->accept();
          return true;
        }
        break;
    }
  }
  return QWidget::event(event);
}

void PluginCanvasWidget::keyPressEvent(QKeyEvent* event) {
  if (!event || !m_registry || !m_registry->hasCanvasKeyHandler(m_panelId)) {
    QWidget::keyPressEvent(event);
    return;
  }
  QString keyName;
  switch (event->key()) {
    case Qt::Key_Left: keyName = QStringLiteral("Left"); break;
    case Qt::Key_Right: keyName = QStringLiteral("Right"); break;
    case Qt::Key_Up: keyName = QStringLiteral("Up"); break;
    case Qt::Key_Down: keyName = QStringLiteral("Down"); break;
    case Qt::Key_Space: keyName = QStringLiteral("Space"); break;
    case Qt::Key_Return:
    case Qt::Key_Enter: keyName = QStringLiteral("Enter"); break;
    case Qt::Key_Escape: keyName = QStringLiteral("Escape"); break;
    case Qt::Key_Tab: keyName = QStringLiteral("Tab"); break;
    case Qt::Key_Backspace: keyName = QStringLiteral("Backspace"); break;
    default:
      keyName = (!event->text().isEmpty() && event->text().at(0).isPrint())
                    ? event->text()
                    : QKeySequence(event->key()).toString();
      break;
  }
  uint32_t mods = 0u;
  if (event->modifiers() & Qt::ShiftModifier) mods |= 1u;
  if (event->modifiers() & Qt::ControlModifier) mods |= 2u;
  if (event->modifiers() & Qt::AltModifier) mods |= 4u;
  if (event->modifiers() & Qt::MetaModifier) mods |= 8u;
  m_registry->invokeCanvasKey(m_panelId, keyName, event->key(), mods);
  event->accept();
}

void PluginCanvasWidget::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event && event->button() == Qt::LeftButton) {
    resetView();
    event->accept();
    return;
  }
  QWidget::mouseDoubleClickEvent(event);
}

void PluginCanvasWidget::leaveEvent(QEvent* event) {
  m_hoverActive = false;
  update();
  QWidget::leaveEvent(event);
}

}  // namespace gridlock::core::plugins
