/**
 * @file CaliperFlamegraphWidget.hpp
 * @brief Interactive pure-QPainter Flamegraph / Icicle canvas for Caliper profiles.
 */

#pragma once

#include "CaliperProfileModel.hpp"

#include <QImage>
#include <QMap>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>
#include <QWidget>

namespace gridlock::ui {

/// @brief Interactive Flamegraph / Icicle canvas with zoom, search highlight, delta coloring, and PNG/SVG export.
class CaliperFlamegraphWidget : public QWidget {
  Q_OBJECT

 public:
  explicit CaliperFlamegraphWidget(QWidget* parent = nullptr);
  ~CaliperFlamegraphWidget() override = default;

  /// @brief Loads @p run and rebuilds the frame layout.
  void setRun(const CaliperRun& run);
  /// @brief Provides optional per-path delta percentage map for Color-by-Delta mode.
  void setDeltaMap(const QMap<QString, double>& deltaPctByPath);

  /// @brief Switches between Flamegraph (false = root at bottom) and Icicle (true = root at top).
  void setIcicleMode(bool icicle);
  [[nodiscard]] bool isIcicleMode() const noexcept { return m_icicleMode; }

  /// @brief Enables green/red delta heatmap coloring when comparison deltas are present.
  void setColorByDelta(bool enabled);
  [[nodiscard]] bool isColorByDelta() const noexcept { return m_colorByDelta; }

  /// @brief Sets case-insensitive search query; dims non-matching frames and reports matched total %.
  void setSearchFilter(const QString& query);
  [[nodiscard]] double matchedTotalPercent() const noexcept { return m_matchedTotalPct; }

  /// @brief Zooms into @p path (or resets to full tree when empty).
  void zoomToPath(const QString& path);
  /// @brief Resets zoom back to the full profile root.
  void resetZoom();
  [[nodiscard]] QString currentZoomPath() const { return m_zoomRootPath; }
  [[nodiscard]] const QVector<CaliperFlameFrame>& frames() const noexcept { return m_frames; }

  /// @brief Renders the current Flamegraph/Icicle offscreen into a high-DPI `QImage`.
  [[nodiscard]] QImage renderToImage(const QSize& logicalSize, qreal dpr = 2.0) const;
  /// @brief Exports the current view to vector SVG when `Qt6::Svg` is available.
  bool renderToSvg(const QString& filePath, const QSize& logicalSize,
                   QString* errorOut = nullptr) const;

 signals:
  void frameHovered(const CaliperFlameFrame& frame, bool valid);
  void frameSelected(const CaliperFlameFrame& frame);
  void zoomPathChanged(const QString& path);
  void searchMatchPercentChanged(double pct);
  void filterTableByRegionRequested(const QString& regionPath);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;

 private:
  void rebuildFrames();
  [[nodiscard]] QRectF frameRect(const CaliperFlameFrame& frame, const QRectF& bounds,
                                 int maxDepth) const;
  [[nodiscard]] int hitTestFrame(const QPointF& pos, const QRectF& bounds) const;
  [[nodiscard]] bool frameMatchesSearch(const CaliperFlameFrame& frame) const;
  [[nodiscard]] QColor frameColor(const CaliperFlameFrame& frame, bool isDark) const;
  void paintTo(QPainter& painter, const QRectF& bounds, bool drawHover) const;

  CaliperRun m_run;
  QMap<QString, double> m_deltaMap;
  QVector<CaliperFlameFrame> m_frames;
  QString m_zoomRootPath;
  QString m_searchQuery;
  double m_matchedTotalPct = 0.0;
  bool m_icicleMode = false;
  bool m_colorByDelta = false;
  int m_hoveredIndex = -1;
  int m_selectedIndex = -1;
  int m_maxDepth = 0;
};

}  // namespace gridlock::ui
