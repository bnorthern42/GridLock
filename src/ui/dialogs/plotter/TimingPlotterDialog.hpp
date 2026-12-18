/**
 * @file TimingPlotterDialog.hpp
 * @brief Lightweight pure-QPainter dialog for plotting Timepoints and Caliper reports with PNG/SVG/CSV export.
 */

#pragma once

#include "TimingPlotCanvasWidget.hpp"

#include <QDialog>
#include <QString>

class QComboBox;
class QLabel;
class QPushButton;

namespace gridlock::ui {

/// @brief Parented dialog displaying a `TimingPlotCanvasWidget` with chart controls and export actions.
class TimingPlotterDialog : public QDialog {
  Q_OBJECT

 public:
  explicit TimingPlotterDialog(QWidget* parent = nullptr);
  ~TimingPlotterDialog() override = default;

  /// @brief Loads @p dataset into the canvas and updates window title, chart selector, and status bar.
  void setDataset(const PlotDataset& dataset);
  /// @brief Returns the underlying interactive plot canvas.
  [[nodiscard]] TimingPlotCanvasWidget* canvas() const noexcept { return m_canvas; }

  /// @brief Exports the current chart directly to PNG at @p dpr scale.
  bool exportPng(const QString& filePath, qreal dpr = 2.0, QString* errorOut = nullptr);
  /// @brief Exports the current chart directly to vector SVG when `Qt6::Svg` is available.
  bool exportSvg(const QString& filePath, QString* errorOut = nullptr);
  /// @brief Exports the exact plotted series directly to CSV.
  bool exportCsv(const QString& filePath, QString* errorOut = nullptr);
  /// @brief Copies a crisp 2x rendered image of the current chart to the system clipboard.
  void copyImageToClipboard();

  /// @brief Re-applies active ThemeManager styling.
  Q_INVOKABLE void reloadStyle();

 private:
  void promptExportPng();
  void promptExportSvg();
  void promptExportCsv();
  [[nodiscard]] qreal selectedExportScale() const;
  [[nodiscard]] QString suggestedBaseFileName() const;
  void updateStatusSummary();

  QComboBox* m_chartTypeCombo = nullptr;
  QComboBox* m_scaleCombo = nullptr;
  QPushButton* m_exportPngBtn = nullptr;
  QPushButton* m_exportSvgBtn = nullptr;
  QPushButton* m_exportCsvBtn = nullptr;
  QPushButton* m_copyImageBtn = nullptr;
  TimingPlotCanvasWidget* m_canvas = nullptr;
  QLabel* m_statusLabel = nullptr;
  QLabel* m_hoverLabel = nullptr;
};

}  // namespace gridlock::ui
