/// @file PluginCanvasWidget.hpp
/// @brief Retained-mode 2D vector, scalar heatmap, and RGBA pixel-blit canvas widget for GridLock v2.0 plugins.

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

/// @brief Pure Qt6 `QPainter` and `QImage` canvas widget rendering retained plugin surfaces.
/// @par Capabilities
/// Renders retained vector draw lists, 256-entry colormap LUT heatmaps, and RGBA8888 pixel blits
/// submitted through `DeclarativeUiRegistry`. Supports mouse-wheel zoom, drag panning, double-click
/// view reset, scalar grid hover readouts, and click/keyboard dispatch back into the owning plugin.
class PluginCanvasWidget : public QWidget {
  Q_OBJECT

 public:
  /// @brief Constructs a canvas widget bound to `panelId` inside `registry`.
  /// @param panelId Declarative surface panel identifier.
  /// @param registry Owning declarative UI registry.
  /// @param parent Optional Qt parent widget.
  explicit PluginCanvasWidget(uint64_t panelId,
                              DeclarativeUiRegistry* registry,
                              QWidget* parent = nullptr);

  /// @brief Default virtual destructor.
  ~PluginCanvasWidget() override = default;

  /// @brief Returns the declarative panel ID rendered by this widget.
  /// @returns Assigned panel identifier.
  uint64_t panelId() const noexcept { return m_panelId; }

  /// @brief Pulls the latest `CanvasSurfaceSnapshot` from `DeclarativeUiRegistry` and schedules a repaint.
  void syncFromRegistry();

  /// @brief Resets interactive zoom (`1.0`) and pan (`0, 0`) back to the fitted world bounds.
  void resetView();

  /// @brief Returns the current rasterized `QImage` (used for inspection and headless tests).
  /// @returns Immutable reference to the cached raster `QImage`.
  const QImage& backingImage() const noexcept { return m_snapshot.backingImage; }

  /// @brief Converts a row-major `float` scalar grid into `QImage::Format_RGBA8888` using a 256-entry colormap LUT.
  /// @param data Row-major scalar grid values.
  /// @param rows Number of grid rows.
  /// @param cols Number of grid columns.
  /// @param vmin Minimum scalar value mapped to index `0`.
  /// @param vmax Maximum scalar value mapped to index `255`.
  /// @param cmap Colormap selection enum.
  /// @returns Rasterized RGBA8888 image.
  static QImage scalarGridToImage(const float* data,
                                  uint32_t rows,
                                  uint32_t cols,
                                  float vmin,
                                  float vmax,
                                  gridlock_colormap_t cmap);

 protected:
  /// @brief Intercepts `ShortcutOverride` for keys when the canvas has a plugin key handler so application shortcuts do not swallow canvas controls.
  /// @param event Incoming Qt event.
  /// @returns True if the event was handled.
  bool event(QEvent* event) override;

  /// @brief Paints the backing image, retained vector draw commands, and scalar hover readout overlay.
  /// @param event Paint event region.
  void paintEvent(QPaintEvent* event) override;

  /// @brief Zooms around the cursor position on mouse wheel scroll.
  /// @param event Wheel scroll event.
  void wheelEvent(QWheelEvent* event) override;

  /// @brief Begins panning or tracks a click candidate for plugin click dispatch.
  /// @param event Mouse press event.
  void mousePressEvent(QMouseEvent* event) override;

  /// @brief Updates drag pan offsets or scalar hover tooltip coordinates.
  /// @param event Mouse move event.
  void mouseMoveEvent(QMouseEvent* event) override;

  /// @brief Finishes panning or dispatches a world/grid click to the owning plugin.
  /// @param event Mouse release event.
  void mouseReleaseEvent(QMouseEvent* event) override;

  /// @brief Resets zoom and pan on double-click.
  /// @param event Mouse double-click event.
  void mouseDoubleClickEvent(QMouseEvent* event) override;

  /// @brief Forwards key presses to the plugin's registered canvas key handler.
  /// @param event Key press event.
  void keyPressEvent(QKeyEvent* event) override;

  /// @brief Clears the hover readout when the cursor leaves the canvas.
  /// @param event Leave event.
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
