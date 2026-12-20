/**
 * @file LaunchConfigDialog.cpp
 * @brief Implementation of the split-pane LaunchConfigDialog for named Run/Debug configurations.
 */

#include "LaunchConfigDialog.hpp"
#include "../../../core/mpi/MpiLimits.hpp"

#include <algorithm>

#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QVBoxLayout>

#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileDialogHelper.hpp"
#include "EnvVarsEditorWidget.hpp"
#include "ProjectDialogStyle.hpp"

namespace gridlock::ui {

LaunchConfigDialog::LaunchConfigDialog(const QString& workspacePath, QWidget* parent)
    : QDialog(parent), m_workspacePath(workspacePath.trimmed()) {
  setObjectName(QStringLiteral("LaunchConfigDialog"));
  setWindowTitle(tr("Run / Debug Configurations"));
  int minW = 680, minH = 460;
  int targetW = 880, targetH = 560;
  if (QGuiApplication::platformName() != QStringLiteral("offscreen")) {
    if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
      const QRect avail = scr->availableGeometry();
      if (avail.width() > 0 && avail.height() > 0) {
        minW = (std::min)(minW, (std::max)(560, avail.width() - 40));
        minH = (std::min)(minH, (std::max)(400, avail.height() - 40));
        targetW = (std::min)(targetW, (std::max)(minW, avail.width() - 40));
        targetH = (std::min)(targetH, (std::max)(minH, avail.height() - 40));
      }
    }
  }
  setMinimumSize(minW, minH);
  resize(targetW, targetH);

  auto applyLaunchStyle = [this]() {
    const auto pal = gridlock::core::ThemeManager::activePalette();
    const QString uiPt = QString::number(gridlock::core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
    setStyleSheet(workstationDialogStyleSheet() +
                  QStringLiteral(
                      "QListWidget#launchConfigList { background-color: %1; color: %2; border: 1px solid %3; "
                      "border-radius: 4px; font-size: %6pt; padding: 4px; }"
                      "QListWidget#launchConfigList::item { padding: 6px 8px; border-radius: 3px; }"
                      "QListWidget#launchConfigList::item:selected { background-color: %4; color: %5; }")
                      .arg(pal.inputHex, pal.textHex, pal.borderHex, pal.selectionBgHex, pal.selectionTextHex, uiPt));
  };
  applyLaunchStyle();
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
          this, [applyLaunchStyle](bool) { applyLaunchStyle(); });

  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(12, 12, 12, 12);
  rootLayout->setSpacing(10);

  auto* splitter = new QSplitter(Qt::Horizontal, this);
  splitter->setChildrenCollapsible(false);

  // Left pane: configuration list + Add / Duplicate / Remove buttons.
  auto* leftPane = new QWidget(splitter);
  auto* leftLayout = new QVBoxLayout(leftPane);
  leftLayout->setContentsMargins(0, 0, 6, 0);
  leftLayout->setSpacing(6);

  auto* listTitle = new QLabel(tr("Configurations"), leftPane);
  leftLayout->addWidget(listTitle);

  m_configList = new QListWidget(leftPane);
  m_configList->setObjectName(QStringLiteral("launchConfigList"));
  leftLayout->addWidget(m_configList, 1);

  auto* leftBtns = new QHBoxLayout();
  leftBtns->setSpacing(4);
  m_addBtn = new QPushButton(tr("Add"), leftPane);
  m_addBtn->setObjectName(QStringLiteral("launchConfigAddBtn"));
  m_dupBtn = new QPushButton(tr("Duplicate"), leftPane);
  m_dupBtn->setObjectName(QStringLiteral("launchConfigDuplicateBtn"));
  m_removeBtn = new QPushButton(tr("Remove"), leftPane);
  m_removeBtn->setObjectName(QStringLiteral("launchConfigRemoveBtn"));
  leftBtns->addWidget(m_addBtn);
  leftBtns->addWidget(m_dupBtn);
  leftBtns->addWidget(m_removeBtn);
  leftLayout->addLayout(leftBtns);

  // Right pane: scrollable form + reusable EnvVarsEditorWidget.
  auto* rightScroll = new QScrollArea(splitter);
  rightScroll->setObjectName(QStringLiteral("launchConfigFormScrollArea"));
  rightScroll->setWidgetResizable(true);
  rightScroll->setFrameShape(QFrame::NoFrame);
  auto* rightPane = new QGroupBox(tr("Configuration Settings"), rightScroll);
  auto* form = new QFormLayout(rightPane);
  form->setContentsMargins(10, 14, 10, 10);
  form->setSpacing(8);

  m_nameEdit = new QLineEdit(rightPane);
  m_nameEdit->setObjectName(QStringLiteral("launchConfigNameEdit"));
  form->addRow(tr("Name:"), m_nameEdit);

  m_targetCombo = new QComboBox(rightPane);
  m_targetCombo->setObjectName(QStringLiteral("launchConfigTargetCombo"));
  m_targetCombo->setEditable(true);
  if (parent) {
    if (auto* toolbarTarget = parent->findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector"))) {
      for (int i = 0; i < toolbarTarget->count(); ++i) {
        const QString data = toolbarTarget->itemData(i).toString();
        if (!data.isEmpty() && data != QStringLiteral("__open_binary__")) {
          m_targetCombo->addItem(data, data);
        }
      }
    }
  }
  m_targetBrowseBtn = new QPushButton(tr("Browse..."), rightPane);
  m_targetBrowseBtn->setObjectName(QStringLiteral("launchConfigTargetBrowseBtn"));
  auto* targetRow = new QHBoxLayout();
  targetRow->setSpacing(6);
  targetRow->addWidget(m_targetCombo, 1);
  targetRow->addWidget(m_targetBrowseBtn);
  form->addRow(tr("Target Binary / Source:"), targetRow);

  m_argsEdit = new QLineEdit(rightPane);
  m_argsEdit->setObjectName(QStringLiteral("launchConfigArgsEdit"));
  m_argsEdit->setPlaceholderText(tr("e.g., --mesh fine.msh --tol 1e-6"));
  form->addRow(tr("Program Arguments:"), m_argsEdit);

  m_workDirEdit = new QLineEdit(rightPane);
  m_workDirEdit->setObjectName(QStringLiteral("launchConfigWorkDirEdit"));
  m_workDirBrowseBtn = new QPushButton(tr("Browse..."), rightPane);
  m_workDirBrowseBtn->setObjectName(QStringLiteral("launchConfigWorkDirBrowseBtn"));
  auto* wdRow = new QHBoxLayout();
  wdRow->setSpacing(6);
  wdRow->addWidget(m_workDirEdit, 1);
  wdRow->addWidget(m_workDirBrowseBtn);
  form->addRow(tr("Working Directory:"), wdRow);

  m_ranksSpin = new QSpinBox(rightPane);
  m_ranksSpin->setObjectName(QStringLiteral("launchConfigRanksSpin"));
  m_ranksSpin->setRange(1, gridlock::core::mpi::kMaxMpiRanks);
  m_mpiArgsEdit = new QLineEdit(rightPane);
  m_mpiArgsEdit->setObjectName(QStringLiteral("launchConfigMpiArgsEdit"));
  m_mpiArgsEdit->setPlaceholderText(tr("e.g., --oversubscribe --bind-to core"));
  auto* mpiRow = new QHBoxLayout();
  mpiRow->setSpacing(6);
  mpiRow->addWidget(m_ranksSpin);
  mpiRow->addWidget(new QLabel(tr("MPI Args:"), rightPane));
  mpiRow->addWidget(m_mpiArgsEdit, 1);
  form->addRow(tr("MPI Ranks (-np):"), mpiRow);

  m_pmpiSidecarCheck = new QCheckBox(
      tr("Preload MPI Message Queue & Request Inspector (libgridlock_pmpi.so)"), rightPane);
  m_pmpiSidecarCheck->setObjectName(QStringLiteral("launchConfigPmpiSidecarCheck"));
  m_pmpiSidecarCheck->setToolTip(
      tr("Sets LD_PRELOAD=libgridlock_pmpi.so on launched MPI ranks to capture Posted Receives, "
         "Active Sends, and open/overwritten/orphaned MPI_Request handles in POSIX shared memory."));
  form->addRow(tr("MPI Queue Sidecar:"), m_pmpiSidecarCheck);

  m_pthreadTraceCheck = new QCheckBox(
      tr("Enable pthread contention tracing (libgridlock_pthread.so)"), rightPane);
  m_pthreadTraceCheck->setObjectName(QStringLiteral("launchConfigPthreadTraceCheck"));
  m_pthreadTraceCheck->setToolTip(
      tr("Injects libgridlock_pthread.so via LD_PRELOAD to trace 1:1 OS-thread lifecycles, "
         "mutex/condvar contention, and wait-for deadlock cycles."));
  form->addRow(tr("OS Thread Tracing:"), m_pthreadTraceCheck);

  m_replayModeCombo = new QComboBox(rightPane);
  m_replayModeCombo->setObjectName(QStringLiteral("launchConfigReplayModeCombo"));
  m_replayModeCombo->addItem(tr("Off"), QStringLiteral("off"));
  m_replayModeCombo->addItem(tr("Record Wildcards (.gridlock/mpi_replay_rank_*.bin)"), QStringLiteral("record"));
  m_replayModeCombo->addItem(tr("Deterministic Replay"), QStringLiteral("replay"));
  m_replayModeCombo->setToolTip(
      tr("Records or replays resolved MPI_ANY_SOURCE, MPI_ANY_TAG, MPI_Test, MPI_Waitany, and MPI_Waitsome outcomes "
         "using local .gridlock/mpi_replay_rank_<r>.bin traces (auto-enables PMPI sidecar when active)."));
  form->addRow(tr("Wildcard Replay:"), m_replayModeCombo);
  connect(m_replayModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (!m_loadingForm && idx > 0 && m_pmpiSidecarCheck && !m_pmpiSidecarCheck->isChecked()) {
      m_pmpiSidecarCheck->setChecked(true);
    }
  });

  m_buildProfileCombo = new QComboBox(rightPane);
  m_buildProfileCombo->setObjectName(QStringLiteral("launchConfigBuildProfileCombo"));
  m_buildProfileCombo->addItems(
      {QStringLiteral("Debug"), QStringLiteral("Release"), QStringLiteral("RelWithDebInfo")});
  form->addRow(tr("Build Profile:"), m_buildProfileCombo);

  m_envEditor = new EnvVarsEditorWidget(rightPane);
  form->addRow(tr("Environment Variables:"), m_envEditor);

  rightScroll->setWidget(rightPane);
  splitter->addWidget(leftPane);
  splitter->addWidget(rightScroll);
  splitter->setStretchFactor(0, 32);
  splitter->setStretchFactor(1, 68);
  rootLayout->addWidget(splitter, 1);

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  rootLayout->addWidget(buttons);

  auto& lcm = gridlock::core::LaunchConfigManager::instance();
  m_configs = lcm.loadForWorkspace(m_workspacePath);
  const QString activeId = lcm.activeConfigId(m_workspacePath);
  int activeRow = 0;
  for (int i = 0; i < m_configs.size(); ++i) {
    if (m_configs.at(i).id == activeId) {
      activeRow = i;
      break;
    }
  }
  refreshListLabels();
  if (!m_configs.isEmpty()) {
    m_configList->setCurrentRow(activeRow);
    m_selectedIndex = activeRow;
    loadCurrentSelectionToForm();
  }

  connect(m_configList, &QListWidget::currentRowChanged, this, [this](int row) {
    if (m_loadingForm) return;
    commitFormToSelected();
    m_selectedIndex = row;
    loadCurrentSelectionToForm();
  });
  connect(m_addBtn, &QPushButton::clicked, this, &LaunchConfigDialog::addNewConfiguration);
  connect(m_dupBtn, &QPushButton::clicked, this, &LaunchConfigDialog::duplicateSelectedConfiguration);
  connect(m_removeBtn, &QPushButton::clicked, this, &LaunchConfigDialog::removeSelectedConfiguration);
  connect(m_nameEdit, &QLineEdit::textChanged, this, [this](const QString& txt) {
    if (m_loadingForm || m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
    m_configs[m_selectedIndex].name = txt.trimmed().isEmpty() ? tr("Unnamed") : txt.trimmed();
    if (QListWidgetItem* item = m_configList->item(m_selectedIndex)) {
      item->setText(m_configs.at(m_selectedIndex).name);
    }
  });
  connect(m_targetBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString seed = m_workDirEdit->text().trimmed().isEmpty() ? m_workspacePath : m_workDirEdit->text().trimmed();
    const QString picked = FileDialogHelper::getOpenFileName(
        this, tr("Select Target Executable"), seed, tr("Executables (*);;All Files (*)"));
    if (!picked.isEmpty()) m_targetCombo->setCurrentText(picked);
  });
  connect(m_workDirBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString seed = m_workDirEdit->text().trimmed().isEmpty() ? m_workspacePath : m_workDirEdit->text().trimmed();
    const QString picked = FileDialogHelper::getExistingDirectory(this, tr("Select Working Directory"), seed);
    if (!picked.isEmpty()) m_workDirEdit->setText(picked);
  });
}

void LaunchConfigDialog::refreshListLabels() {
  const QSignalBlocker blocker(m_configList);
  m_configList->clear();
  for (const auto& c : m_configs) {
    m_configList->addItem(c.name);
  }
  m_removeBtn->setEnabled(m_configs.size() > 1);
}

void LaunchConfigDialog::loadCurrentSelectionToForm() {
  if (m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
  m_loadingForm = true;
  const auto& cfg = m_configs.at(m_selectedIndex);
  m_nameEdit->setText(cfg.name);
  m_targetCombo->setCurrentText(cfg.targetBinary);
  m_argsEdit->setText(cfg.programArgs);
  m_workDirEdit->setText(cfg.workingDirectory);
  m_ranksSpin->setValue((std::max)(1, cfg.mpiRanks));
  m_mpiArgsEdit->setText(cfg.mpiArgs);
  if (m_pmpiSidecarCheck) m_pmpiSidecarCheck->setChecked(cfg.enablePmpiQueueSidecar);
  if (m_pthreadTraceCheck) m_pthreadTraceCheck->setChecked(cfg.enablePthreadTracing);
  if (m_replayModeCombo) {
    const int rIdx = m_replayModeCombo->findData(cfg.mpiReplayMode.trimmed().toLower());
    m_replayModeCombo->setCurrentIndex(rIdx >= 0 ? rIdx : 0);
  }
  const int pIdx = m_buildProfileCombo->findText(cfg.buildProfile, Qt::MatchFixedString);
  m_buildProfileCombo->setCurrentIndex(pIdx >= 0 ? pIdx : 0);
  m_envEditor->setEnvironmentMap(cfg.environmentMap);
  m_loadingForm = false;
}

void LaunchConfigDialog::commitFormToSelected() {
  if (m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
  auto& cfg = m_configs[m_selectedIndex];
  const QString nm = m_nameEdit->text().trimmed();
  if (!nm.isEmpty()) cfg.name = nm;
  cfg.targetBinary = m_targetCombo->currentText().trimmed();
  cfg.programArgs = m_argsEdit->text().trimmed();
  cfg.workingDirectory = m_workDirEdit->text().trimmed();
  cfg.mpiRanks = m_ranksSpin->value();
  cfg.mpiArgs = m_mpiArgsEdit->text().trimmed();
  cfg.enablePmpiQueueSidecar = m_pmpiSidecarCheck ? m_pmpiSidecarCheck->isChecked() : false;
  cfg.enablePthreadTracing = m_pthreadTraceCheck ? m_pthreadTraceCheck->isChecked() : false;
  cfg.mpiReplayMode = m_replayModeCombo ? m_replayModeCombo->currentData().toString() : QStringLiteral("off");
  if (cfg.mpiReplayMode != QLatin1String("off")) {
    cfg.enablePmpiQueueSidecar = true;
  }
  cfg.buildProfile = m_buildProfileCombo->currentText();
  cfg.environmentMap = m_envEditor->environmentMap();
}

void LaunchConfigDialog::addNewConfiguration() {
  commitFormToSelected();
  auto hasId = [this](const QString& candidate) {
    for (const auto& existing : m_configs) {
      if (existing.id == candidate) return true;
    }
    return false;
  };
  int seq = static_cast<int>(m_configs.size()) + 1;
  QString uniqueId = QStringLiteral("config_%1").arg(seq);
  while (hasId(uniqueId)) {
    ++seq;
    uniqueId = QStringLiteral("config_%1").arg(seq);
  }
  gridlock::core::LaunchConfiguration cfg;
  cfg.id = uniqueId;
  cfg.name = tr("Configuration %1").arg(seq);
  cfg.workingDirectory = m_workspacePath;
  cfg.mpiRanks = 1;
  cfg.buildProfile = QStringLiteral("Debug");
  m_configs.append(std::move(cfg));
  refreshListLabels();
  m_selectedIndex = static_cast<int>(m_configs.size()) - 1;
  {
    const QSignalBlocker blocker(m_configList);
    m_configList->setCurrentRow(m_selectedIndex);
  }
  loadCurrentSelectionToForm();
}

void LaunchConfigDialog::duplicateSelectedConfiguration() {
  if (m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
  commitFormToSelected();
  auto hasId = [this](const QString& candidate) {
    for (const auto& existing : m_configs) {
      if (existing.id == candidate) return true;
    }
    return false;
  };
  auto copy = m_configs.at(m_selectedIndex);
  int seq = static_cast<int>(m_configs.size()) + 1;
  QString uniqueId = QStringLiteral("%1_copy_%2").arg(copy.id).arg(seq);
  while (hasId(uniqueId)) {
    ++seq;
    uniqueId = QStringLiteral("%1_copy_%2").arg(copy.id).arg(seq);
  }
  copy.id = uniqueId;
  copy.name = tr("%1 (Copy)").arg(copy.name);
  m_configs.append(std::move(copy));
  refreshListLabels();
  m_selectedIndex = static_cast<int>(m_configs.size()) - 1;
  {
    const QSignalBlocker blocker(m_configList);
    m_configList->setCurrentRow(m_selectedIndex);
  }
  loadCurrentSelectionToForm();
}

void LaunchConfigDialog::removeSelectedConfiguration() {
  if (m_configs.size() <= 1 || m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
  m_configs.removeAt(m_selectedIndex);
  const int nextIdx = (std::min)(m_selectedIndex, static_cast<int>(m_configs.size()) - 1);
  refreshListLabels();
  m_selectedIndex = nextIdx;
  {
    const QSignalBlocker blocker(m_configList);
    m_configList->setCurrentRow(m_selectedIndex);
  }
  loadCurrentSelectionToForm();
}

QString LaunchConfigDialog::activeConfigId() const {
  if (m_selectedIndex >= 0 && m_selectedIndex < m_configs.size()) {
    return m_configs.at(m_selectedIndex).id;
  }
  return m_configs.isEmpty() ? QString() : m_configs.first().id;
}

void LaunchConfigDialog::accept() {
  commitFormToSelected();
  const QString chosenId = activeConfigId();
  gridlock::core::LaunchConfigManager::instance().saveForWorkspace(m_workspacePath, m_configs, chosenId);
  QDialog::accept();
}

}  // namespace gridlock::ui
