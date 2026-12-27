#pragma once

/**
 * @file LaunchConfigDialog.hpp
 * @brief Unified Run / Debug Configurations hub consolidating launch profiles,
 *        build-provider settings (CMake/Meson/Ninja/Bazel/FPM/Spack/Generic Script/Plugins,
 *        Cargo/Odin/Zig, GNU Make/Autotools), HPC instrumentation, workspace trust gating,
 *        and Before Launch pipeline steps.
 */

#include "../../../core/managers/LaunchConfigManager.hpp"
#include "../../../core/managers/LaunchConfigTemplates.hpp"
#include "../../../core/project/BuildProfileManager.hpp"

#include <QDialog>
#include <QList>
#include <QString>
#include <QVector>

#include <optional>
#include <utility>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QToolButton;
class QWidget;

namespace gridlock::ui {

class BeforeLaunchStepsWidget;
class EnvVarsEditorWidget;
class ExecutionTargetSettingsWidget;
class MakeAutotoolsProviderSettingsWidget;
class NativeProviderSettingsWidget;
class RunConfigParallelSections;
class ToolchainProviderSettingsWidget;
class WorkspaceTrustBannerWidget;

/// @brief Footer execution action requested when closing `LaunchConfigDialog`.
enum class LaunchDialogAction {
  None,
  Run,
  Debug,
  BuildOnly,
};

/**
 * @class LaunchConfigDialog
 * @brief Unified split-pane Run / Debug Configurations hub persisted via `LaunchConfigManager`.
 */
class LaunchConfigDialog : public QDialog {
  Q_OBJECT

 public:
  /// @brief Constructs the unified Run / Debug Configurations dialog for @p workspacePath.
  /// @param initialProviderId Optional provider ID (e.g. `"odin"`, `"cargo"`, `"zig"`, `"make"`, `"autotools"`)
  ///                          to pre-select or create on open.
  /// @param targetPath Optional active file or subproject directory path for provider detection.
  explicit LaunchConfigDialog(const QString& workspacePath,
                              QWidget* parent = nullptr,
                              const QString& initialProviderId = QString(),
                              const QString& targetPath = QString());

  ~LaunchConfigDialog() override = default;

  /// @brief Persists edited configurations and active provider workspace settings, then accepts.
  void accept() override;

  /// @brief Returns the active launch configuration ID selected on accept/apply.
  [[nodiscard]] QString activeConfigId() const;

  /// @brief Returns the footer launch action chosen by the user (`None`, `Run`, `Debug`, `BuildOnly`).
  [[nodiscard]] LaunchDialogAction requestedAction() const noexcept { return m_requestedAction; }

  /// @brief Returns true when the dialog's workspace is trusted for subprocess probes/builds.
  [[nodiscard]] bool isWorkspaceTrusted() const;

  /// @brief Refreshes embedded provider state (e.g. after an in-dialog build finishes).
  void refreshProviderState();

  /// @brief Returns the dynamically populated `+` template picker popup menu.
  [[nodiscard]] QMenu* templatePickerMenu() const noexcept { return m_templateMenu; }

  /// @brief Adds a new configuration initialized from @p templateId and selects it.
  void addConfigurationFromTemplate(const QString& templateId);

  /// @brief Selects an existing configuration matching @p providerId, or creates one from its template.
  void selectOrCreateProviderConfig(const QString& providerId);

  /// @brief Displays a footer status or error message (with non-color `Error:` prefix and repolish).
  void showStatusMessage(const QString& text, bool isError = false);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 signals:
  /// @brief Requests executing @p spec via Build Output (`BuildDiagnosticsDockWidget`).
  /// @param auxiliaryPath Expected output executable path (when `!isCompileDbDir`) or `compile_commands.json` dir.
  void runBuildCommandRequested(const gridlock::core::BuildCommandSpec& spec,
                                const QString& statusLabel,
                                const QString& auxiliaryPath,
                                bool isCompileDbDir);

  /// @brief Requests opening @p filePath at @p line in the editor (e.g. from Make targets table).
  void jumpToFileLineRequested(const QString& filePath, int line);

 private:
  void setupUi(QWidget* parent);
  void setupTemplatePickerMenu();
  void rebuildTemplateMenuActions(const QString& filterText = QString());
  [[nodiscard]] QAction* firstEnabledTemplateAction() const;
  void updateNameValidationHint();
  void populateProviderCombo();
  void populateExecutionTargetCombo();
  void applyDialogStyle();
  void loadCurrentSelectionToForm();
  void commitFormToSelected();
  void persistAllChanges();
  void addNewConfiguration();
  void duplicateSelectedConfiguration();
  void removeSelectedConfiguration();
  void undoRemoveConfiguration();
  void clearPendingUndoDelete();
  void refreshListLabels();
  void applyConfigListFilter();
  void syncActiveProviderPage(const QString& providerId);
  void syncActiveExecutionTargetPage(const QString& targetId);
  void syncHpcMpiRowVisibility(core::ParallelRuntimeMode mode);
  void syncTargetBeforeLaunchSteps();
  void refreshParallelPreview();
  void syncTrustStateAcrossProviders();
  void triggerFooterAction(LaunchDialogAction action);
  [[nodiscard]] QString generateUniqueId(const QString& basePrefix) const;

  QString m_workspacePath;
  QString m_targetPath;
  QList<gridlock::core::LaunchConfiguration> m_configs;
  QVector<gridlock::core::LaunchConfigTemplate> m_templates;
  int m_selectedIndex = -1;
  bool m_loadingForm = false;
  LaunchDialogAction m_requestedAction = LaunchDialogAction::None;
  std::optional<std::pair<int, gridlock::core::LaunchConfiguration>> m_lastDeletedConfig;

  // Left sidebar
  QPushButton* m_addBtn = nullptr;
  QToolButton* m_templateMenuBtn = nullptr;
  QMenu* m_templateMenu = nullptr;
  QLineEdit* m_templateSearchEdit = nullptr;
  QPushButton* m_dupBtn = nullptr;
  QPushButton* m_removeBtn = nullptr;
  QLineEdit* m_configFilterEdit = nullptr;
  QListWidget* m_configList = nullptr;

  // Right pane: trust banner + common header
  WorkspaceTrustBannerWidget* m_trustBanner = nullptr;
  QLineEdit* m_nameEdit = nullptr;
  QLabel* m_nameHintLabel = nullptr;
  QComboBox* m_providerCombo = nullptr;
  QComboBox* m_execTargetCombo = nullptr;
  QComboBox* m_targetCombo = nullptr;
  QPushButton* m_targetBrowseBtn = nullptr;
  QLineEdit* m_argsEdit = nullptr;
  QLineEdit* m_workDirEdit = nullptr;
  QPushButton* m_workDirBrowseBtn = nullptr;
  EnvVarsEditorWidget* m_envEditor = nullptr;

  // Collapsible Execution Target Settings section (hidden for Local Host)
  QWidget* m_execTargetGroup = nullptr;
  QToolButton* m_execTargetToggle = nullptr;
  QStackedWidget* m_execTargetStack = nullptr;
  QHash<QString, ExecutionTargetSettingsWidget*> m_execTargetWidgets;

  // Collapsible Build Settings section
  QToolButton* m_buildSettingsToggle = nullptr;
  QWidget* m_buildSettingsSection = nullptr;
  QStackedWidget* m_providerStack = nullptr;
  NativeProviderSettingsWidget* m_nativeSettings = nullptr;
  ToolchainProviderSettingsWidget* m_toolchainSettings = nullptr;
  MakeAutotoolsProviderSettingsWidget* m_makeAutotoolsSettings = nullptr;

  // Contextual Parallel Runtime sections (MPI / OpenMP / Hybrid / Pthreads + Live Preview)
  RunConfigParallelSections* m_parallelSections = nullptr;

  // Collapsible HPC & Instrumentation section
  QToolButton* m_hpcToggle = nullptr;
  QWidget* m_hpcSection = nullptr;
  QLabel* m_hpcMpiRowLabel = nullptr;
  QWidget* m_hpcMpiRowWidget = nullptr;
  QSpinBox* m_ranksSpin = nullptr;
  QLineEdit* m_mpiArgsEdit = nullptr;
  QCheckBox* m_pmpiSidecarCheck = nullptr;
  QCheckBox* m_pthreadTraceCheck = nullptr;
  QComboBox* m_replayModeCombo = nullptr;

  // Collapsible Before Launch section
  QToolButton* m_beforeLaunchToggle = nullptr;
  BeforeLaunchStepsWidget* m_beforeLaunchWidget = nullptr;

  // Footer
  QLabel* m_statusLabel = nullptr;
  QPushButton* m_undoDeleteBtn = nullptr;
  QPushButton* m_debugBtn = nullptr;
  QToolButton* m_runBtn = nullptr;
  QPushButton* m_okBtn = nullptr;
  QPushButton* m_applyBtn = nullptr;
};

}  // namespace gridlock::ui
