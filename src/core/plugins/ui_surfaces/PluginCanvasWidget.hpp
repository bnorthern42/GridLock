// Retained-mode 2D vector, scalar heatmap, and RGBA pixel-blit canvas widget
// for GridLock v2.0 plugins.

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

// Pure Qt6 `QPainter` and `QImage` canvas widget rendering retained vector draw
// lists, 256-entry colormap LUT heatmaps, and RGBA8888 pixel blits submitted
// through `DeclarativeUiRegistry`.
//
// Supports mouse-wheel zoom, drag panning, double-click view reset, scalar
// grid hover readouts, and click/keyboard dispatch back into the owning
// plugin.
class PluginCanvasWidget : public QWidget {
  Q_OBJECT

 public:
  // Constructs a canvas widget bound to `panelId` inside `registry`.
  explicit PluginCanvasWidget(uint64_t panelId,
                              DeclarativeUiRegistry* registry,
                              QWidget* parent = nullptr);

  // Default virtual destructor.
  ~PluginCanvasWidget() override = default;

  // Returns the declarative panel ID rendered by this widget.
  uint64_t panelId() const noexcept { return m_panelId; }

  // Pulls the latest `CanvasSurfaceSnapshot` from `DeclarativeUiRegistry` and
  // schedules a repaint.
  void syncFromRegistry();

  // Resets interactive zoom (`1.0`) and pan (`0, 0`) back to the fitted world
  // bounds.
  void resetView();

  // Returns the current rasterized `QImage` (used for inspection and headless
  // tests).
  const QImage& backingImage() const noexcept { return m_snapshot.backingImage; }

  // Converts a row-major `float` scalar grid into a `QImage::Format_RGBA8888`
  // using a 256-entry colormap LUT.
  static QImage scalarGridToImage(const float* data,
                                  uint32_t rows,
                                  uint32_t cols,
                                  float vmin,
                                  float vmax,
                                  gridlock_colormap_t cmap);

 protected:
  // Intercepts `ShortcutOverride` for keys when the canvas has a plugin key
  // handler so application shortcuts do not swallow canvas controls.
  bool event(QEvent* event) override;
  // Paints the backing image, retained vector draw commands, and scalar hover
  // readout overlay.
  void paintEvent(QPaintEvent* event) override;
  // Zooms around the cursor position on mouse wheel scroll.
  void wheelEvent(QWheelEvent* event) override;
  // Begins panning or tracks a click candidate for plugin click dispatch.
  void mousePressEvent(QMouseEvent* event) override;
  // Updates drag pan offsets or scalar hover tooltip coordinates.
  void mouseMoveEvent(QMouseEvent* event) override;
  // Finishes panning or dispatches a world/grid click to the owning plugin.
  void mouseReleaseEvent(QMouseEvent* event) override;
  // Resets zoom and pan on double-click.
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  // Forwards key presses to the plugin's registered canvas key handler.
  void keyPressEvent(QKeyEvent* event) override;
  // Clears the hover readout when the cursor leaves the canvas.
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
