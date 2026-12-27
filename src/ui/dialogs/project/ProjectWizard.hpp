/**
 * @file ProjectWizard.hpp
 * @brief Single-screen split-pane modal dialog for creating and importing HPC/MPI projects.
 *
 * Combines a left-hand project template rail (backed by `ProjectScaffolder` and
 * `detectHostToolchain()`) with a right-hand scrollable configuration pane, live
 * target-path synthesis, collapsible MPI topology drawer, generated-files preview,
 * and real-time inline validation.
 */

#pragma once

#include "../../../core/project/CustomProjectTemplateLoader.hpp"
#include "../../../core/project/ProjectScaffolder.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QString>
#include <QToolButton>

class QGroupBox;
class QShowEvent;
class QWidget;

namespace gridlock::ui::dialogs {

/**
 * @class ProjectWizard
 * @brief Split-pane modal dialog configuring HPC/MPI project creation and imports.
 */
class ProjectWizard : public QDialog {
  Q_OBJECT

 public:
  explicit ProjectWizard(QWidget *parent = nullptr);
  ~ProjectWizard() override = default;

  /** @brief Re-evaluates inline validation rules, updates the banner, and returns true if valid. */
  bool validateCurrentPage();

  /** @brief Assembles a complete `ProjectScaffoldSpec` from the current dialog controls. */
  [[nodiscard]] core::ProjectScaffoldSpec scaffoldSpec() const;

  /** @brief Returns the currently selected `ProjectTemplateId` in the left rail. */
  [[nodiscard]] core::ProjectTemplateId selectedTemplate() const;

  /** @brief Programmatically selects @p id in the left template rail. */
  void setSelectedTemplate(core::ProjectTemplateId id);

  /** @brief Returns the selected custom template ID when `selectedTemplate() == Custom`. */
  [[nodiscard]] QString selectedCustomTemplateId() const;

  /** @brief Programmatically selects the custom template matching @p customId. */
  void setSelectedCustomTemplate(const QString &customId);

  /** @brief Reloads global TOML/Lua templates from `<ConfigManager::configDirectory()>/templates/`. */
  void reloadCustomTemplates();

  /** @brief Returns the selected `BuildSystemKind` (`CMake`, `Meson`, `Make`, `SingleFile`). */
  [[nodiscard]] core::BuildSystemKind selectedBuildSystem() const;

  /** @brief Programmatically selects @p kind in the build system combo box. */
  void setSelectedBuildSystem(core::BuildSystemKind kind);

  /** @brief Returns the configured Project Name label (trimmed). */
  [[nodiscard]] QString projectName() const;

  /** @brief Returns the configured parent Base Location directory (trimmed). */
  [[nodiscard]] QString baseLocation() const;

  /** @brief Returns the chosen project root workspace directory. */
  [[nodiscard]] QString projectRoot() const;

  /** @brief Returns the explicit target executable binary path (if set). */
  [[nodiscard]] QString targetBinary() const;

  /** @brief Returns user-specified target command-line arguments. */
  [[nodiscard]] QString executableArguments() const;

  /** @brief Returns the selected MPI launcher executable (`mpirun`, `mpiexec`, `srun`, or custom path). */
  [[nodiscard]] QString mpiExecutable() const;

  /** @brief Returns the selected MPI launcher family key (`auto`, `openmpi`, `mpich`, `custom`). */
  [[nodiscard]] QString mpiLauncherFamily() const;

  /** @brief Returns translated extra MPI launcher flags (excluding executable, rank count, and binary). */
  [[nodiscard]] QString mpiExtraFlags() const;

  /** @brief Returns the live synthesized MPI launcher command string. */
  [[nodiscard]] QString mpiLaunchCommand() const;

  /** @brief Returns the number of MPI ranks configured in the dialog. */
  [[nodiscard]] int ranks() const;

  /** @brief Reapplies theme-aware QSS tokens and font-metric minimum control dimensions. */
  Q_INVOKABLE void reloadStyle();

 protected:
  void showEvent(QShowEvent *event) override;

 private:
  QWidget *createTemplateRail(QWidget *parent);
  QWidget *createWorkspaceSection(QWidget *parent);
  QWidget *createMpiSection(QWidget *parent);
  QWidget *createPreviewSection(QWidget *parent);

  void populateTemplateList();
  void populateBuildSystemOptions(core::ProjectTemplateId tmpl);
  void onTemplateSelectionChanged();
  void syncSynthesizedWorkspacePath();
  void updateGeneratedFilesPreview();
  void updateMpiPreviewAndLabels();
  void syncRankPresetButtons();
  void updateControlMetrics();

  core::HostToolchainInfo m_hostToolchain;
  QList<core::CustomProjectTemplate> m_customTemplates;
  QStringList m_customTemplateWarnings;
  bool m_manualWorkspaceOverride = false;
  bool m_updatingWorkspacePath = false;
  bool m_initialShowDone = false;

  /// @name Left Rail: Template Catalog & Toolchain Summary
  /// @{
  QWidget *m_templateRail{nullptr};
  QListWidget *m_templateList{nullptr};
  QLabel *m_toolchainSummaryLabel{nullptr};
  /// @}

  /// @name Right Pane: Project & Location Controls
  /// @{
  QScrollArea *m_rightScrollArea{nullptr};
  QLabel *m_templateTitleLabel{nullptr};
  QLabel *m_templateDescLabel{nullptr};
  QLineEdit *m_projectNameEdit{nullptr};
  QLineEdit *m_baseLocationEdit{nullptr};
  QPushButton *m_baseBrowseBtn{nullptr};
  QLineEdit *m_workspaceDirEdit{nullptr};
  QPushButton *m_workspaceBrowseBtn{nullptr};
  QComboBox *m_buildSystemCombo{nullptr};
  QCheckBox *m_gitIgnoreCheck{nullptr};
  QCheckBox *m_spackEnvCheck{nullptr};
  QCheckBox *m_slurmScriptCheck{nullptr};
  QCheckBox *m_allowNonEmptyCheck{nullptr};
  QLineEdit *m_targetExecEdit{nullptr};
  QPushButton *m_targetBrowseBtn{nullptr};
  QLineEdit *m_execArgsEdit{nullptr};
  QLabel *m_workspaceValidationLabel{nullptr};
  /// @}

  /// @name Right Pane: Execution / MPI & Collapsible Topology Drawer
  /// @{
  QGroupBox *m_executionGroup{nullptr};
  QWidget *m_mpiControlsContainer{nullptr};
  QComboBox *m_launcherExecCombo{nullptr};
  QComboBox *m_launcherFamilyCombo{nullptr};
  QSpinBox *m_ranksBox{nullptr};
  QList<QPushButton *> m_rankPresetBtns;
  QToolButton *m_advancedMpiToggleBtn{nullptr};
  QWidget *m_advancedMpiDrawer{nullptr};
  QLineEdit *m_hostfileEdit{nullptr};
  QCheckBox *m_bindToCoreCheck{nullptr};
  QCheckBox *m_mapByNodeCheck{nullptr};
  QCheckBox *m_useHwThreadsCheck{nullptr};
  QCheckBox *m_oversubscribeCheck{nullptr};
  QCheckBox *m_reportBindingsCheck{nullptr};
  QCheckBox *m_displayMapCheck{nullptr};
  QCheckBox *m_tagOutputCheck{nullptr};
  QCheckBox *m_timestampOutputCheck{nullptr};
  QLineEdit *m_customMpiArgsEdit{nullptr};
  QLineEdit *m_commandPreviewEdit{nullptr};
  /// @}

  /// @name Right Pane: Live Generated Files Preview & Footer
  /// @{
  QPlainTextEdit *m_filesPreviewEdit{nullptr};
  QDialogButtonBox *m_footerButtons{nullptr};
  QPushButton *m_createBtn{nullptr};
  /// @}
};

}  // namespace gridlock::ui::dialogs
