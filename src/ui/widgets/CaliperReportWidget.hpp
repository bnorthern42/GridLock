/// @file CaliperReportWidget.hpp
/// @brief Interactive `cali-query` report viewer widget styled via ThemeManager.

#pragma once

#include "../../core/hpc/analysis/CaliperQueryParser.hpp"
#include "../../core/process/ProcessTypes.hpp"

#include <memory>

#include <QPointer>
#include <QProcess>
#include <QString>
#include <QWidget>

class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QTableWidget;

namespace gridlock::ui {

class CaliperProfilerView;

/// @brief Sortable tabular viewer running `cali-query` asynchronously on `.cali` captures.
class CaliperReportWidget : public QWidget {
  Q_OBJECT

 public:
  explicit CaliperReportWidget(QWidget* parent = nullptr);
  ~CaliperReportWidget() override;

  /// @brief Asynchronously runs `cali-query` on @p filePath without blocking the GUI thread.
  void loadCaliFile(const QString& filePath);

  /// @brief Re-runs `cali-query` on the currently loaded `.cali` file path, if any.
  void refreshReport();

  /// @brief Populates the viewer directly from raw `cali-query` stdout text.
  void populateFromRawOutput(const QString& rawOutput, const QString& sourceLabel = QString());

  /// @brief Filters visible table rows case-insensitively across all columns.
  void setFilterText(const QString& text);

  /// @brief Overrides `cali-query` binary lookup for deterministic testing (`"__missing__"` forces missing state).
  void setCaliQueryExecutableOverride(const QString& overridePath);

  /// @brief Builds the row right-click context menu (`Copy Row`, `Copy Region Path`, `Filter by Region`).
  [[nodiscard]] QMenu* createRowContextMenu(int row, QWidget* menuParent = nullptr);

  /// @brief Re-applies active ThemeManager colors and typography.
  Q_INVOKABLE void reloadStyle();

  /// @brief Opens the Array & Timing Plotter preloaded with the current (filtered) Caliper report.
  void openPlotter();

  /// @name Introspection Accessors (Used by Unit/UI Tests)
  /// @{
  [[nodiscard]] QTableWidget* reportTable() const noexcept { return m_table; }
  [[nodiscard]] QLineEdit* filterEdit() const noexcept { return m_filterEdit; }
  [[nodiscard]] QLabel* emptyStateLabel() const noexcept { return m_emptyStateLabel; }
  [[nodiscard]] QLabel* statusBannerLabel() const noexcept { return m_statusLabel; }
  [[nodiscard]] QPushButton* plotReportButton() const noexcept { return m_plotReportBtn; }
  [[nodiscard]] CaliperProfilerView* profilerView() const noexcept { return m_profilerView; }
  [[nodiscard]] QTabWidget* viewTabs() const noexcept { return m_viewTabs; }
  [[nodiscard]] QString currentFilePath() const { return m_currentFilePath; }
  [[nodiscard]] QString rawOutput() const { return m_rawOutput; }
  [[nodiscard]] const core::CaliperParsedReport& lastParsedReport() const noexcept { return m_lastReport; }
  [[nodiscard]] bool isEmptyStateVisible() const;
  /// @}

 private:
  QString resolveCaliQueryExecutable() const;
  void startCaliQuery(const QString& exe, const QString& filePath);
  void showEmptyState(const QString& message);
  void applyRowFilter();
  void cancelRunningQuery();

  QPushButton* m_openBtn = nullptr;
  QPushButton* m_refreshBtn = nullptr;
  QLineEdit* m_filterEdit = nullptr;
  QPushButton* m_copyRawBtn = nullptr;
  QPushButton* m_plotReportBtn = nullptr;
  QLabel* m_statusLabel = nullptr;
  QTabWidget* m_viewTabs = nullptr;
  QStackedWidget* m_stack = nullptr;
  QLabel* m_emptyStateLabel = nullptr;
  QTableWidget* m_table = nullptr;
  CaliperProfilerView* m_profilerView = nullptr;

  std::shared_ptr<core::process::ProcessHandle> m_queryHandle;
  uint64_t m_queryGeneration = 0;
  QString m_currentFilePath;
  QString m_rawOutput;
  QString m_sourceLabel;
  core::CaliperParsedReport m_lastReport;
  QString m_executableOverride;
  int m_regionColumn = 0;
};

}  // namespace gridlock::ui
