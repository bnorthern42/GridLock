/**
 * @file PluginCanvasWidget.hpp
 * @brief Retained-mode 2D vector, scalar heatmap, and RGBA pixel-blit canvas widget for GridLock v2.0 plugins.
 */

#pragma once

#include "DeclarativeUiRegistry.hpp"

#include <cstdint>

#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QWidget>

namespace gridlock::core::plugins {

/**
 * @class PluginCanvasWidget
 * @brief Pure Qt6 `QPainter` + `QImage` canvas supporting retained draw lists, 256-entry colormap
 *        LUT heatmaps, RGBA8888 blitting, wheel zoom, drag pan, double-click reset, and click dispatch.
 */
class PluginCanvasWidget : public QWidget {
  Q_OBJECT

 public:
  explicit PluginCanvasWidget(uint64_t panelId,
                              DeclarativeUiRegistry* registry,
                              QWidget* parent = nullptr);
  ~PluginCanvasWidget() override = default;

  uint64_t panelId() const noexcept { return m_panelId; }

  /** @brief Pulls the latest retained draw list and backing QImage from DeclarativeUiRegistry. */
  void syncFromRegistry();

  /** @brief Resets interactive zoom and pan back to the fitted world view. */
  void resetView();

  /** @brief Returns the current backing QImage (for inspection and headless tests). */
  const QImage& backingImage() const noexcept { return m_snapshot.backingImage; }

  /** @brief Converts a row-major `float` scalar grid into a `QImage::Format_RGBA8888` using a 256-entry LUT. */
  static QImage scalarGridToImage(const float* data,
                                  uint32_t rows,
                                  uint32_t cols,
                                  float vmin,
                                  float vmax,
                                  gridlock_colormap_t cmap);

 protected:
  bool event(QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void leaveEvent(QEvent* event) override;

 private:
  QRectF plotRect() const;
  QRectF computeWorldBounds() const;
  QPointF worldToScreen(const QPointF& worldPt, const QRectF& plot, const QRectF& world) const;
  QPointF screenToWorld(const QPointF& screenPt, const QRectF& plot, const QRectF& world) const;
  bool mapWorldToGridCell(const QPointF& worldPt, int32_t* outRow, int32_t* outCol, float* outVal) const;

  uint64_t m_panelId = GRIDLOCK_INVALID_PANEL_ID;
  QPointer<DeclarativeUiRegistry> m_registry;
  CanvasSurfaceSnapshot m_snapshot;
  double m_zoom = 1.0;
  QPointF m_panPx = {0.0, 0.0};
  bool m_panning = false;
  QPoint m_lastPanPos;
  bool m_leftPressed = false;
  QPointF m_leftPressPos;
  bool m_hoverActive = false;
  QPointF m_hoverScreenPos;
};

}  // namespace gridlock::core::plugins
