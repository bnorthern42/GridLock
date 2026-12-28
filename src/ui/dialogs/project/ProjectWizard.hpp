/**
 * @file ProjectWizard.hpp
 * @brief Guided 3-step New Project wizard dialog with unified HPC/Parallel flow,
 *        language/standard/parallel-model selection, and progressive disclosure.
 *
 * Step 1: Project Type (searchable categorized list + overview card).
 * Step 2: Language, Standard, Parallel Model & Build System.
 * Step 3: Location, Runtime & Summary (core fields + collapsed-by-default Advanced Options).
 */

#pragma once

#include "../../../core/project/CustomProjectTemplateLoader.hpp"
#include "../../../core/project/ProjectScaffolder.hpp"

#include <array>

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
#include <QStackedWidget>
#include <QString>
#include <QToolButton>

class QEvent;
class QFormLayout;
class QGroupBox;
class QShowEvent;
class QVBoxLayout;
class QWidget;

namespace gridlock::ui::dialogs {

class ProjectWizardRunEnvWidget;

/**
 * @class ProjectWizard
 * @brief 3-step modal wizard configuring HPC/parallel and multi-language project creation and imports.
 */
class ProjectWizard : public QDialog {
  Q_OBJECT

 public:
  explicit ProjectWizard(QWidget *parent = nullptr);
  ~ProjectWizard() override = default;

  /** @brief Re-evaluates inline validation rules, updates the banner, and returns true if valid. */
  bool validateCurrentPage();

  /** @brief Returns the active step index (0 = Project Type, 1 = Language & Runtime, 2 = Location & Create). */
  [[nodiscard]] int currentStepIndex() const;

  /** @brief Navigates to step @p index (0..2), skipping Step 2 when not applicable to the chosen type. */
  void setCurrentStepIndex(int index);

  /** @brief Advances to the next applicable wizard step. */
  void goToNextStep();

  /** @brief Returns to the previous applicable wizard step. */
  void goToPreviousStep();

  /** @brief Assembles a complete `ProjectScaffoldSpec` from the current dialog controls. */
  [[nodiscard]] core::ProjectScaffoldSpec scaffoldSpec() const;

  /** @brief Returns the resolved `ProjectTemplateId` for the current (Project Type, Language, Parallel Model). */
  [[nodiscard]] core::ProjectTemplateId selectedTemplate() const;

  /** @brief Programmatically selects Project Type, Language, and Parallel Model matching @p id. */
  void setSelectedTemplate(core::ProjectTemplateId id);

  /** @brief Returns the selected custom template ID when `selectedTemplate() == Custom`. */
  [[nodiscard]] QString selectedCustomTemplateId() const;

  /** @brief Programmatically selects the custom template matching @p customId. */
  void setSelectedCustomTemplate(const QString &customId);

  /** @brief Reloads global TOML/Lua templates from `<ConfigManager::configDirectory()>/templates/`. */
  void reloadCustomTemplates();

  /** @brief Returns the selected Step 2 language key (e.g. `cpp`, `c`, `fortran`, `x86_64`, `rust`). */
  [[nodiscard]] QString selectedLanguage() const;

  /** @brief Programmatically selects @p langKey in Step 2's Language combo box. */
  void setSelectedLanguage(const QString &langKey);

  /** @brief Returns the selected Step 2 parallel model key (`mpi`, `openmp`, `pthreads`, `hybrid_mpi_openmp`, `serial`). */
  [[nodiscard]] QString selectedParallelModel() const;

  /** @brief Programmatically selects @p modelKey in Step 2's Parallel Model combo box. */
  void setSelectedParallelModel(const QString &modelKey);

  /** @brief Returns the selected `BuildSystemKind`. */
  [[nodiscard]] core::BuildSystemKind selectedBuildSystem() const;

  /** @brief Programmatically selects @p kind in the build system combo box. */
  void setSelectedBuildSystem(core::BuildSystemKind kind);

  /** @brief Returns the selected language standard key (e.g. `c++23`, `c17`, `f2008`) or empty if N/A. */
  [[nodiscard]] QString selectedLanguageStandard() const;

  /** @brief Programmatically selects @p stdKey in the language standard combo box. */
  void setSelectedLanguageStandard(const QString &stdKey);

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

  /** @brief Returns the selected `ProjectRunEnvironment` (LocalHost, Docker, Podman, LxdLxc, QemuVm). */
  [[nodiscard]] core::ProjectRunEnvironment selectedRunEnvironment() const;

  /** @brief Programmatically selects @p env in the Step 3 Run Environment selector. */
  void setSelectedRunEnvironment(core::ProjectRunEnvironment env);

  /** @brief Returns the embedded Step 3 Run Environment sub-widget. */
  [[nodiscard]] ProjectWizardRunEnvWidget *runEnvironmentWidget() const noexcept { return m_runEnvWidget; }

  /** @brief Reapplies theme-aware QSS tokens, template icons, and font-metric minimum control dimensions. */
  Q_INVOKABLE void reloadStyle();

  /**
   * @brief Captures HiDPI framed documentation screenshots of all 3 wizard steps (plus expanded Advanced Options)
   *        into @p outputDir using the active ThemeManager palette (`new_project_dialog<suffix>.png`,
   *        `new_project_wizard_step2<suffix>.png`, `new_project_wizard_step3<suffix>.png`,
   *        `new_project_wizard_step3_advanced<suffix>.png`).
   */
  static bool captureDocumentationPreviews(const QString &outputDir,
                                           const QString &fileSuffix = QString());

 protected:
  void showEvent(QShowEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

 private:
  enum class WizardProjectType {
    HpcParallel,
    CppOrC,
    Fortran,
    Assembly,
    Rust,
    Odin,
    Zig,
    ImportExisting,
    ExistingBinarySlurm,
    Custom,
  };

  QWidget *createStepHeaderBar(QWidget *parent);
  QWidget *createProjectTypePage(QWidget *parent);
  QWidget *createLanguageRuntimePage(QWidget *parent);
  QWidget *createLocationCreatePage(QWidget *parent);
  QWidget *createTemplateRail(QWidget *parent);
  QWidget *createCoreFormSection(QWidget *parent);
  QWidget *createAdvancedOptionsSection(QWidget *parent);
  QWidget *createMpiSection(QWidget *parent);
  QWidget *createPreviewSection(QWidget *parent);

  [[nodiscard]] WizardProjectType selectedProjectType() const;
  [[nodiscard]] bool hasLanguageRuntimeStep() const;
  void populateTemplateList();
  void filterTemplateList(const QString &query);
  void refreshTemplateIcons();
  void populateLanguageOptionsForType(WizardProjectType type);
  void populateParallelModelOptionsForType(WizardProjectType type, const QString &langKey);
  void populateBuildSystemOptions(core::ProjectTemplateId tmpl);
  void populateLanguageStandardOptions(core::ProjectTemplateId tmpl);
  void onProjectTypeSelectionChanged();
  void onLanguageOrParallelChanged();
  void syncResolvedTemplateUi();
  void updateStepChrome();
  void syncSynthesizedWorkspacePath();
  void updateResolvedPathLabel();
  void updateToolchainPrereqPill();
  void updateAdvancedSummaryLabel();
  void updateGeneratedFilesPreview();
  void updateMpiPreviewAndLabels();
  void syncRankPresetButtons();
  void updateControlMetrics();
  static bool isCategoryHeaderItem(const QListWidgetItem *item) noexcept;

  core::HostToolchainInfo m_hostToolchain;
  QList<core::CustomProjectTemplate> m_customTemplates;
  QStringList m_customTemplateWarnings;
  bool m_manualWorkspaceOverride = false;
  bool m_updatingWorkspacePath = false;
  bool m_initialShowDone = false;

  /// @name Step Bar & Stacked Pages
  /// @{
  QWidget *m_stepBar{nullptr};
  std::array<QPushButton *, 3> m_stepButtons{nullptr, nullptr, nullptr};
  QStackedWidget *m_stepStack{nullptr};
  QWidget *m_pageProjectType{nullptr};
  QWidget *m_pageLanguageRuntime{nullptr};
  QWidget *m_pageLocationCreate{nullptr};
  /// @}

  /// @name Step 1: Searchable Categorized Project Type Rail & Overview Card
  /// @{
  QWidget *m_templateRail{nullptr};
  QLineEdit *m_templateSearchEdit{nullptr};
  QListWidget *m_templateList{nullptr};
  QLabel *m_toolchainSummaryLabel{nullptr};
  QLabel *m_templateTitleLabel{nullptr};
  QLabel *m_templateDescLabel{nullptr};
  QLabel *m_toolchainPrereqPill{nullptr};
  QLabel *m_overviewHighlightsLabel{nullptr};
  /// @}

  /// @name Step 2: Language, Standard, Parallel Model & Build System
  /// @{
  QLabel *m_page2TitleLabel{nullptr};
  QLabel *m_page2SubtitleLabel{nullptr};
  QLabel *m_page2PrereqPill{nullptr};
  QFormLayout *m_langRuntimeForm{nullptr};
  QLabel *m_languageRowLabel{nullptr};
  QComboBox *m_languageCombo{nullptr};
  QComboBox *m_languageStandardCombo{nullptr};
  QComboBox *m_parallelModelCombo{nullptr};
  QComboBox *m_buildSystemCombo{nullptr};
  QLabel *m_page2SummaryLabel{nullptr};
  /// @}

  /// @name Step 3: Location, Runtime & Progressive Disclosure Drawer
  /// @{
  QScrollArea *m_rightScrollArea{nullptr};
  QLabel *m_page3TitleLabel{nullptr};
  QLabel *m_page3ConfigSummaryLabel{nullptr};
  QFormLayout *m_coreForm{nullptr};
  QLineEdit *m_projectNameEdit{nullptr};
  QWidget *m_baseLocationField{nullptr};
  QLineEdit *m_baseLocationEdit{nullptr};
  QPushButton *m_baseBrowseBtn{nullptr};
  QLabel *m_resolvedPathLabel{nullptr};
  QWidget *m_importLocationField{nullptr};
  QWidget *m_coreImportLocationSlot{nullptr};
  QLineEdit *m_workspaceDirEdit{nullptr};
  QPushButton *m_workspaceBrowseBtn{nullptr};
  QWidget *m_coreRanksField{nullptr};
  QWidget *m_coreTargetExecField{nullptr};
  QWidget *m_coreTargetExecSlot{nullptr};
  QLineEdit *m_targetExecEdit{nullptr};
  QPushButton *m_targetBrowseBtn{nullptr};
  ProjectWizardRunEnvWidget *m_runEnvWidget{nullptr};

  QCheckBox *m_allowNonEmptyCheck{nullptr};
  QLabel *m_workspaceValidationLabel{nullptr};

  QPushButton *m_advancedOptionsToggleBtn{nullptr};
  QWidget *m_advancedOptionsDrawer{nullptr};
  QFormLayout *m_advWorkspaceForm{nullptr};
  QWidget *m_advWorkspaceDirSlot{nullptr};
  QWidget *m_advTargetExecSlot{nullptr};
  QCheckBox *m_gitIgnoreCheck{nullptr};
  QCheckBox *m_spackEnvCheck{nullptr};
  QCheckBox *m_slurmScriptCheck{nullptr};
  QLineEdit *m_execArgsEdit{nullptr};
  /// @}

  /// @name Step 3: Execution / MPI & Collapsible Topology Drawer
  /// @{
  QGroupBox *m_executionGroup{nullptr};
  QFormLayout *m_execForm{nullptr};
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

  /// @name Step 3: Live Generated Files Preview & Sticky Footer
  /// @{
  QPlainTextEdit *m_filesPreviewEdit{nullptr};
  QLabel *m_trustHintLabel{nullptr};
  QPushButton *m_backBtn{nullptr};
  QPushButton *m_nextBtn{nullptr};
  QDialogButtonBox *m_footerButtons{nullptr};
  QPushButton *m_createBtn{nullptr};
  /// @}
};

}  // namespace gridlock::ui::dialogs
