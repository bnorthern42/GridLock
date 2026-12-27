/**
 * @file ProjectWizardMpi.cpp
 * @brief MPI execution controls, collapsible topology drawer, command preview, and theme QSS for ProjectWizard.
 */

#include "ProjectWizard.hpp"

#include "../../../core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileDialogHelper.hpp"

#include <algorithm>

#include <QColor>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace gridlock::ui::dialogs {

namespace {

core::MpiLaunchOptions buildWizardLaunchOptions(
    const QString &launcherExec, const QComboBox *familyCombo, const QSpinBox *ranksBox,
    const QLineEdit *hostfileEdit, const QCheckBox *bindToCore, const QCheckBox *mapByNode,
    const QCheckBox *useHwThreads, const QCheckBox *oversubscribe, const QCheckBox *reportBindings,
    const QCheckBox *displayMap, const QCheckBox *tagOutput, const QCheckBox *timestampOutput,
    const QLineEdit *customArgsEdit, const QLineEdit *targetExecEdit) {
  core::MpiLaunchOptions opts;
  opts.family = core::mpiLauncherFamilyFromKey(
      familyCombo ? familyCombo->currentData().toString() : QStringLiteral("auto"));
  opts.launcherExecutable = launcherExec.trimmed().isEmpty() ? QStringLiteral("mpirun") : launcherExec.trimmed();
  opts.ranks = ranksBox ? ranksBox->value() : 1;
  opts.hostfile = hostfileEdit ? hostfileEdit->text().trimmed() : QString();
  opts.bindToCore = bindToCore && bindToCore->isChecked();
  opts.mapByNode = mapByNode && mapByNode->isChecked();
  opts.useHwThreads = useHwThreads && useHwThreads->isChecked();
  opts.oversubscribe = oversubscribe && oversubscribe->isChecked();
  opts.reportBindings = reportBindings && reportBindings->isChecked();
  opts.displayMap = displayMap && displayMap->isChecked();
  opts.tagOutput = tagOutput && tagOutput->isChecked();
  opts.timestampOutput = timestampOutput && timestampOutput->isChecked();
  opts.rawExtraFlags = customArgsEdit ? customArgsEdit->text().trimmed() : QString();
  opts.targetBinary = targetExecEdit ? targetExecEdit->text().trimmed() : QString();
  return opts;
}

}  // namespace

QWidget *ProjectWizard::createMpiSection(QWidget *parent) {
  auto *group = new QGroupBox(tr("MPI Execution Settings"), parent);
  group->setObjectName(QStringLiteral("wizardExecutionGroup"));
  m_executionGroup = group;
  auto *vbox = new QVBoxLayout(group);
  vbox->setContentsMargins(10, 10, 10, 8);
  vbox->setSpacing(6);

  auto *form = new QFormLayout();
  form->setSpacing(6);

  const auto dbgSettings = core::ConfigManager::instance().debuggerSettings();

  m_targetExecEdit = new QLineEdit(group);
  m_targetExecEdit->setObjectName(QStringLiteral("wizardTargetExecEdit"));
  m_targetBrowseBtn = new QPushButton(tr("Browse..."), group);
  m_targetBrowseBtn->setObjectName(QStringLiteral("wizardTargetBrowseBtn"));
  m_targetBrowseBtn->setProperty("role", QStringLiteral("secondaryBtn"));
  m_targetBrowseBtn->setCursor(Qt::PointingHandCursor);
  connect(m_targetBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString chosen = FileDialogHelper::getOpenFileName(
        this, tr("Select Target Executable"), projectRoot());
    if (!chosen.isEmpty()) m_targetExecEdit->setText(chosen);
  });
  auto *execRow = new QHBoxLayout();
  execRow->setSpacing(6);
  execRow->addWidget(m_targetExecEdit, 1);
  execRow->addWidget(m_targetBrowseBtn);
  form->addRow(tr("Target Executable:"), execRow);

  m_execArgsEdit = new QLineEdit(group);
  m_execArgsEdit->setObjectName(QStringLiteral("wizardExecArgsEdit"));
  m_execArgsEdit->setPlaceholderText(tr("-v --config=file.txt"));
  form->addRow(tr("Executable Arguments:"), m_execArgsEdit);
  vbox->addLayout(form);

  m_mpiControlsContainer = new QWidget(group);
  m_mpiControlsContainer->setObjectName(QStringLiteral("wizardMpiControlsContainer"));
  auto *mpiVbox = new QVBoxLayout(m_mpiControlsContainer);
  mpiVbox->setContentsMargins(0, 0, 0, 0);
  mpiVbox->setSpacing(6);

  auto *mpiForm = new QFormLayout();
  mpiForm->setSpacing(6);

  m_launcherExecCombo = new QComboBox(m_mpiControlsContainer);
  m_launcherExecCombo->setObjectName(QStringLiteral("wizardLauncherExecCombo"));
  m_launcherExecCombo->setEditable(true);
  m_launcherExecCombo->addItems(
      {QStringLiteral("mpirun"), QStringLiteral("mpiexec"), QStringLiteral("srun")});
  const QString seededLauncher = dbgSettings.mpiExecutable.trimmed().isEmpty()
                                     ? m_hostToolchain.preferredMpiLauncher()
                                     : dbgSettings.mpiExecutable.trimmed();
  m_launcherExecCombo->setCurrentText(seededLauncher);
  mpiForm->addRow(tr("MPI Launcher:"), m_launcherExecCombo);

  m_launcherFamilyCombo = new QComboBox(m_mpiControlsContainer);
  m_launcherFamilyCombo->setObjectName(QStringLiteral("wizardLauncherFamilyCombo"));
  m_launcherFamilyCombo->addItem(tr("Auto-detect (mpirun --version)"), QStringLiteral("auto"));
  m_launcherFamilyCombo->addItem(tr("OpenMPI"), QStringLiteral("openmpi"));
  m_launcherFamilyCombo->addItem(tr("MPICH / Hydra"), QStringLiteral("mpich"));
  m_launcherFamilyCombo->addItem(tr("Custom (Raw Flags Only)"), QStringLiteral("custom"));
  const int familyIdx = m_launcherFamilyCombo->findData(dbgSettings.mpiLauncherFamily);
  if (familyIdx >= 0) m_launcherFamilyCombo->setCurrentIndex(familyIdx);
  mpiForm->addRow(tr("Launcher Family:"), m_launcherFamilyCombo);

  m_ranksBox = new QSpinBox(m_mpiControlsContainer);
  m_ranksBox->setObjectName(QStringLiteral("wizardRanksSpin"));
  m_ranksBox->setRange(1, gridlock::core::mpi::kMaxMpiRanks);
  m_ranksBox->setMinimumWidth(112);
  m_ranksBox->setMaximumWidth(120);
  m_ranksBox->setValue(std::clamp(dbgSettings.defaultRanks > 0 ? dbgSettings.defaultRanks : 4, 1, 1024));

  auto *ranksRow = new QHBoxLayout();
  ranksRow->setContentsMargins(0, 0, 0, 0);
  ranksRow->setSpacing(6);
  ranksRow->addWidget(m_ranksBox, 0);
  ranksRow->addSpacing(4);
  auto *presetHint = new QLabel(tr("Presets:"), m_mpiControlsContainer);
  presetHint->setObjectName(QStringLiteral("wizardRankPresetHintLabel"));
  ranksRow->addWidget(presetHint, 0);
  m_rankPresetBtns.clear();
  for (const int preset : {2, 4, 8, 16, 32}) {
    auto *pill = new QPushButton(QString::number(preset), m_mpiControlsContainer);
    pill->setObjectName(QStringLiteral("wizardRankPreset_%1").arg(preset));
    pill->setProperty("role", QStringLiteral("rankPreset"));
    pill->setProperty("rankValue", preset);
    pill->setCheckable(true);
    pill->setCursor(Qt::PointingHandCursor);
    pill->setToolTip(tr("Set MPI ranks to %1").arg(preset));
    connect(pill, &QPushButton::clicked, this, [this, preset]() {
      if (m_ranksBox) m_ranksBox->setValue(preset);
      syncRankPresetButtons();
    });
    m_rankPresetBtns.append(pill);
    ranksRow->addWidget(pill, 0);
  }
  ranksRow->addStretch(1);
  syncRankPresetButtons();
  mpiForm->addRow(tr("Number of Ranks:"), ranksRow);
  mpiVbox->addLayout(mpiForm);

  m_advancedMpiToggleBtn = new QToolButton(m_mpiControlsContainer);
  m_advancedMpiToggleBtn->setObjectName(QStringLiteral("wizardAdvancedMpiToggleBtn"));
  m_advancedMpiToggleBtn->setCheckable(true);
  m_advancedMpiToggleBtn->setChecked(false);
  m_advancedMpiToggleBtn->setFocusPolicy(Qt::TabFocus);
  m_advancedMpiToggleBtn->setCursor(Qt::PointingHandCursor);
  m_advancedMpiToggleBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
  m_advancedMpiToggleBtn->setText(tr("▸ Advanced MPI Topology and Binding"));
  mpiVbox->addWidget(m_advancedMpiToggleBtn);

  m_advancedMpiDrawer = new QWidget(m_mpiControlsContainer);
  m_advancedMpiDrawer->setObjectName(QStringLiteral("wizardAdvancedMpiDrawer"));
  m_advancedMpiDrawer->setVisible(false);
  auto *drawerLayout = new QVBoxLayout(m_advancedMpiDrawer);
  drawerLayout->setContentsMargins(6, 4, 0, 4);
  drawerLayout->setSpacing(6);

  auto *advForm = new QFormLayout();
  advForm->setSpacing(6);
  m_hostfileEdit = new QLineEdit(m_advancedMpiDrawer);
  m_hostfileEdit->setObjectName(QStringLiteral("wizardHostfileEdit"));
  m_hostfileEdit->setPlaceholderText(tr("Optional hostfile path (e.g., hosts.txt)"));
  advForm->addRow(tr("Hostfile:"), m_hostfileEdit);
  drawerLayout->addLayout(advForm);

  auto *chkGrid = new QGridLayout();
  chkGrid->setHorizontalSpacing(14);
  chkGrid->setVerticalSpacing(4);
  m_bindToCoreCheck = new QCheckBox(tr("Bind to Core (--bind-to core)"), m_advancedMpiDrawer);
  m_mapByNodeCheck = new QCheckBox(tr("Map by Node (--map-by node)"), m_advancedMpiDrawer);
  m_useHwThreadsCheck = new QCheckBox(tr("Use Hardware Threads (--use-hwthread-cpus)"), m_advancedMpiDrawer);
  m_oversubscribeCheck = new QCheckBox(tr("Allow Oversubscription (--oversubscribe)"), m_advancedMpiDrawer);
  m_oversubscribeCheck->setToolTip(tr("Allows running more MPI ranks than available physical CPU slots (OpenMPI)."));
  m_reportBindingsCheck = new QCheckBox(tr("Report Bindings (--report-bindings)"), m_advancedMpiDrawer);
  m_displayMapCheck = new QCheckBox(tr("Display Map (--display-map)"), m_advancedMpiDrawer);
  m_tagOutputCheck = new QCheckBox(tr("Tag Output (--tag-output)"), m_advancedMpiDrawer);
  m_tagOutputCheck->setToolTip(tr("Tags each line of output with the rank ID."));
  m_timestampOutputCheck = new QCheckBox(tr("Timestamp Output (--timestamp-output)"), m_advancedMpiDrawer);

  chkGrid->addWidget(m_bindToCoreCheck, 0, 0);
  chkGrid->addWidget(m_mapByNodeCheck, 0, 1);
  chkGrid->addWidget(m_useHwThreadsCheck, 1, 0);
  chkGrid->addWidget(m_oversubscribeCheck, 1, 1);
  chkGrid->addWidget(m_reportBindingsCheck, 2, 0);
  chkGrid->addWidget(m_displayMapCheck, 2, 1);
  chkGrid->addWidget(m_tagOutputCheck, 3, 0);
  chkGrid->addWidget(m_timestampOutputCheck, 3, 1);
  drawerLayout->addLayout(chkGrid);

  auto *rawForm = new QFormLayout();
  rawForm->setSpacing(6);
  m_customMpiArgsEdit = new QLineEdit(m_advancedMpiDrawer);
  m_customMpiArgsEdit->setObjectName(QStringLiteral("wizardCustomMpiArgsEdit"));
  m_customMpiArgsEdit->setPlaceholderText(tr("e.g., -x LD_LIBRARY_PATH --mca btl tcp,self"));
  rawForm->addRow(tr("Raw Launcher Flags:"), m_customMpiArgsEdit);
  drawerLayout->addLayout(rawForm);
  mpiVbox->addWidget(m_advancedMpiDrawer);
  vbox->addWidget(m_mpiControlsContainer);

  connect(m_advancedMpiToggleBtn, &QToolButton::toggled, this, [this](bool open) {
    if (m_advancedMpiDrawer) m_advancedMpiDrawer->setVisible(open);
    m_advancedMpiToggleBtn->setText(
        open ? tr("▾ Advanced MPI Topology and Binding")
             : tr("▸ Advanced MPI Topology and Binding"));
  });

  auto *previewForm = new QFormLayout();
  previewForm->setSpacing(6);
  m_commandPreviewEdit = new QLineEdit(group);
  m_commandPreviewEdit->setObjectName(QStringLiteral("wizardCommandPreviewEdit"));
  m_commandPreviewEdit->setReadOnly(true);
  previewForm->addRow(tr("Command Preview:"), m_commandPreviewEdit);
  vbox->addLayout(previewForm);

  auto refreshAll = [this]() {
    updateMpiPreviewAndLabels();
    updateGeneratedFilesPreview();
    validateCurrentPage();
  };
  connect(m_targetExecEdit, &QLineEdit::textChanged, this, refreshAll);
  connect(m_execArgsEdit, &QLineEdit::textChanged, this, refreshAll);
  connect(m_launcherExecCombo, &QComboBox::currentTextChanged, this, refreshAll);
  connect(m_launcherFamilyCombo, &QComboBox::currentIndexChanged, this, refreshAll);
  connect(m_ranksBox, qOverload<int>(&QSpinBox::valueChanged), this, [this, refreshAll](int) {
    syncRankPresetButtons();
    refreshAll();
  });
  connect(m_hostfileEdit, &QLineEdit::textChanged, this, refreshAll);
  connect(m_customMpiArgsEdit, &QLineEdit::textChanged, this, refreshAll);
  for (QCheckBox *chk : {m_bindToCoreCheck, m_mapByNodeCheck, m_useHwThreadsCheck, m_oversubscribeCheck,
                         m_reportBindingsCheck, m_displayMapCheck, m_tagOutputCheck, m_timestampOutputCheck}) {
    connect(chk, &QCheckBox::toggled, this, refreshAll);
  }

  return group;
}

void ProjectWizard::updateMpiPreviewAndLabels() {
  using namespace gridlock::core;
  const auto tmpl = selectedTemplate();
  const bool usesMpi = ProjectScaffolder::templateUsesMpi(tmpl);
  const QString targetId = ProjectScaffolder::sanitizeTargetIdentifier(projectName());

  if (m_executionGroup) {
    m_executionGroup->setTitle(usesMpi ? tr("MPI Execution Settings") : tr("Execution Settings"));
  }
  if (m_mpiControlsContainer) {
    m_mpiControlsContainer->setVisible(usesMpi);
    if (!usesMpi && m_advancedMpiToggleBtn && m_advancedMpiToggleBtn->isChecked()) {
      m_advancedMpiToggleBtn->setChecked(false);
    }
  }

  if (m_targetExecEdit) {
    if (ProjectScaffolder::isCreationTemplate(tmpl)) {
      ProjectScaffoldSpec tmpSpec;
      tmpSpec.templateId = tmpl;
      tmpSpec.buildSystem = selectedBuildSystem();
      tmpSpec.projectName = projectName();
      tmpSpec.projectRootDir = projectRoot();
      tmpSpec.customTemplateId = selectedCustomTemplateId();
      const QString relBin = ProjectScaffolder::defaultRelativeBinaryPath(tmpSpec, targetId);
      m_targetExecEdit->setPlaceholderText(tr("Auto (%1) or optional override").arg(relBin));
    } else if (tmpl == ProjectTemplateId::ExistingBinarySlurm) {
      m_targetExecEdit->setPlaceholderText(tr("Required path to existing ELF executable"));
    } else {
      m_targetExecEdit->setPlaceholderText(tr("Optional path to compiled target binary"));
    }
  }

  const auto configured = mpiLauncherFamilyFromKey(mpiLauncherFamily());
  const QString mpiBin = mpiExecutable();
  const auto effective =
      (configured != MpiLauncherFamily::Auto)
          ? configured
          : MpiLauncherCommandBuilder::cachedFamilyForBinary(mpiBin).value_or(
                MpiLauncherCommandBuilder::pathFallbackFamily(mpiBin));

  const bool isCustom = (effective == MpiLauncherFamily::Custom);
  const bool isMpich = (effective == MpiLauncherFamily::MpichOrIntel);

  if (m_bindToCoreCheck) {
    m_bindToCoreCheck->setText(isMpich ? tr("Bind to Core (-bind-to core)")
                                       : tr("Bind to Core (--bind-to core)"));
    m_bindToCoreCheck->setEnabled(!isCustom);
  }
  if (m_mapByNodeCheck) {
    m_mapByNodeCheck->setText(isMpich ? tr("Map by Node (-ppn 1)")
                                      : tr("Map by Node (--map-by node)"));
    m_mapByNodeCheck->setEnabled(!isCustom);
  }
  if (m_tagOutputCheck) {
    m_tagOutputCheck->setText(isMpich ? tr("Tag Output (-l)")
                                      : tr("Tag Output (--tag-output)"));
    m_tagOutputCheck->setEnabled(!isCustom);
  }
  if (m_hostfileEdit) {
    m_hostfileEdit->setPlaceholderText(isMpich ? tr("Optional hostfile path (-f <path>)")
                                               : tr("Optional hostfile path (--hostfile <path>)"));
    m_hostfileEdit->setEnabled(!isCustom);
  }
  for (QCheckBox *ompiOnly : {m_useHwThreadsCheck, m_oversubscribeCheck, m_reportBindingsCheck,
                              m_displayMapCheck, m_timestampOutputCheck}) {
    if (ompiOnly) ompiOnly->setEnabled(!isCustom && !isMpich);
  }
  if (m_commandPreviewEdit) {
    m_commandPreviewEdit->setText(mpiLaunchCommand());
  }
}

void ProjectWizard::syncRankPresetButtons() {
  const int cur = m_ranksBox ? m_ranksBox->value() : 0;
  for (QPushButton *pill : m_rankPresetBtns) {
    if (!pill) continue;
    QSignalBlocker blocker(pill);
    pill->setChecked(pill->property("rankValue").toInt() == cur);
  }
}

void ProjectWizard::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const int ctrlMinH = (std::max)(24, fontMetrics().height() + 8);
  const int ctrlMaxH = ctrlMinH + 2;
  const int chkH = (std::max)(20, fontMetrics().height() + 4);
  const QFont uiF = core::ThemeManager::uiFont();
  const double baseUiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const QString uiPtStr = QString::number(baseUiPt, 'f', 1);
  const QString smallPtStr = QString::number((std::max)(8.0, baseUiPt - 0.5), 'f', 1);
  const QString titlePtStr = QString::number(baseUiPt + 2.0, 'f', 1);
  const QString codeCss = core::ThemeManager::codeFontCssStack();
  const QString secBtnBg = pal.isDark ? QColor(pal.surfaceHex).lighter(138).name()
                                      : pal.headerHex;
  const QString secBtnBorder = pal.isDark ? QColor(pal.borderHex).lighter(175).name()
                                          : QColor(pal.borderHex).darker(118).name();
  const QString secBtnPressed = pal.isDark ? QColor(pal.hoverHex).lighter(122).name()
                                           : QColor(pal.hoverHex).darker(108).name();

  setStyleSheet(
      QStringLiteral(
          "QDialog#NewProjectWizardDialog, QScrollArea#wizardMpiScrollArea, QScrollArea#wizardMpiScrollArea > QWidget > QWidget { "
          "  background-color: %1; color: %2; "
          "}"
          "QFrame#wizardTemplateRail { "
          "  background-color: %3; border-right: 1px solid %4; "
          "}"
          "QLabel#wizardTemplateRailHeader { "
          "  color: %5; font-size: %20pt; font-weight: 700; "
          "}"
          "QLabel#wizardRankPresetHintLabel { "
          "  color: %5; font-size: %20pt; font-weight: 600; "
          "}"
          "QLabel#wizardToolchainSummaryLabel { "
          "  background-color: %6; color: %5; border: 1px solid %4; border-radius: 3px; padding: 6px 8px; font-size: %20pt; "
          "}"
          "QLabel#wizardTemplateTitleLabel { "
          "  color: %2; font-size: %21pt; font-weight: 700; "
          "}"
          "QLabel#wizardTemplateDescLabel { "
          "  color: %5; font-size: %19pt; "
          "}"
          "QListWidget#wizardTemplateList { "
          "  background-color: %6; color: %2; border: 1px solid %4; border-radius: 3px; font-size: %19pt; outline: none; "
          "}"
          "QListWidget#wizardTemplateList:focus { border: 1.5px solid %7; }"
          "QListWidget#wizardTemplateList::item { "
          "  padding: 7px 8px; border-bottom: 1px solid %4; "
          "}"
          "QListWidget#wizardTemplateList::item:selected { "
          "  background-color: %7; color: %8; font-weight: 600; "
          "}"
          "QListWidget#wizardTemplateList::item:hover:!selected { "
          "  background-color: %9; color: %2; "
          "}"
          "QScrollArea#wizardMpiScrollArea QGroupBox { "
          "  background-color: %6; border: 1px solid %4; border-radius: 4px; "
          "  margin-top: 8px; padding: 6px 2px 2px 2px; "
          "  color: %2; font-size: %19pt; font-weight: 600; "
          "}"
          "QScrollArea#wizardMpiScrollArea QGroupBox::title { "
          "  subcontrol-origin: margin; subcontrol-position: top left; "
          "  margin-top: 0px; height: 18px; padding: 0px 6px; color: %7; "
          "}"
          "QScrollArea#wizardMpiScrollArea QCheckBox, QScrollArea#wizardMpiScrollArea QRadioButton { "
          "  background: transparent; border: none; color: %2; font-size: %19pt; "
          "  height: %18px; min-height: %18px; spacing: 8px; padding: 1px 0px; "
          "}"
          "QScrollArea#wizardMpiScrollArea QCheckBox:disabled, QScrollArea#wizardMpiScrollArea QRadioButton:disabled { color: %12; }"
          "QScrollArea#wizardMpiScrollArea QLineEdit, QScrollArea#wizardMpiScrollArea QComboBox { "
          "  background-color: %10; color: %2; border: 1px solid %4; border-radius: 3px; "
          "  height: %16px; min-height: %16px; max-height: %17px; padding: 1px 8px; font-size: %19pt; "
          "}"
          "QScrollArea#wizardMpiScrollArea QComboBox QLineEdit { "
          "  background: transparent; border: none; border-radius: 0px; "
          "  min-height: 0px; max-height: %16px; padding: 0px 2px; margin: 0px; "
          "}"
          "QPlainTextEdit#wizardFilesPreviewEdit { "
          "  background-color: %10; color: %2; border: 1px solid %4; border-radius: 3px; padding: 3px 8px; font-size: %19pt; "
          "}"
          "QScrollArea#wizardMpiScrollArea QSpinBox { "
          "  background-color: %10; color: %2; border: 1px solid %4; border-radius: 3px; "
          "  height: %16px; min-height: %16px; max-height: %17px; "
          "  padding: 1px 24px 1px 8px; font-size: %19pt; font-weight: 600; "
          "}"
          "QScrollArea#wizardMpiScrollArea QSpinBox::up-button, QScrollArea#wizardMpiScrollArea QSpinBox::down-button { "
          "  width: 22px; margin-right: 1px; border-left: 1px solid %4; background-color: %13; "
          "}"
          "QScrollArea#wizardMpiScrollArea QSpinBox::up-button:hover, QScrollArea#wizardMpiScrollArea QSpinBox::down-button:hover { "
          "  background-color: %9; "
          "}"
          "QScrollArea#wizardMpiScrollArea QLineEdit:focus, QScrollArea#wizardMpiScrollArea QSpinBox:focus, QScrollArea#wizardMpiScrollArea QComboBox:focus { "
          "  border: 1.5px solid %7; "
          "}"
          "QLineEdit#wizardCommandPreviewEdit, QPlainTextEdit#wizardFilesPreviewEdit { "
          "  font-family: %22; font-size: %20pt; "
          "}"
          "QScrollArea#wizardMpiScrollArea QPushButton, QWidget#wizardFooterWrap QPushButton, QToolButton#wizardAdvancedMpiToggleBtn { "
          "  background-color: %13; color: %2; border: 1px solid %14; border-radius: 4px; "
          "  height: %16px; min-height: %16px; max-height: %17px; "
          "  padding: 1px 12px; font-size: %19pt; font-weight: 600; text-transform: none; "
          "}"
          "QScrollArea#wizardMpiScrollArea QPushButton[role=\"secondaryBtn\"], QWidget#wizardFooterWrap QPushButton[role=\"secondaryBtn\"] { "
          "  background-color: %13; color: %2; border: 1px solid %14; border-radius: 4px; "
          "  height: %16px; min-height: %16px; max-height: %17px; "
          "  padding: 1px 14px; font-size: %19pt; font-weight: 600; text-transform: none; "
          "}"
          "QScrollArea#wizardMpiScrollArea QPushButton[role=\"rankPreset\"] { "
          "  background-color: %10; color: %2; border: 1px solid %14; border-radius: 4px; "
          "  height: %16px; min-height: %16px; max-height: %17px; "
          "  padding: 0px 8px; font-size: %20pt; font-weight: 600; text-transform: none; "
          "}"
          "QScrollArea#wizardMpiScrollArea QPushButton[role=\"rankPreset\"]:checked { "
          "  background-color: %7; color: %8; border: 1px solid %7; font-weight: 700; "
          "}"
          "QScrollArea#wizardMpiScrollArea QPushButton:hover:enabled, QWidget#wizardFooterWrap QPushButton:hover:enabled, QToolButton#wizardAdvancedMpiToggleBtn:hover { "
          "  background-color: %9; border: 1px solid %7; color: %2; "
          "}"
          "QScrollArea#wizardMpiScrollArea QPushButton[role=\"rankPreset\"]:checked:hover { "
          "  background-color: %7; color: %8; border: 1px solid %7; "
          "}"
          "QScrollArea#wizardMpiScrollArea QPushButton:pressed:enabled, QWidget#wizardFooterWrap QPushButton:pressed:enabled { "
          "  background-color: %15; border: 1px solid %7; "
          "}"
          "QPushButton#wizardCreateProjectBtn:enabled { "
          "  background-color: %7; color: %8; border: 1px solid %7; font-weight: 700; text-transform: none; "
          "}"
          "QScrollArea#wizardMpiScrollArea QPushButton:disabled, QWidget#wizardFooterWrap QPushButton:disabled { "
          "  background-color: %11; color: %12; border: 1px solid %4; "
          "}"
          "QWidget#wizardFooterWrap { "
          "  background-color: %3; border-top: 1px solid %4; "
          "}"
          "QDialogButtonBox#wizardFooterButtons { "
          "  background: transparent; border: none; padding: 0px; "
          "}")
          .arg(pal.canvasHex, pal.textHex, pal.headerHex, pal.borderHex, pal.mutedTextHex,
               pal.surfaceHex, pal.accentHex, pal.accentTextHex, pal.hoverHex)
          .arg(pal.inputHex, pal.disabledBgHex, pal.disabledTextHex,
               secBtnBg, secBtnBorder, secBtnPressed)
          .arg(ctrlMinH)
          .arg(ctrlMaxH)
          .arg(chkH)
          .arg(uiPtStr, smallPtStr, titlePtStr, codeCss));
  updateControlMetrics();
  validateCurrentPage();
}

void ProjectWizard::updateControlMetrics() {
  const int ctrlMinH = (std::max)(24, fontMetrics().height() + 8);
  for (QPushButton *btn : findChildren<QPushButton *>()) {
    const QString role = btn->property("role").toString();
    if (role == QStringLiteral("rankPreset")) {
      btn->setMinimumHeight(ctrlMinH);
      btn->setMinimumWidth((std::max)(36, btn->sizeHint().width() + 10));
    } else if (role == QStringLiteral("secondaryBtn")) {
      btn->setMinimumHeight(ctrlMinH);
      btn->setMinimumWidth((std::max)(90, btn->sizeHint().width() + 20));
    } else {
      btn->setMinimumHeight(ctrlMinH);
      btn->setMinimumWidth((std::max)(116, btn->sizeHint().width() + 22));
    }
  }
  for (QLineEdit *edit : findChildren<QLineEdit *>()) {
    if (qobject_cast<QComboBox *>(edit->parentWidget()) ||
        qobject_cast<QAbstractSpinBox *>(edit->parentWidget())) {
      continue;
    }
    edit->setMinimumHeight(ctrlMinH);
  }
  for (QComboBox *combo : findChildren<QComboBox *>()) combo->setMinimumHeight(ctrlMinH);
  for (QSpinBox *spin : findChildren<QSpinBox *>()) spin->setMinimumHeight(ctrlMinH);
  if (m_advancedMpiToggleBtn) {
    m_advancedMpiToggleBtn->setMinimumHeight(ctrlMinH);
    m_advancedMpiToggleBtn->setMinimumWidth((std::max)(220, m_advancedMpiToggleBtn->sizeHint().width() + 18));
  }
  if (m_templateRail) {
    const int railW = (std::max)(248, fontMetrics().horizontalAdvance(tr("MPI + OpenMP Hybrid (C++23)")) + 48);
    m_templateRail->setMinimumWidth(railW);
    m_templateRail->setMaximumWidth((std::max)(railW + 40, 310));
  }
}

QString ProjectWizard::mpiExecutable() const {
  const QString raw = m_launcherExecCombo ? m_launcherExecCombo->currentText().trimmed() : QString();
  return raw.isEmpty() ? QStringLiteral("mpirun") : raw;
}

QString ProjectWizard::mpiLauncherFamily() const {
  return m_launcherFamilyCombo ? m_launcherFamilyCombo->currentData().toString() : QStringLiteral("auto");
}

QString ProjectWizard::mpiExtraFlags() const {
  using namespace gridlock::core;
  const auto opts = buildWizardLaunchOptions(
      mpiExecutable(), m_launcherFamilyCombo, m_ranksBox, m_hostfileEdit,
      m_bindToCoreCheck, m_mapByNodeCheck, m_useHwThreadsCheck,
      m_oversubscribeCheck, m_reportBindingsCheck, m_displayMapCheck,
      m_tagOutputCheck, m_timestampOutputCheck, m_customMpiArgsEdit,
      m_targetExecEdit);
  const auto effective =
      (opts.family != MpiLauncherFamily::Auto)
          ? opts.family
          : MpiLauncherCommandBuilder::cachedFamilyForBinary(opts.launcherExecutable).value_or(
                MpiLauncherCommandBuilder::pathFallbackFamily(opts.launcherExecutable));
  return MpiLauncherCommandBuilder::buildGlobalFlags(opts, effective).join(QLatin1Char(' '));
}

QString ProjectWizard::mpiLaunchCommand() const {
  using namespace gridlock::core;
  const auto tmpl = selectedTemplate();
  if (!ProjectScaffolder::templateUsesMpi(tmpl)) {
    const QString targetId = ProjectScaffolder::sanitizeTargetIdentifier(projectName());
    QString bin = targetBinary().trimmed();
    if (bin.isEmpty()) {
      ProjectScaffoldSpec tmpSpec;
      tmpSpec.templateId = tmpl;
      tmpSpec.buildSystem = selectedBuildSystem();
      tmpSpec.projectName = projectName();
      tmpSpec.projectRootDir = projectRoot();
      tmpSpec.customTemplateId = selectedCustomTemplateId();
      bin = ProjectScaffolder::defaultRelativeBinaryPath(tmpSpec, targetId);
      if (bin.isEmpty()) bin = QStringLiteral("./") + targetId;
      else if (!bin.startsWith(QLatin1Char('/')) && !bin.startsWith(QStringLiteral("./"))) {
        bin.prepend(QStringLiteral("./"));
      }
    }
    const QString args = executableArguments().trimmed();
    return args.isEmpty() ? bin : (bin + QLatin1Char(' ') + args);
  }
  const auto opts = buildWizardLaunchOptions(
      mpiExecutable(), m_launcherFamilyCombo, m_ranksBox, m_hostfileEdit,
      m_bindToCoreCheck, m_mapByNodeCheck, m_useHwThreadsCheck,
      m_oversubscribeCheck, m_reportBindingsCheck, m_displayMapCheck,
      m_tagOutputCheck, m_timestampOutputCheck, m_customMpiArgsEdit,
      m_targetExecEdit);
  const auto effective =
      (opts.family != MpiLauncherFamily::Auto)
          ? opts.family
          : MpiLauncherCommandBuilder::cachedFamilyForBinary(opts.launcherExecutable).value_or(
                MpiLauncherCommandBuilder::pathFallbackFamily(opts.launcherExecutable));
  return MpiLauncherCommandBuilder::buildLaunchCommand(opts, effective).join(QLatin1Char(' '));
}

}  // namespace gridlock::ui::dialogs
