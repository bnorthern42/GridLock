/**
 * @file ProjectWizard.cpp
 * @brief Implementation of new MPI project initialization wizard.
 *
 * Implements the multi-page wizard workflow, handling workspace path browsing,
 * executable selection, MPI rank allocation, and mpirun command composition.
 */

#include "ProjectWizard.hpp"

#include "../../../core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QStandardPaths>
#include <QStringList>
#include <QVBoxLayout>

namespace gridlock::ui::dialogs {

/**
 * @brief Constructs wizard pages, applies dark-slate chrome, and sets modal window geometry.
 * @param parent Optional parent widget.
 */
ProjectWizard::ProjectWizard(QWidget *parent) : QWizard(parent) {
  setWindowTitle("New Project Wizard");
  setMinimumSize(580, 480);
  resize(620, 520);
  const auto pal = core::ThemeManager::activePalette();
  setStyleSheet(QStringLiteral(
      "QWizard, QWizardPage, QScrollArea { background: %1; color: %2; }"
      "QLineEdit, QSpinBox, QComboBox { background: %3; color: %2; border: 1px solid %4; "
      "border-radius: 2px; padding: 1px 6px; min-height: 24px; }"
      "QPushButton { background: %5; color: %2; border: 1px solid %4; "
      "border-radius: 2px; padding: 2px 10px; min-height: 24px; }")
                    .arg(pal.canvasHex, pal.textHex, pal.inputHex, pal.borderHex, pal.surfaceHex));
  addPage(createWorkspacePage());
  addPage(createMpiPage());

  // Enforce font-metric-aware control minimum heights across all wizard inputs and navigation buttons.
  const int ctrlMinH = std::max(24, fontMetrics().height() + 8);
  for (QPushButton *btn : findChildren<QPushButton *>()) btn->setMinimumHeight(ctrlMinH);
  for (QLineEdit *edit : findChildren<QLineEdit *>()) edit->setMinimumHeight(ctrlMinH);
  for (QComboBox *combo : findChildren<QComboBox *>()) combo->setMinimumHeight(ctrlMinH);
  for (QSpinBox *spin : findChildren<QSpinBox *>()) spin->setMinimumHeight(ctrlMinH);
  updateMpiPreviewAndLabels();

  // Pre-warm `mpirun --version` dialect cache off the GUI thread so slow shared filesystems never stall wizard open.
  const QString mpiBin = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
  gridlock::core::MpiLauncherCommandBuilder::warmCacheAsync(
      mpiBin, this, [this](gridlock::core::MpiLauncherFamily) { updateMpiPreviewAndLabels(); });

  // Persist inferior executable arguments, project name, launcher family, and pure MPI flags on accept.
  connect(this, &QDialog::accepted, this, [this]() {
    const QString wsRoot = projectRoot().trimmed();
    if (wsRoot.isEmpty()) return;
    auto &cfg = gridlock::core::ConfigManager::instance();
    cfg.setWorkspace(wsRoot);
    auto ps = cfg.loadProjectSettings();
    if (!projectName().isEmpty()) ps.projectName = projectName();
    if (!targetBinary().trimmed().isEmpty()) ps.targetBinary = targetBinary().trimmed().toStdString();
    ps.workingDirectory = wsRoot.toStdString();
    ps.targetArguments = executableArguments().trimmed();
    ps.programArguments = ps.targetArguments.toStdString();
    ps.mpiRanks = ranks();
    ps.mpiArgs = mpiExtraFlags();
    cfg.saveProjectSettings(ps);

    auto ds = cfg.debuggerSettings();
    if (ds.mpiExecutable.trimmed().isEmpty()) ds.mpiExecutable = QStringLiteral("mpirun");
    ds.defaultRanks = ranks();
    ds.mpiArgs = ps.mpiArgs;
    ds.mpiLauncherFamily = mpiLauncherFamily();
    cfg.saveDebuggerSettings(ds);
  });
}

namespace {
class ValidatedWizardPage final : public QWizardPage {
public:
  explicit ValidatedWizardPage(ProjectWizard *wiz) : QWizardPage(wiz), m_wizard(wiz) {}
  bool validatePage() override { return m_wizard ? m_wizard->validateCurrentPage() : false; }
private:
  ProjectWizard *m_wizard = nullptr;
};
}  // namespace

bool ProjectWizard::validateCurrentPage() {
  const bool valid = !projectRoot().trimmed().isEmpty();
  if (m_workspaceValidationLabel) {
    m_workspaceValidationLabel->setText(valid ? QString() : tr("Workspace Directory is required."));
    m_workspaceValidationLabel->setVisible(!valid);
  }
  if (!valid && m_workspaceDirEdit) m_workspaceDirEdit->setFocus();
  return valid;
}

/**
 * @brief Constructs Page 1: Workspace root, project name, target executable, and args.
 * @return Configured wizard page instance.
 */
QWizardPage *ProjectWizard::createWorkspacePage() {
  auto *page = new ValidatedWizardPage(this);
  page->setTitle("Workspace Settings");

  auto *layout = new QFormLayout(page);

  const int ctrlMinH = std::max(24, fontMetrics().height() + 8);
  // Project name field.
  m_projectNameEdit = new QLineEdit();
  m_projectNameEdit->setObjectName(QStringLiteral("wizardProjectNameEdit"));
  m_projectNameEdit->setMinimumHeight(ctrlMinH);
  layout->addRow("Project Name:", m_projectNameEdit);

  // Workspace folder selector with directory browse button.
  m_workspaceDirEdit = new QLineEdit();
  m_workspaceDirEdit->setObjectName(QStringLiteral("wizardWorkspaceDirEdit"));
  m_workspaceDirEdit->setMinimumHeight(ctrlMinH);
  auto *dirBtn = new QPushButton("Browse...");
  dirBtn->setMinimumHeight(ctrlMinH);
  connect(dirBtn, &QPushButton::clicked, this, [this]() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Workspace Directory");
    if (!dir.isEmpty()) m_workspaceDirEdit->setText(dir);
  });
  auto *dirLayout = new QHBoxLayout();
  dirLayout->addWidget(m_workspaceDirEdit);
  dirLayout->addWidget(dirBtn);
  layout->addRow("Workspace Directory:", dirLayout);

  m_workspaceValidationLabel = new QLabel(page);
  m_workspaceValidationLabel->setObjectName(QStringLiteral("wizardWorkspaceValidationLabel"));
  m_workspaceValidationLabel->setStyleSheet(
      QStringLiteral("color: %1; font-weight: bold;").arg(core::ThemeManager::activePalette().errorHex));
  m_workspaceValidationLabel->setVisible(false);
  layout->addRow(QString(), m_workspaceValidationLabel);
  connect(m_workspaceDirEdit, &QLineEdit::textChanged, this, [this](const QString &t) {
    if (m_workspaceValidationLabel && !t.trimmed().isEmpty()) {
      m_workspaceValidationLabel->clear();
      m_workspaceValidationLabel->setVisible(false);
    }
  });

  // Target executable path with file browse button.
  m_targetExecEdit = new QLineEdit();
  m_targetExecEdit->setObjectName(QStringLiteral("wizardTargetExecEdit"));
  m_targetExecEdit->setMinimumHeight(ctrlMinH);
  auto *execBtn = new QPushButton("Browse...");
  execBtn->setMinimumHeight(ctrlMinH);
  connect(execBtn, &QPushButton::clicked, this, [this]() {
    QString file = QFileDialog::getOpenFileName(this, "Select Target Executable");
    if (!file.isEmpty()) m_targetExecEdit->setText(file);
  });
  auto *execLayout = new QHBoxLayout();
  execLayout->addWidget(m_targetExecEdit);
  execLayout->addWidget(execBtn);
  layout->addRow("Target Executable:", execLayout);

  // CLI argument string passed to the inferior binary (never injected into mpirun flags).
  m_execArgsEdit = new QLineEdit();
  m_execArgsEdit->setObjectName(QStringLiteral("wizardExecArgsEdit"));
  m_execArgsEdit->setMinimumHeight(ctrlMinH);
  m_execArgsEdit->setPlaceholderText("-v --config=file.txt");
  layout->addRow("Executable Arguments:", m_execArgsEdit);

  return page;
}

/**
 * @brief Constructs Page 2: MPI ranks, CPU binding, oversubscription, and MCA flags.
 * @return Configured wizard page instance.
 */
QWizardPage *ProjectWizard::createMpiPage() {
  auto *page = new ValidatedWizardPage(this);
  page->setTitle("MPI Settings");
  auto *pageLayout = new QVBoxLayout(page);
  pageLayout->setContentsMargins(0, 0, 0, 0);
  auto *scroll = new QScrollArea(page);
  scroll->setObjectName(QStringLiteral("wizardMpiScrollArea"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  auto *content = new QWidget(scroll);
  auto *layout = new QFormLayout(content);
  scroll->setWidget(content);
  pageLayout->addWidget(scroll);

  // Launcher dialect preset selector (Auto-detect, OpenMPI, MPICH / Intel MPI, Custom).
  m_launcherFamilyCombo = new QComboBox();
  m_launcherFamilyCombo->setObjectName(QStringLiteral("wizardLauncherFamilyCombo"));
  m_launcherFamilyCombo->addItem(QStringLiteral("Auto-detect (mpirun --version)"), QStringLiteral("auto"));
  m_launcherFamilyCombo->addItem(QStringLiteral("OpenMPI"), QStringLiteral("openmpi"));
  m_launcherFamilyCombo->addItem(QStringLiteral("MPICH / Intel MPI"), QStringLiteral("mpich"));
  m_launcherFamilyCombo->addItem(QStringLiteral("Custom (Raw Flags Only)"), QStringLiteral("custom"));
  const QString savedFamily = gridlock::core::ConfigManager::instance().debuggerSettings().mpiLauncherFamily;
  const int familyIdx = m_launcherFamilyCombo->findData(savedFamily);
  if (familyIdx >= 0) m_launcherFamilyCombo->setCurrentIndex(familyIdx);
  layout->addRow("Launcher Family:", m_launcherFamilyCombo);

  // Number of parallel MPI ranks to allocate.
  m_ranksBox = new QSpinBox();
  m_ranksBox->setObjectName(QStringLiteral("wizardRanksSpin"));
  m_ranksBox->setMinimum(1);
  m_ranksBox->setMaximum(1024);
  m_ranksBox->setValue(4);
  layout->addRow("Number of Ranks:", m_ranksBox);

  // Optional hostfile override (--hostfile for OpenMPI, -f for MPICH/Intel MPI).
  m_hostfileEdit = new QLineEdit();
  m_hostfileEdit->setObjectName(QStringLiteral("wizardHostfileEdit"));
  m_hostfileEdit->setPlaceholderText("Optional hostfile path (e.g., hosts.txt)");
  layout->addRow("Hostfile:", m_hostfileEdit);

  // Process-to-core binding checkboxes.
  m_bindToCoreCheck = new QCheckBox("Bind to Core (--bind-to core)");
  layout->addRow(m_bindToCoreCheck);

  m_mapByNodeCheck = new QCheckBox("Map by Node (--map-by node)");
  layout->addRow(m_mapByNodeCheck);

  m_useHwThreadsCheck = new QCheckBox("Use Hardware Threads (--use-hwthread-cpus)");
  layout->addRow(m_useHwThreadsCheck);

  // Oversubscription and telemetry output flags.
  m_oversubscribeCheck = new QCheckBox("Allow Oversubscription (--oversubscribe)");
  m_oversubscribeCheck->setToolTip("Allows running more MPI ranks than available physical CPU slots (OpenMPI).");
  layout->addRow(m_oversubscribeCheck);

  m_reportBindingsCheck = new QCheckBox("Report Bindings (--report-bindings)");
  layout->addRow(m_reportBindingsCheck);

  m_displayMapCheck = new QCheckBox("Display Map (--display-map)");
  layout->addRow(m_displayMapCheck);

  m_tagOutputCheck = new QCheckBox("Tag Output (--tag-output)");
  m_tagOutputCheck->setToolTip("Tags each line of output with the rank ID.");
  layout->addRow(m_tagOutputCheck);

  m_timestampOutputCheck = new QCheckBox("Timestamp Output (--timestamp-output)");
  layout->addRow(m_timestampOutputCheck);

  // Freeform raw launcher arguments escape hatch.
  m_customMpiArgsEdit = new QLineEdit();
  m_customMpiArgsEdit->setObjectName(QStringLiteral("wizardCustomMpiArgsEdit"));
  m_customMpiArgsEdit->setPlaceholderText("e.g., -x LD_LIBRARY_PATH --mca btl tcp,self (or full custom flags)");
  layout->addRow("Raw Launcher Flags:", m_customMpiArgsEdit);

  // Read-only live command preview reflecting dialect flag translation.
  m_commandPreviewEdit = new QLineEdit();
  m_commandPreviewEdit->setObjectName(QStringLiteral("wizardCommandPreviewEdit"));
  m_commandPreviewEdit->setReadOnly(true);
  layout->addRow("Command Preview:", m_commandPreviewEdit);

  auto bindPreview = [this]() { updateMpiPreviewAndLabels(); };
  connect(m_launcherFamilyCombo, &QComboBox::currentIndexChanged, this, bindPreview);
  connect(m_ranksBox, qOverload<int>(&QSpinBox::valueChanged), this, bindPreview);
  connect(m_hostfileEdit, &QLineEdit::textChanged, this, bindPreview);
  connect(m_customMpiArgsEdit, &QLineEdit::textChanged, this, bindPreview);
  if (m_targetExecEdit) connect(m_targetExecEdit, &QLineEdit::textChanged, this, bindPreview);
  for (QCheckBox *chk : {m_bindToCoreCheck, m_mapByNodeCheck, m_useHwThreadsCheck, m_oversubscribeCheck,
                         m_reportBindingsCheck, m_displayMapCheck, m_tagOutputCheck, m_timestampOutputCheck}) {
    connect(chk, &QCheckBox::toggled, this, bindPreview);
  }

  return page;
}

void ProjectWizard::updateMpiPreviewAndLabels() {
  using namespace gridlock::core;
  const auto configured = mpiLauncherFamilyFromKey(mpiLauncherFamily());
  const QString mpiBin = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
  const auto effective =
      (configured != MpiLauncherFamily::Auto)
          ? configured
          : MpiLauncherCommandBuilder::cachedFamilyForBinary(mpiBin).value_or(
                MpiLauncherCommandBuilder::pathFallbackFamily(mpiBin));

  const bool isCustom = (effective == MpiLauncherFamily::Custom);
  const bool isMpich = (effective == MpiLauncherFamily::MpichOrIntel);

  if (m_bindToCoreCheck) {
    m_bindToCoreCheck->setText(isMpich ? QStringLiteral("Bind to Core (-bind-to core)")
                                       : QStringLiteral("Bind to Core (--bind-to core)"));
    m_bindToCoreCheck->setEnabled(!isCustom);
  }
  if (m_mapByNodeCheck) {
    m_mapByNodeCheck->setText(isMpich ? QStringLiteral("Map by Node (-ppn 1)")
                                      : QStringLiteral("Map by Node (--map-by node)"));
    m_mapByNodeCheck->setEnabled(!isCustom);
  }
  if (m_tagOutputCheck) {
    m_tagOutputCheck->setText(isMpich ? QStringLiteral("Tag Output (-l)")
                                      : QStringLiteral("Tag Output (--tag-output)"));
    m_tagOutputCheck->setEnabled(!isCustom);
  }
  if (m_hostfileEdit) {
    m_hostfileEdit->setPlaceholderText(isMpich ? QStringLiteral("Optional hostfile path (-f <path>)")
                                               : QStringLiteral("Optional hostfile path (--hostfile <path>)"));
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

namespace {
gridlock::core::MpiLaunchOptions buildWizardOptions(
    const QComboBox *familyCombo, const QSpinBox *ranksBox, const QLineEdit *hostfileEdit,
    const QCheckBox *bindToCore, const QCheckBox *mapByNode, const QCheckBox *useHwThreads,
    const QCheckBox *oversubscribe, const QCheckBox *reportBindings, const QCheckBox *displayMap,
    const QCheckBox *tagOutput, const QCheckBox *timestampOutput, const QLineEdit *customArgsEdit,
    const QLineEdit *targetExecEdit) {
  gridlock::core::MpiLaunchOptions opts;
  opts.family = gridlock::core::mpiLauncherFamilyFromKey(
      familyCombo ? familyCombo->currentData().toString() : QStringLiteral("auto"));
  opts.launcherExecutable = QStringLiteral("mpirun");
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

QString ProjectWizard::mpiLauncherFamily() const {
  return m_launcherFamilyCombo ? m_launcherFamilyCombo->currentData().toString() : QStringLiteral("auto");
}

QString ProjectWizard::mpiExtraFlags() const {
  using namespace gridlock::core;
  const auto opts = buildWizardOptions(m_launcherFamilyCombo, m_ranksBox, m_hostfileEdit,
                                       m_bindToCoreCheck, m_mapByNodeCheck, m_useHwThreadsCheck,
                                       m_oversubscribeCheck, m_reportBindingsCheck, m_displayMapCheck,
                                       m_tagOutputCheck, m_timestampOutputCheck, m_customMpiArgsEdit,
                                       m_targetExecEdit);
  const QString mpiBin = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
  const auto effective = (opts.family != MpiLauncherFamily::Auto)
                             ? opts.family
                             : MpiLauncherCommandBuilder::cachedFamilyForBinary(mpiBin).value_or(
                                   MpiLauncherCommandBuilder::pathFallbackFamily(mpiBin));
  return MpiLauncherCommandBuilder::buildGlobalFlags(opts, effective).join(QLatin1Char(' '));
}

/**
 * @brief Constructs the synthesized `mpirun` command string (pure MPI flags + binary; target `execArgs` are stored in `ProjectSettings::programArguments`).
 * @return Shell command line string.
 */
QString ProjectWizard::mpiLaunchCommand() const {
  using namespace gridlock::core;
  const auto opts = buildWizardOptions(m_launcherFamilyCombo, m_ranksBox, m_hostfileEdit,
                                       m_bindToCoreCheck, m_mapByNodeCheck, m_useHwThreadsCheck,
                                       m_oversubscribeCheck, m_reportBindingsCheck, m_displayMapCheck,
                                       m_tagOutputCheck, m_timestampOutputCheck, m_customMpiArgsEdit,
                                       m_targetExecEdit);
  const QString mpiBin = QStandardPaths::findExecutable(QStringLiteral("mpirun"));
  const auto effective = (opts.family != MpiLauncherFamily::Auto)
                             ? opts.family
                             : MpiLauncherCommandBuilder::cachedFamilyForBinary(mpiBin).value_or(
                                   MpiLauncherCommandBuilder::pathFallbackFamily(mpiBin));
  return MpiLauncherCommandBuilder::buildLaunchCommand(opts, effective).join(QLatin1Char(' '));
}

QString ProjectWizard::projectName() const {
  return m_projectNameEdit ? m_projectNameEdit->text().trimmed() : QString();
}

/**
 * @brief Retrieves user-specified target command-line arguments.
 * @return Argument string.
 */
QString ProjectWizard::executableArguments() const { return m_execArgsEdit->text(); }

/**
 * @brief Retrieves the chosen project root workspace directory.
 * @return Filesystem directory path.
 */
QString ProjectWizard::projectRoot() const { return m_workspaceDirEdit->text(); }

/**
 * @brief Retrieves the target executable binary path.
 * @return Absolute binary path.
 */
QString ProjectWizard::targetBinary() const { return m_targetExecEdit->text(); }

/**
 * @brief Retrieves the number of MPI ranks configured in the wizard.
 * @return Integer rank count.
 */
int ProjectWizard::ranks() const { return m_ranksBox->value(); }

}  // namespace gridlock::ui::dialogs
