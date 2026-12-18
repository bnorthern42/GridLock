/**
 * @file TimingPlotDataset.hpp
 * @brief Lightweight data model and conversion helpers for plotting Timepoints and Caliper reports.
 */

#pragma once

#include "../../../core/execution_control/TimepointTracker.hpp"
#include "../../../core/hpc/analysis/CaliperQueryParser.hpp"

#include <QString>
#include <QStringList>
#include <QVector>

namespace gridlock::ui {

/// @brief Supported chart visualizations in `TimingPlotCanvasWidget`.
enum class PlotChartType { Bar, Line, Scatter };

/// @brief Origin of a plotted dataset.
enum class PlotSourceKind { Timepoints, Caliper, Custom };

/// @brief One numeric series for bar, line, or scatter plotting.
struct PlotSeries {
  QString name;
  QVector<double> xValues;
  QVector<double> yValues;
  QStringList categories;
  QString unit;

  [[nodiscard]] int pointCount() const noexcept { return static_cast<int>(yValues.size()); }
  [[nodiscard]] bool isEmpty() const noexcept { return yValues.isEmpty(); }
};

/// @brief Complete dataset rendered by `TimingPlotCanvasWidget` and exported to CSV/PNG/SVG.
struct PlotDataset {
  QString title;
  QString subtitle;
  QString xAxisLabel;
  QString yAxisLabel;
  QString unit;
  PlotSourceKind source = PlotSourceKind::Custom;
  PlotChartType recommendedChartType = PlotChartType::Bar;
  QVector<PlotSeries> series;

  /// @brief Returns true when no series has any data points.
  [[nodiscard]] bool isEmpty() const noexcept;
  /// @brief Returns true when the primary series uses discrete category labels on the X axis.
  [[nodiscard]] bool isCategorical() const noexcept;
  /// @brief Returns total number of data points summed across all series.
  [[nodiscard]] int totalPointCount() const noexcept;
  /// @brief Computes safe `[minY, maxY]` bounds across all finite Y values (handles empty/single-point).
  void computeYBounds(double& outMinY, double& outMaxY) const noexcept;
  /// @brief Computes safe `[minX, maxX]` bounds across all finite X values (handles empty/single-point).
  void computeXBounds(double& outMinX, double& outMaxX) const noexcept;

  /// @brief Serializes the exact plotted series into RFC-4180 CSV text.
  [[nodiscard]] QString toCsv() const;
  /// @brief Writes `toCsv()` atomically to @p filePath.
  bool exportCsv(const QString& filePath, QString* errorOut = nullptr) const;

  /// @brief Converts recorded timepoint hit intervals and/or per-rank summary into a plottable dataset.
  [[nodiscard]] static PlotDataset fromTimepoints(
      const QVector<core::execution::TimepointHitEntry>& hits,
      const core::execution::TimepointSummary* summary = nullptr,
      const QString& title = QString());

  /// @brief Converts a parsed `cali-query` report into a plottable dataset, honoring @p filterText.
  [[nodiscard]] static PlotDataset fromCaliperReport(
      const core::CaliperParsedReport& report,
      const QString& title = QString(),
      const QString& filterText = QString());
};

}  // namespace gridlock::ui
