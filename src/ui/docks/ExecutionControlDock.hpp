/**
 * @file ExecutionControlDock.hpp
 * @brief Unified Execution Control Center dock widget (`ExecutionControlDock`) providing
 *        categorized event-point management, live filtering, 5-tab property editing,
 *        runtime policy views, execution state history, and preset configuration.
 */

#pragma once

#include "../../core/execution_control/ActionPipeline.hpp"
#include "../../core/execution_control/BackendCapabilities.hpp"
#include "../../core/execution_control/CheckpointManager.hpp"
#include "../../core/execution_control/EventPointRegistry.hpp"
#include "../../core/execution_control/TimepointTracker.hpp"
#include "../../core/hpc/IBackendCoordinator.hpp"
#include "../../core/process/ProcessTypes.hpp"
#include "../widgets/debugger/ActionPipelineEditorWidget.hpp"

#include <memory>

#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSizeGrip>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>
#include <QWidget>

class QHideEvent;
class QTimer;

namespace gridlock::ui {

/**
 * @class ExecutionControlDock
 * @brief Dockable Execution Control Center unifying Breakpoints, Watchpoints, Catchpoints,
 *        Tracepoints, MPI Events, Dependencies, Signal Disposition, Execution Scope,
 *        Checkpoints, Snapshots, Hit History, Groups & Presets, and Defaults.
 */
class ExecutionControlDock : public QDockWidget {
  Q_OBJECT

 public:
  enum class SidebarCategory {
    Breakpoints = 0,
    Watchpoints,
    Catchpoints,
    Tracepoints,
    Timepoints,
    MpiEvents,
    Dependencies,
    SignalDisposition,
    ExecutionScope,
    CaliperProfiler,
    Checkpoints,
    Snapshots,
    HitHistory,
    GroupsAndPresets,
    Defaults,
  };

  explicit ExecutionControlDock(
      core::execution::EventPointRegistry* registry = nullptr,
      core::execution::HitHistoryStore* historyStore = nullptr,
      QWidget* parent = nullptr);
  ~ExecutionControlDock() override;

  /** @brief Returns true once the dock's inner layout and controls have been materialized. */
  [[nodiscard]] bool isUiBuilt() const noexcept { return m_uiBuilt; }

  /** @brief Selects a left-sidebar navigation item and updates the main pane. */
  void selectCategory(SidebarCategory category);
  [[nodiscard]] SidebarCategory activeCategory() const noexcept { return m_activeCategory; }
  [[nodiscard]] static QString categoryTitle(SidebarCategory category);

  /** @brief Returns the live numeric badge count displayed next to an `EVENT POINTS` sidebar item. */
  [[nodiscard]] int categoryBadgeCount(SidebarCategory category) const;

  /** @brief Sets the live search filter (`Filter by location, type, rank...`) and refreshes rows. */
  void setFilterText(const QString& text);
  [[nodiscard]] QString filterText() const;

  /** @brief Focuses a specific event point ID, switching to its matching category and selecting its row. */
  bool focusEventPoint(uint64_t eventPointId);

  /** @brief Focuses the event point matching `(filePath, lineOneBased)` if registered. */
  bool focusSourceLocation(const QString& filePath, int lineOneBased);

  /** @brief Updates the footer backend badge (`GDB/MI3` / `LLDB`) and active MPI rank count. */
  void setBackendAndRankSummary(core::execution::DebuggerBackendKind backend, int activeRanks);

  /** @brief Binds the live backend coordinator for Signal Disposition, Execution Scope, and Checkpoints pages. */
  void setCoordinator(IBackendCoordinator* coordinator);

  /** @brief Binds the per-rank `CheckpointManager` displayed on the Checkpoints page. */
  void setCheckpointManager(core::execution::CheckpointManager* manager);

  /** @brief Binds the `TimepointTracker` displayed in the Timing Metrics tab (defaults to singleton). */
  void setTimepointTracker(core::execution::TimepointTracker* tracker);

  /** @brief Rebuilds badges, table rows, detail tabs, and footer counts from `EventPointRegistry`. */
  void refreshFromRegistry();

  /** @brief Focuses `eventPointId` and switches its detail card directly to the `Timing Metrics` tab. */
  bool openTimingMetricsForEventPoint(uint64_t eventPointId);

  /** @brief Switches to the `Hit History` page and optionally filters by `filterText` (e.g. `TM-001`). */
  void openHitHistoryFiltered(const QString& filterText = QString());

  /** @brief Builds the Event Points table right-click context menu for `eventPointId`. */
  [[nodiscard]] QMenu* createEventPointContextMenu(uint64_t eventPointId,
                                                   QWidget* menuParent = nullptr);

  /// @name Introspection Accessors (Used by UI Tests & MainWindow Cohesion)
  /// @{
  [[nodiscard]] uint64_t selectedEventPointId() const noexcept { return m_selectedEventPointId; }
  [[nodiscard]] QLineEdit* filterEdit() const { ensureUiBuilt(); return m_filterEdit; }
  [[nodiscard]] QPushButton* newEventPointButton() const { ensureUiBuilt(); return m_newEventPointBtn; }
  [[nodiscard]] QTableWidget* eventPointsTable() const { ensureUiBuilt(); return m_table; }
  [[nodiscard]] QSplitter* eventPointsSplitter() const { ensureUiBuilt(); return m_eventPointsSplitter; }
  [[nodiscard]] QSizeGrip* sizeGrip() const { ensureUiBuilt(); return m_sizeGrip; }
  [[nodiscard]] QTabWidget* detailTabs() const { ensureUiBuilt(); return m_detailTabs; }
  [[nodiscard]] QSize preferredFloatingSize(const QSize& maxBounds = {}) const;
  [[nodiscard]] QSpinBox* timepointStartLineSpin() const {
    ensureUiBuilt();
    return m_timepointStartLineSpin;
  }
  [[nodiscard]] QSpinBox* timepointEndLineSpin() const {
    ensureUiBuilt();
    return m_timepointEndLineSpin;
  }
  [[nodiscard]] QLineEdit* timepointStartScopeEdit() const {
    ensureUiBuilt();
    return m_timepointStartScopeEdit;
  }
  [[nodiscard]] QLineEdit* timepointEndScopeEdit() const {
    ensureUiBuilt();
    return m_timepointEndScopeEdit;
  }
  [[nodiscard]] QLineEdit* timepointStartFileEdit() const {
    ensureUiBuilt();
    return m_timepointStartFileEdit;
  }
  [[nodiscard]] QLineEdit* timepointEndFileEdit() const {
    ensureUiBuilt();
    return m_timepointEndFileEdit;
  }
  [[nodiscard]] ActionPipelineEditorWidget* actionPipelineEditor() const {
    ensureUiBuilt();
    return m_actionPipelineEditor;
  }
  [[nodiscard]] QStackedWidget* contentStack() const { ensureUiBuilt(); return m_contentStack; }
  [[nodiscard]] QTableWidget* signalDispositionTable() const { ensureUiBuilt(); return m_signalTable; }
  [[nodiscard]] QComboBox* schedulerLockingCombo() const { ensureUiBuilt(); return m_schedulerLockCombo; }
  [[nodiscard]] QLabel* schedulerLockStatusLabel() const { ensureUiBuilt(); return m_schedulerLockStatusLabel; }
  void setSchedulerLockingModeUi(const QString& mode, const QString& statusMessage = QString());
  [[nodiscard]] QTableWidget* groupsTable() const { ensureUiBuilt(); return m_groupsTable; }
  [[nodiscard]] QPushButton* toggleGroupButton() const { ensureUiBuilt(); return m_toggleGroupBtn; }
  [[nodiscard]] QPushButton* removeGroupButton() const { ensureUiBuilt(); return m_removeGroupBtn; }
  [[nodiscard]] QTableWidget* presetsTable() const { ensureUiBuilt(); return m_presetsTable; }
  [[nodiscard]] QLineEdit* presetNameEdit() const { ensureUiBuilt(); return m_presetNameEdit; }
  [[nodiscard]] QPushButton* savePresetButton() const { ensureUiBuilt(); return m_savePresetBtn; }
  [[nodiscard]] QPushButton* applyPresetButton() const { ensureUiBuilt(); return m_applyPresetBtn; }
  [[nodiscard]] QPushButton* removePresetButton() const { ensureUiBuilt(); return m_removePresetBtn; }
  void setPresetDirectoryForTesting(const QString& dirPath);
  [[nodiscard]] QTableWidget* checkpointsTable() const { ensureUiBuilt(); return m_checkpointsTable; }
  [[nodiscard]] QTableWidget* hitHistoryTable() const { ensureUiBuilt(); return m_hitHistoryTable; }
  [[nodiscard]] QLineEdit* hitHistoryFilterEdit() const {
    ensureUiBuilt();
    return m_hitHistoryFilterEdit;
  }
  [[nodiscard]] QTableWidget* timingMetricsTable() const { ensureUiBuilt(); return m_timingMetricsTable; }
  [[nodiscard]] QTableWidget* timingHitLogTable() const { ensureUiBuilt(); return m_timingHitLogTable; }
  [[nodiscard]] QLabel* timingSummaryLabel() const { ensureUiBuilt(); return m_timingSummaryLabel; }
  [[nodiscard]] QLabel* timingOutputBannerLabel() const {
    ensureUiBuilt();
    return m_timingOutputBannerLabel;
  }
  [[nodiscard]] QPushButton* openTimepointHitHistoryButton() const {
    ensureUiBuilt();
    return m_openTimepointHitHistoryBtn;
  }
  /// @}
  [[nodiscard]] QPushButton* resetTimingStatsButton() const {
    ensureUiBuilt();
    return m_resetTimingStatsBtn;
  }
  [[nodiscard]] QComboBox* caliperPresetCombo() const { ensureUiBuilt(); return m_caliperPresetCombo; }
  [[nodiscard]] QLineEdit* caliperCustomEdit() const { ensureUiBuilt(); return m_caliperCustomEdit; }
  [[nodiscard]] QLineEdit* caliperOutputEdit() const { ensureUiBuilt(); return m_caliperOutputEdit; }
  [[nodiscard]] QLineEdit* caliperPreloadEdit() const { ensureUiBuilt(); return m_caliperPreloadEdit; }
  [[nodiscard]] QLabel* caliperWarningBadge() const { ensureUiBuilt(); return m_caliperWarningLabel; }
  [[nodiscard]] QPushButton* caliperOpenReportButton() const { ensureUiBuilt(); return m_caliperOpenReportBtn; }
  [[nodiscard]] QLabel* caliperEnvSummaryLabel() const { ensureUiBuilt(); return m_caliperEnvSummaryLabel; }
  [[nodiscard]] QPushButton* caliperFooterBadge() const { ensureUiBuilt(); return m_caliperFooterBadge; }
  [[nodiscard]] QString checkpointSafetyBadgeText() const;
  [[nodiscard]] QString checkpointScopeTitleText() const;
  [[nodiscard]] QString activePageHeading() const;
  [[nodiscard]] QString detailTargetText() const;
  [[nodiscard]] QString detailDisplayCode() const;
  [[nodiscard]] QString detailConditionText() const;
  [[nodiscard]] QStringList configuredActionLabels() const;
  [[nodiscard]] QString footerBackendText() const;
  [[nodiscard]] QString footerSummaryText() const;

 public slots:
  void reloadStyle();

 protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 signals:
  void newEventPointRequested(gridlock::core::execution::EventPointType preferredType);
  void navigateToSourceRequested(const QString& filePath, int lineOneBased);
  void openSignalsDialogRequested();
  void openCheckpointsDialogRequested();
  void executionScopePolicyChanged(bool allRanks);
  void schedulerLockingModeChanged(const QString& mode);
  void openCaliperReportRequested(const QString& filePath);

 private:
  struct NavRowWidgets {
    QPushButton* button = nullptr;
    QLabel* badge = nullptr;
  };

  void ensureUiBuilt() const;
  void buildUi();
  QWidget* buildSidebar(QWidget* parent);
  QWidget* buildEventPointsPage(QWidget* parent);
  void buildDetailCard(QVBoxLayout* parentLayout);
  void buildTimingMetricsTab();
  void buildSecondaryPages();
  void buildGroupsAndPresetsPage(QVBoxLayout* v);
  void buildCaliperProfilerPage();
  void loadCaliperControlsFromConfig();
  void syncAndPersistCaliperControls(bool persist);
  void openTimepointsPlotter();
  void openCaliperFilePlotter();

  void updateBadgeCounts();
  void rebuildEventPointsTable();
  void showEventPointsTableContextMenu(const QPoint& pos);
  void populateDetailCard(const core::execution::EventPointSpec* spec);
  void refreshTimingMetricsTab(uint64_t eventPointId);
  void refreshHitHistoryTable();
  void rebuildActionPills(const QVector<core::execution::EventAction>& actions);
  void commitDetailEditsToRegistry();
  void applySignalDispositions(const QVector<SignalDisposition>& dispositions);
  void flushFloatingSizePersistence();
  void refreshSecondaryPages();
  void refreshGroupsAndPresetsPage();
  [[nodiscard]] QString resolvePresetsDirectory() const;
  void loadPresetsFromDisk();
  void syncActionCapabilities();
  void updateFooterLabels();

  [[nodiscard]] bool matchesActiveCategory(const core::execution::EventPointSpec& spec) const;
  [[nodiscard]] bool matchesSearchQuery(const core::execution::EventPointSpec& spec,
                                        const QString& query) const;
  [[nodiscard]] static bool isEventPointsCategory(SidebarCategory category) noexcept;

  core::execution::EventPointRegistry* m_registry = nullptr;
  core::execution::HitHistoryStore* m_historyStore = nullptr;
  core::execution::CheckpointManager* m_checkpointManager = nullptr;
  core::execution::TimepointTracker* m_timepointTracker = nullptr;
  QMetaObject::Connection m_timepointConn;
  QMetaObject::Connection m_timepointIntervalConn;
  QMetaObject::Connection m_timepointLogConn;
  QSize m_lastFloatingSize;
  QTimer* m_resizePersistTimer = nullptr;
  bool m_resizePersistDirty = false;
  QPointer<IBackendCoordinator> m_coordinator;
  SidebarCategory m_activeCategory = SidebarCategory::Breakpoints;
  uint64_t m_selectedEventPointId = 0;
  core::execution::DebuggerBackendKind m_backendKind = core::execution::DebuggerBackendKind::GdbMi3;
  int m_activeRankCount = 0;
  bool m_uiBuilt = false;
  bool m_updatingTable = false;
  bool m_updatingDetailUi = false;

  QHash<int, NavRowWidgets> m_navRows;
  QHash<int, int> m_badgeCounts;
  QStackedWidget* m_contentStack = nullptr;
  QHash<int, QWidget*> m_secondaryPages;

  /// @name Event Points main page widgets
  /// @{
  QWidget* m_eventPointsPage = nullptr;
  QLabel* m_pageTitleLabel = nullptr;
  QPushButton* m_plotTimepointsBtn = nullptr;
  QPushButton* m_newEventPointBtn = nullptr;
  QLineEdit* m_filterEdit = nullptr;
  QSplitter* m_eventPointsSplitter = nullptr;
  QTableWidget* m_table = nullptr;
  /// @}

  /// @name Bottom context-sensitive properties card
  /// @{
  QFrame* m_detailCard = nullptr;
  QLabel* m_detailTypeGlyph = nullptr;
  QLabel* m_detailTargetLabel = nullptr;
  QCheckBox* m_detailEnabledCheck = nullptr;
  QLabel* m_detailCodeLabel = nullptr;
  QTabWidget* m_detailTabs = nullptr;
  /// @}

  /// @name Tab 0: General
  /// @{
  QWidget* m_timepointIntervalRow = nullptr;
  QLineEdit* m_timepointStartScopeEdit = nullptr;
  QLineEdit* m_timepointStartFileEdit = nullptr;
  QSpinBox* m_timepointStartLineSpin = nullptr;
  QLineEdit* m_timepointEndScopeEdit = nullptr;
  QLineEdit* m_timepointEndFileEdit = nullptr;
  QSpinBox* m_timepointEndLineSpin = nullptr;
  QLineEdit* m_generalConditionEdit = nullptr;
  QComboBox* m_hitPolicyCombo = nullptr;
  QComboBox* m_suspendScopeCombo = nullptr;
  QWidget* m_actionPillsHost = nullptr;
  QHBoxLayout* m_actionPillsLayout = nullptr;
  QStringList m_currentActionPills;
  QStringList m_cachedFrameVariables;
  /// @}

  /// @name Tab 1: Conditions
  /// @{
  QLineEdit* m_conditionsTabEdit = nullptr;
  QSpinBox* m_hitThresholdSpin = nullptr;
  QLineEdit* m_groupNameEdit = nullptr;
  /// @}

  /// @name Tab 2: Scope
  /// @{
  QComboBox* m_scopeKindCombo = nullptr;
  QLineEdit* m_scopeSpecEdit = nullptr;
  /// @}

  /// @name Tab 3: Actions (shared ActionPipelineEditorWidget)
  /// @{
  ActionPipelineEditorWidget* m_actionPipelineEditor = nullptr;
  /// @}

  /// @name Tab 4: Dependencies
  /// @{
  QComboBox* m_dependsOnCombo = nullptr;
  QLabel* m_dependentsSummaryLabel = nullptr;
  /// @}

  /// @name Tab 5: Timing Metrics (for EventPointType::Timepoint)
  /// @{
  QWidget* m_timingMetricsTab = nullptr;
  QLabel* m_timingOutputBannerLabel = nullptr;
  QLabel* m_timingSummaryLabel = nullptr;
  QPushButton* m_openTimepointHitHistoryBtn = nullptr;
  QTableWidget* m_timingMetricsTable = nullptr;
  QTableWidget* m_timingHitLogTable = nullptr;
  QPushButton* m_resetTimingStatsBtn = nullptr;
  /// @}

  /// @name Secondary page dynamic tables and labels
  /// @{
  QTableWidget* m_signalTable = nullptr;
  QComboBox* m_schedulerLockCombo = nullptr;
  QLabel* m_schedulerLockStatusLabel = nullptr;
  QLabel* m_checkpointScopeLabel = nullptr;
  QLabel* m_checkpointSafetyBadge = nullptr;
  QLabel* m_checkpointSafetySummary = nullptr;
  QSpinBox* m_checkpointRetentionSpin = nullptr;
  QTableWidget* m_checkpointsTable = nullptr;
  QLineEdit* m_hitHistoryFilterEdit = nullptr;
  QTableWidget* m_hitHistoryTable = nullptr;
  QTableWidget* m_snapshotsTable = nullptr;
  QLabel* m_groupsSummaryLabel = nullptr;
  QTableWidget* m_groupsTable = nullptr;
  QPushButton* m_toggleGroupBtn = nullptr;
  QPushButton* m_removeGroupBtn = nullptr;
  QTableWidget* m_presetsTable = nullptr;
  QLineEdit* m_presetNameEdit = nullptr;
  QPushButton* m_savePresetBtn = nullptr;
  QPushButton* m_applyPresetBtn = nullptr;
  QPushButton* m_removePresetBtn = nullptr;
  QString m_customPresetDir;
  QHash<QString, QString> m_presetsToml;
  /// @}

  /// @name Caliper Profiler Page & Footer
  /// @{
  QComboBox* m_caliperPresetCombo = nullptr;
  QLineEdit* m_caliperCustomEdit = nullptr;
  QLineEdit* m_caliperConfigPreviewEdit = nullptr;
  QLineEdit* m_caliperOutputEdit = nullptr;
  QPushButton* m_caliperDefaultOutBtn = nullptr;
  QPushButton* m_caliperBrowseBtn = nullptr;
  QPushButton* m_caliperOpenReportBtn = nullptr;
  QPushButton* m_caliperPlotReportBtn = nullptr;
  QWidget* m_caliperPreloadRow = nullptr;
  QLineEdit* m_caliperPreloadEdit = nullptr;
  QPushButton* m_caliperPreloadBrowseBtn = nullptr;
  QLabel* m_caliperWarningLabel = nullptr;
  QLabel* m_caliperEnvSummaryLabel = nullptr;
  QFrame* m_footerFrame = nullptr;
  QLabel* m_backendLabel = nullptr;
  QPushButton* m_caliperFooterBadge = nullptr;
  QLabel* m_summaryStatsLabel = nullptr;
  QSizeGrip* m_sizeGrip = nullptr;
  uint64_t m_caliperPlotGeneration = 0;
  std::shared_ptr<core::process::ProcessHandle> m_caliperPlotHandle;
  /// @}
};

}  // namespace gridlock::ui
