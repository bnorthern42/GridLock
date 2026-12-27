#pragma once

/**
 * @file RunConfigParallelSections.hpp
 * @brief Contextual MPI, OpenMP, Pthreads, and live Command & Runtime Env Preview panels
 *        embedded inside `LaunchConfigDialog`.
 */

#include "../../../core/managers/LaunchConfigManager.hpp"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace gridlock::ui {

/**
 * @class RunConfigParallelSections
 * @brief Renders contextual collapsible parallel runtime panels (`MPI`, `OpenMP`, `Pthreads`)
 *        plus a live Command & Runtime Env Preview and Hybrid oversubscription hint.
 */
class RunConfigParallelSections : public QWidget {
  Q_OBJECT

 public:
  explicit RunConfigParallelSections(QWidget* parent = nullptr);
  ~RunConfigParallelSections() override = default;

  /// @brief Populates all parallel runtime controls from @p cfg and shows only matching sections.
  void loadFromConfig(const core::LaunchConfiguration& cfg);

  /// @brief Writes current parallel runtime control values back into @p cfg.
  void applyToConfig(core::LaunchConfiguration& cfg) const;

  /// @brief Shows/hides MPI, OpenMP, Pthreads, and preview groups based on @p mode.
  void setMode(core::ParallelRuntimeMode mode);

  /// @brief Synchronizes rank count from the sibling HPC section spinbox without re-emitting.
  void setRanksMirrored(int ranks);

  /// @brief Synchronizes extra MPI flags from the sibling HPC section line edit without re-emitting.
  void setMpiArgsMirrored(const QString& args);

  /// @brief Refreshes the read-only live Command & Runtime Env Preview and oversubscription hint.
  void updatePreview(const core::LaunchConfiguration& snapshot);

  /// @brief Updates theme-aware styling for section toggles, preview box, and warning hints.
  void applyThemeStyle();

  /// @brief Restores only the parallel runtime controls to template defaults for the active mode.
  void resetToTemplateDefaults();

 signals:
  /// @brief Emitted whenever any parallel runtime field changes.
  void settingsChanged();
  /// @brief Emitted when the MPI rank count changes inside this panel.
  void ranksChanged(int ranks);
  /// @brief Emitted when extra MPI flags change inside this panel.
  void mpiArgsChanged(const QString& args);

 private:
  void buildMpiSection(QWidget* parent);
  void buildOpenMpSection(QWidget* parent);
  void buildPthreadsSection(QWidget* parent);
  void buildPreviewSection(QWidget* parent);
  void refreshSchedulerLockingAvailability();

  core::ParallelRuntimeMode m_mode = core::ParallelRuntimeMode::None;
  bool m_loading = false;

  // MPI Execution Settings
  QFrame* m_mpiGroup = nullptr;
  QToolButton* m_mpiToggle = nullptr;
  QWidget* m_mpiBody = nullptr;
  QComboBox* m_mpiLauncherCombo = nullptr;
  QComboBox* m_mpiFamilyCombo = nullptr;
  QSpinBox* m_mpiRanksSpin = nullptr;
  QLineEdit* m_mpiHostfileEdit = nullptr;
  QLineEdit* m_mpiRankfileEdit = nullptr;
  QCheckBox* m_mpiBindCoreCheck = nullptr;
  QCheckBox* m_mpiMapNodeCheck = nullptr;
  QCheckBox* m_mpiOversubscribeCheck = nullptr;
  QCheckBox* m_mpiReportBindingsCheck = nullptr;
  QCheckBox* m_mpiTagOutputCheck = nullptr;
  QLineEdit* m_mpiExtraArgsEdit = nullptr;

  // OpenMP Runtime Settings
  QFrame* m_openMpGroup = nullptr;
  QToolButton* m_openMpToggle = nullptr;
  QWidget* m_openMpBody = nullptr;
  QSpinBox* m_ompThreadsSpin = nullptr;
  QComboBox* m_ompProcBindCombo = nullptr;
  QComboBox* m_ompPlacesCombo = nullptr;
  QLineEdit* m_ompScheduleEdit = nullptr;
  QComboBox* m_ompWaitPolicyCombo = nullptr;
  QLineEdit* m_ompStackSizeEdit = nullptr;
  QComboBox* m_ompDynamicCombo = nullptr;
  QComboBox* m_ompDisplayEnvCombo = nullptr;
  QCheckBox* m_ompDisplayAffinityCheck = nullptr;
  QLineEdit* m_gompAffinityEdit = nullptr;
  QLineEdit* m_kmpAffinityEdit = nullptr;

  // Threading / Pthreads Settings
  QFrame* m_pthreadsGroup = nullptr;
  QToolButton* m_pthreadsToggle = nullptr;
  QWidget* m_pthreadsBody = nullptr;
  QLabel* m_pthreadsNoteLabel = nullptr;
  QComboBox* m_pthreadsSchedLockCombo = nullptr;
  QLabel* m_pthreadsSchedLockHint = nullptr;
  QLineEdit* m_pthreadsTsanEdit = nullptr;
  QLineEdit* m_pthreadsAsanEdit = nullptr;
  QLineEdit* m_pthreadsMallocArenaEdit = nullptr;

  // Live Command & Runtime Env Preview
  QFrame* m_previewGroup = nullptr;
  QPushButton* m_resetDefaultsBtn = nullptr;
  QPlainTextEdit* m_previewEdit = nullptr;
  QLabel* m_oversubHintLabel = nullptr;
};

}  // namespace gridlock::ui
