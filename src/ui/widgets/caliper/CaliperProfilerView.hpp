/**
 * @file CaliperProfilerView.hpp
 * @brief Unified Caliper Flamegraph, Swimlane Timeline, Multi-Run Compare, and Metadata Inspector widget.
 */

#pragma once

#include "CaliperFlamegraphWidget.hpp"
#include "CaliperProfileModel.hpp"
#include "CaliperTimelineWidget.hpp"
#include "../../dialogs/plotter/TimingPlotCanvasWidget.hpp"
#include "../../../core/process/ProcessTypes.hpp"

#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

#include <memory>

class QLabel;
class QLineEdit;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTableWidget;

namespace gridlock::ui {

/// @brief Linked Flamegraph, Swimlane Timeline, Run Comparison, and Metadata Inspector view.
class CaliperProfilerView : public QWidget {
  Q_OBJECT

 public:
  enum class ActiveMode { Flamegraph = 0, Timeline = 1, Compare = 2 };

  explicit CaliperProfilerView(QWidget* parent = nullptr);
  ~CaliperProfilerView() override;

  /// @brief Loads a primary `.cali` file asynchronously via `cali-query`.
  void loadCaliFile(const QString& filePath);
  /// @brief Loads an additional `.cali` file asynchronously for side-by-side run comparison.
  void addComparisonRun(const QString& filePath);

  /// @brief Populates the primary run directly from parsed `CaliperRun` data (or raw `cali-query` output).
  void setPrimaryRun(const CaliperRun& run);
  void setPrimaryFromRawOutput(const QString& rawOutput, const QString& filePath = QString(),
                               const QString& label = QString());
  /// @brief Appends a parsed comparison run and updates delta highlights and the Compare view.
  void addComparisonRunData(const CaliperRun& run);

  /// @brief Switches the active visualization mode (`Flamegraph`, `Timeline`, `Compare`).
  void setActiveMode(ActiveMode mode);
  [[nodiscard]] ActiveMode activeMode() const noexcept { return m_activeMode; }

  /// @brief Re-applies active ThemeManager styling.
  Q_INVOKABLE void reloadStyle();

  /// @name Introspection Accessors
  /// @{
  [[nodiscard]] CaliperFlamegraphWidget* flamegraphWidget() const noexcept { return m_flamegraph; }
  [[nodiscard]] CaliperTimelineWidget* timelineWidget() const noexcept { return m_timeline; }
  [[nodiscard]] TimingPlotCanvasWidget* comparePlotCanvas() const noexcept { return m_compareCanvas; }
  [[nodiscard]] QTableWidget* compareTable() const noexcept { return m_compareTable; }
  [[nodiscard]] QTableWidget* metadataTable() const noexcept { return m_metadataTable; }
  [[nodiscard]] QTableWidget* spanInspectorTable() const noexcept { return m_spanTable; }
  [[nodiscard]] const QVector<CaliperRun>& loadedRuns() const noexcept { return m_runs; }
  /// @}

 signals:
  void filterTableByRegionRequested(const QString& regionPath);

 private:
  void startAsyncCaliQuery(const QString& filePath, bool isComparison);
  void refreshAllViews();
  void rebuildBreadcrumbs(const QString& zoomPath);
  void rebuildCompareView();
  void populateMetadataInspector();
  void populateSpanInspector(const QString& path, double inclusiveMs, double exclusiveMs,
                             double pctTotal, uint64_t count,
                             const QMap<QString, QString>& attrs);
  void exportCurrentPng();
  void exportCurrentSvg();
  void exportCurrentCsv();

  ActiveMode m_activeMode = ActiveMode::Flamegraph;
  uint64_t m_primaryQueryGeneration = 0;
  QVector<std::shared_ptr<core::process::ProcessHandle>> m_queryHandles;
  QString m_currentZoomPath;
  QVector<CaliperRun> m_runs;

  QWidget* m_toolbarWidget = nullptr;
  QPushButton* m_openBtn = nullptr;
  QPushButton* m_addCompareBtn = nullptr;
  QPushButton* m_flameTabBtn = nullptr;
  QPushButton* m_timelineTabBtn = nullptr;
  QPushButton* m_compareTabBtn = nullptr;
  QPushButton* m_icicleToggleBtn = nullptr;
  QPushButton* m_deltaColorBtn = nullptr;
  QLineEdit* m_searchEdit = nullptr;
  QLabel* m_matchPctLabel = nullptr;
  QPushButton* m_fitBtn = nullptr;
  QPushButton* m_exportPngBtn = nullptr;
  QPushButton* m_exportSvgBtn = nullptr;
  QPushButton* m_exportCsvBtn = nullptr;
  QPushButton* m_inspectorToggleBtn = nullptr;

  QWidget* m_breadcrumbBar = nullptr;
  QSplitter* m_mainSplitter = nullptr;
  QStackedWidget* m_viewStack = nullptr;
  CaliperFlamegraphWidget* m_flamegraph = nullptr;
  CaliperTimelineWidget* m_timeline = nullptr;
  QWidget* m_comparePage = nullptr;
  TimingPlotCanvasWidget* m_compareCanvas = nullptr;
  QTableWidget* m_compareTable = nullptr;

  QWidget* m_inspectorPanel = nullptr;
  QLabel* m_inspectorRunLabel = nullptr;
  QTableWidget* m_metadataTable = nullptr;
  QLabel* m_inspectorSpanTitle = nullptr;
  QTableWidget* m_spanTable = nullptr;
};

}  // namespace gridlock::ui
