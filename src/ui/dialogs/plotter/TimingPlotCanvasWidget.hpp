/**
 * @file TimingPlotCanvasWidget.hpp
 * @brief Pure-QPainter interactive Bar/Line/Scatter plot canvas with hover crosshair and PNG/SVG export.
 */

#pragma once

#include "TimingPlotDataset.hpp"

#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QWidget>

namespace gridlock::ui {

/// @brief Pure-QPainter interactive chart widget for Timepoints and Caliper profiling datasets.
class TimingPlotCanvasWidget : public QWidget {
  Q_OBJECT

 public:
  explicit TimingPlotCanvasWidget(QWidget* parent = nullptr);
  ~TimingPlotCanvasWidget() override = default;

  /// @brief Replaces the active dataset and switches to its recommended chart type.
  void setDataset(const PlotDataset& dataset);
  /// @brief Returns the active dataset.
  [[nodiscard]] const PlotDataset& dataset() const noexcept { return m_dataset; }

  /// @brief Sets the active visualization style (Bar, Line, or Scatter).
  void setChartType(PlotChartType type);
  /// @brief Returns the active visualization style.
  [[nodiscard]] PlotChartType chartType() const noexcept { return m_chartType; }

  /// @brief Renders the current chart offscreen into a crisp `QImage` at `@p logicalSize * @p dpr`.
  [[nodiscard]] QImage renderToImage(const QSize& logicalSize, qreal dpr = 2.0) const;
  /// @brief Saves a rendered PNG image to @p filePath.
  bool renderToPng(const QString& filePath, const QSize& logicalSize, qreal dpr = 2.0,
                   QString* errorOut = nullptr) const;
  /// @brief Renders vector SVG output to @p filePath when `Qt6::Svg` is available.
  bool renderToSvg(const QString& filePath, const QSize& logicalSize,
                   QString* errorOut = nullptr) const;

  /// @brief Returns true when `Qt6::Svg` (`QSvgGenerator`) is compiled in.
  [[nodiscard]] static bool isSvgExportAvailable() noexcept;

 signals:
  /// @brief Emitted when the hovered point summary changes (empty when pointer leaves).
  void hoverSummaryChanged(const QString& summary);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent* event) override;

 private:
  struct HoverHit {
    bool valid = false;
    int seriesIndex = -1;
    int pointIndex = -1;
    QPointF screenPos;
    QString seriesName;
    QString xLabel;
    double yValue = 0.0;
    QString unit;
  };

  void paintTo(QPainter& painter, const QRectF& bounds, bool drawHover) const;
  [[nodiscard]] QRectF computePlotRect(const QRectF& bounds, bool hasLegend, bool hasSubtitle) const;
  [[nodiscard]] HoverHit findNearestHover(const QPointF& pos, const QRectF& bounds) const;
  [[nodiscard]] static QColor seriesColor(int index, bool isDark);

  PlotDataset m_dataset;
  PlotChartType m_chartType = PlotChartType::Bar;
  QPointF m_hoverPos{-1.0, -1.0};
  bool m_hasHover = false;
};

}  // namespace gridlock::ui
