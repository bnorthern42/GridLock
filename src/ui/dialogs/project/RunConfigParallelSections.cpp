/**
 * @file RunConfigParallelSections.cpp
 * @brief Implementation of contextual MPI, OpenMP, Pthreads, and preview panels for `LaunchConfigDialog`.
 */

#include "RunConfigParallelSections.hpp"

#include "../../../core/execution_control/BackendCapabilities.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "../../utils/FileDialogHelper.hpp"
#include "ProjectDialogStyle.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

namespace {

QToolButton* makeParallelToggle(const QString& title, const QString& objName, QWidget* parent) {
  auto* btn = new QToolButton(parent);
  btn->setObjectName(objName);
  btn->setAccessibleName(title);
  btn->setText(title);
  btn->setCheckable(true);
  btn->setChecked(true);
  btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  btn->setArrowType(Qt::DownArrow);
  btn->setAutoRaise(true);
  btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  return btn;
}

void bindToggle(QToolButton* toggle, QWidget* body) {
  body->setVisible(toggle->isChecked());
  QObject::connect(toggle, &QToolButton::toggled, body, [toggle, body](bool on) {
    toggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
    body->setVisible(on);
  });
}

void selectComboByData(QComboBox* combo, const QString& data, bool allowEditFallback = false) {
  if (!combo) return;
  const int idx = combo->findData(data);
  if (idx >= 0) {
    combo->setCurrentIndex(idx);
  } else if (allowEditFallback && combo->isEditable()) {
    combo->setCurrentText(data);
  } else {
    combo->setCurrentIndex(0);
  }
}

}  // namespace

RunConfigParallelSections::RunConfigParallelSections(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("launchConfigParallelSections"));
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(8);

  buildMpiSection(this);
  buildOpenMpSection(this);
  buildPthreadsSection(this);
  buildPreviewSection(this);

  root->addWidget(m_mpiGroup);
  root->addWidget(m_openMpGroup);
  root->addWidget(m_pthreadsGroup);
  root->addWidget(m_previewGroup);

  applyThemeStyle();
  setMode(core::ParallelRuntimeMode::None);
}

void RunConfigParallelSections::buildMpiSection(QWidget* parent) {
  m_mpiGroup = new QFrame(parent);
  m_mpiGroup->setObjectName(QStringLiteral("launchConfigMpiGroup"));
  m_mpiGroup->setFrameShape(QFrame::StyledPanel);
  auto* lay = new QVBoxLayout(m_mpiGroup);
  lay->setContentsMargins(8, 6, 8, 8);
  lay->setSpacing(4);

  m_mpiToggle = makeParallelToggle(tr("MPI Execution Settings"),
                                   QStringLiteral("launchConfigMpiToggle"), m_mpiGroup);
  lay->addWidget(m_mpiToggle);

  m_mpiBody = new QWidget(m_mpiGroup);
  auto* form = new QFormLayout(m_mpiBody);
  form->setContentsMargins(2, 4, 2, 2);
  form->setSpacing(6);

  m_mpiLauncherCombo = new QComboBox(m_mpiBody);
  m_mpiLauncherCombo->setObjectName(QStringLiteral("launchConfigMpiLauncherCombo"));
  m_mpiLauncherCombo->setAccessibleName(tr("MPI launcher executable"));
  m_mpiLauncherCombo->setEditable(true);
  m_mpiLauncherCombo->addItems({QStringLiteral("mpiexec"), QStringLiteral("mpirun"), QStringLiteral("srun")});

  m_mpiFamilyCombo = new QComboBox(m_mpiBody);
  m_mpiFamilyCombo->setObjectName(QStringLiteral("launchConfigMpiFamilyCombo"));
  m_mpiFamilyCombo->setAccessibleName(tr("MPI launcher family"));
  m_mpiFamilyCombo->addItem(tr("Auto-detect"), QStringLiteral("auto"));
  m_mpiFamilyCombo->addItem(tr("Open MPI"), QStringLiteral("openmpi"));
  m_mpiFamilyCombo->addItem(tr("MPICH / Intel MPI"), QStringLiteral("mpich"));
  m_mpiFamilyCombo->addItem(tr("Slurm (srun)"), QStringLiteral("slurm"));
  m_mpiFamilyCombo->addItem(tr("Custom"), QStringLiteral("custom"));

  auto* launchRow = new QHBoxLayout();
  launchRow->setSpacing(6);
  launchRow->addWidget(m_mpiLauncherCombo, 1);
  launchRow->addWidget(new QLabel(tr("Family:"), m_mpiBody));
  launchRow->addWidget(m_mpiFamilyCombo, 1);
  form->addRow(tr("Launcher:"), launchRow);

  m_mpiRanksSpin = new QSpinBox(m_mpiBody);
  m_mpiRanksSpin->setObjectName(QStringLiteral("launchConfigParallelRanksSpin"));
  m_mpiRanksSpin->setAccessibleName(tr("MPI rank count"));
  m_mpiRanksSpin->setRange(1, core::mpi::kMaxMpiRanks);
  auto* rankRow = new QHBoxLayout();
  rankRow->setSpacing(4);
  rankRow->addWidget(m_mpiRanksSpin);
  for (int preset : {2, 4, 8, 16}) {
    auto* btn = new QPushButton(QString::number(preset), m_mpiBody);
    btn->setObjectName(QStringLiteral("launchConfigMpiPreset%1Btn").arg(preset));
    btn->setAccessibleName(tr("Set %1 MPI ranks").arg(preset));
    configureFontScaledCompactButton(btn, 14, 30);
    connect(btn, &QPushButton::clicked, this, [this, preset]() { m_mpiRanksSpin->setValue(preset); });
    rankRow->addWidget(btn);
  }
  rankRow->addStretch(1);
  form->addRow(tr("Ranks (-np):"), rankRow);

  m_mpiHostfileEdit = new QLineEdit(m_mpiBody);
  m_mpiHostfileEdit->setObjectName(QStringLiteral("launchConfigMpiHostfileEdit"));
  m_mpiHostfileEdit->setAccessibleName(tr("MPI hostfile path"));
  m_mpiHostfileEdit->setPlaceholderText(tr("Optional hostfile / machinefile path"));
  auto* hfBrowse = new QPushButton(tr("Browse..."), m_mpiBody);
  hfBrowse->setObjectName(QStringLiteral("launchConfigMpiHostfileBrowseBtn"));
  hfBrowse->setAccessibleName(tr("Browse MPI Hostfile"));
  auto* hfRow = new QHBoxLayout();
  hfRow->setSpacing(6);
  hfRow->addWidget(m_mpiHostfileEdit, 1);
  hfRow->addWidget(hfBrowse);
  form->addRow(tr("Hostfile:"), hfRow);

  m_mpiRankfileEdit = new QLineEdit(m_mpiBody);
  m_mpiRankfileEdit->setObjectName(QStringLiteral("launchConfigMpiRankfileEdit"));
  m_mpiRankfileEdit->setAccessibleName(tr("MPI rankfile path"));
  m_mpiRankfileEdit->setPlaceholderText(tr("Optional Open MPI --rankfile path"));
  auto* rfBrowse = new QPushButton(tr("Browse..."), m_mpiBody);
  rfBrowse->setObjectName(QStringLiteral("launchConfigMpiRankfileBrowseBtn"));
  rfBrowse->setAccessibleName(tr("Browse MPI Rankfile"));
  auto* rfRow = new QHBoxLayout();
  rfRow->setSpacing(6);
  rfRow->addWidget(m_mpiRankfileEdit, 1);
  rfRow->addWidget(rfBrowse);
  form->addRow(tr("Rankfile:"), rfRow);

  m_mpiBindCoreCheck = new QCheckBox(tr("Bind to core"), m_mpiBody);
  m_mpiBindCoreCheck->setObjectName(QStringLiteral("launchConfigMpiBindCoreCheck"));
  m_mpiBindCoreCheck->setAccessibleName(tr("Bind MPI Ranks to Core"));
  m_mpiMapNodeCheck = new QCheckBox(tr("Map by node"), m_mpiBody);
  m_mpiMapNodeCheck->setObjectName(QStringLiteral("launchConfigMpiMapNodeCheck"));
  m_mpiMapNodeCheck->setAccessibleName(tr("Map MPI Ranks by Node"));
  m_mpiOversubscribeCheck = new QCheckBox(tr("Oversubscribe"), m_mpiBody);
  m_mpiOversubscribeCheck->setObjectName(QStringLiteral("launchConfigMpiOversubscribeCheck"));
  m_mpiOversubscribeCheck->setAccessibleName(tr("Allow MPI Oversubscription"));
  m_mpiReportBindingsCheck = new QCheckBox(tr("Report bindings"), m_mpiBody);
  m_mpiReportBindingsCheck->setObjectName(QStringLiteral("launchConfigMpiReportBindingsCheck"));
  m_mpiReportBindingsCheck->setAccessibleName(tr("Report MPI Core Bindings"));
  m_mpiTagOutputCheck = new QCheckBox(tr("Tag output"), m_mpiBody);
  m_mpiTagOutputCheck->setObjectName(QStringLiteral("launchConfigMpiTagOutputCheck"));
  m_mpiTagOutputCheck->setAccessibleName(tr("Tag MPI Output With Rank"));

  auto* flagsRow1 = new QHBoxLayout();
  flagsRow1->setSpacing(10);
  flagsRow1->addWidget(m_mpiBindCoreCheck);
  flagsRow1->addWidget(m_mpiMapNodeCheck);
  flagsRow1->addWidget(m_mpiOversubscribeCheck);
  flagsRow1->addStretch(1);
  form->addRow(tr("Binding / Map:"), flagsRow1);

  auto* flagsRow2 = new QHBoxLayout();
  flagsRow2->setSpacing(10);
  flagsRow2->addWidget(m_mpiReportBindingsCheck);
  flagsRow2->addWidget(m_mpiTagOutputCheck);
  flagsRow2->addStretch(1);
  form->addRow(tr("Diagnostics:"), flagsRow2);

  m_mpiExtraArgsEdit = new QLineEdit(m_mpiBody);
  m_mpiExtraArgsEdit->setObjectName(QStringLiteral("launchConfigParallelMpiArgsEdit"));
  m_mpiExtraArgsEdit->setAccessibleName(tr("Extra MPI launcher flags"));
  m_mpiExtraArgsEdit->setPlaceholderText(tr("e.g., --mca btl_base_warn_component_unused 0"));
  form->addRow(tr("Extra MPI Flags:"), m_mpiExtraArgsEdit);

  lay->addWidget(m_mpiBody);
  bindToggle(m_mpiToggle, m_mpiBody);

  connect(hfBrowse, &QPushButton::clicked, this, [this]() {
    const QString picked = FileDialogHelper::getOpenFileName(
        this, tr("Select MPI Hostfile"), QString(), tr("All Files (*)"));
    if (!picked.isEmpty()) m_mpiHostfileEdit->setText(picked);
  });
  connect(rfBrowse, &QPushButton::clicked, this, [this]() {
    const QString picked = FileDialogHelper::getOpenFileName(
        this, tr("Select MPI Rankfile"), QString(), tr("All Files (*)"));
    if (!picked.isEmpty()) m_mpiRankfileEdit->setText(picked);
  });

  auto emitChanged = [this]() {
    if (!m_loading) emit settingsChanged();
  };
  connect(m_mpiLauncherCombo, &QComboBox::currentTextChanged, this, emitChanged);
  connect(m_mpiFamilyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, emitChanged);
  connect(m_mpiRanksSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
    if (m_loading) return;
    emit ranksChanged(val);
    emit settingsChanged();
  });
  connect(m_mpiHostfileEdit, &QLineEdit::textChanged, this, emitChanged);
  connect(m_mpiRankfileEdit, &QLineEdit::textChanged, this, emitChanged);
  connect(m_mpiBindCoreCheck, &QCheckBox::toggled, this, emitChanged);
  connect(m_mpiMapNodeCheck, &QCheckBox::toggled, this, emitChanged);
  connect(m_mpiOversubscribeCheck, &QCheckBox::toggled, this, emitChanged);
  connect(m_mpiReportBindingsCheck, &QCheckBox::toggled, this, emitChanged);
  connect(m_mpiTagOutputCheck, &QCheckBox::toggled, this, emitChanged);
  connect(m_mpiExtraArgsEdit, &QLineEdit::textChanged, this, [this](const QString& txt) {
    if (m_loading) return;
    emit mpiArgsChanged(txt);
    emit settingsChanged();
  });
}

void RunConfigParallelSections::buildOpenMpSection(QWidget* parent) {
  m_openMpGroup = new QFrame(parent);
  m_openMpGroup->setObjectName(QStringLiteral("launchConfigOpenMpGroup"));
  m_openMpGroup->setFrameShape(QFrame::StyledPanel);
  auto* lay = new QVBoxLayout(m_openMpGroup);
  lay->setContentsMargins(8, 6, 8, 8);
  lay->setSpacing(4);

  m_openMpToggle = makeParallelToggle(tr("OpenMP Runtime Settings"),
                                      QStringLiteral("launchConfigOpenMpToggle"), m_openMpGroup);
  lay->addWidget(m_openMpToggle);

  m_openMpBody = new QWidget(m_openMpGroup);
  auto* form = new QFormLayout(m_openMpBody);
  form->setContentsMargins(2, 4, 2, 2);
  form->setSpacing(6);

  m_ompThreadsSpin = new QSpinBox(m_openMpBody);
  m_ompThreadsSpin->setObjectName(QStringLiteral("launchConfigOmpThreadsSpin"));
  m_ompThreadsSpin->setAccessibleName(tr("OpenMP thread count (OMP_NUM_THREADS)"));
  m_ompThreadsSpin->setRange(0, 1024);
  m_ompThreadsSpin->setSpecialValueText(tr("Default (unset)"));

  auto* threadRow = new QHBoxLayout();
  threadRow->setSpacing(4);
  threadRow->addWidget(m_ompThreadsSpin);
  for (int preset : {0, 2, 4, 8}) {
    auto* btn = new QPushButton(preset == 0 ? tr("Auto") : QString::number(preset), m_openMpBody);
    btn->setObjectName(preset == 0 ? QStringLiteral("launchConfigOmpPresetAutoBtn")
                                   : QStringLiteral("launchConfigOmpPreset%1Btn").arg(preset));
    btn->setAccessibleName(preset == 0 ? tr("Use automatic OpenMP thread count")
                                       : tr("Set %1 OpenMP threads").arg(preset));
    configureFontScaledCompactButton(btn, 14, 30);
    connect(btn, &QPushButton::clicked, this, [this, preset]() { m_ompThreadsSpin->setValue(preset); });
    threadRow->addWidget(btn);
  }
  threadRow->addStretch(1);
  form->addRow(tr("OMP_NUM_THREADS:"), threadRow);

  m_ompProcBindCombo = new QComboBox(m_openMpBody);
  m_ompProcBindCombo->setObjectName(QStringLiteral("launchConfigOmpProcBindCombo"));
  m_ompProcBindCombo->setAccessibleName(tr("OMP_PROC_BIND policy"));
  m_ompProcBindCombo->addItem(tr("Default (unset)"), QString());
  for (const char* v : {"false", "true", "primary", "master", "close", "spread"}) {
    m_ompProcBindCombo->addItem(QString::fromLatin1(v), QString::fromLatin1(v));
  }

  m_ompPlacesCombo = new QComboBox(m_openMpBody);
  m_ompPlacesCombo->setObjectName(QStringLiteral("launchConfigOmpPlacesCombo"));
  m_ompPlacesCombo->setAccessibleName(tr("OMP_PLACES setting"));
  m_ompPlacesCombo->setEditable(true);
  m_ompPlacesCombo->addItem(tr("Default (unset)"), QString());
  for (const char* v : {"threads", "cores", "sockets"}) {
    m_ompPlacesCombo->addItem(QString::fromLatin1(v), QString::fromLatin1(v));
  }

  auto* bindRow = new QHBoxLayout();
  bindRow->setSpacing(6);
  bindRow->addWidget(m_ompProcBindCombo, 1);
  bindRow->addWidget(new QLabel(tr("OMP_PLACES:"), m_openMpBody));
  bindRow->addWidget(m_ompPlacesCombo, 1);
  form->addRow(tr("OMP_PROC_BIND:"), bindRow);

  m_ompScheduleEdit = new QLineEdit(m_openMpBody);
  m_ompScheduleEdit->setObjectName(QStringLiteral("launchConfigOmpScheduleEdit"));
  m_ompScheduleEdit->setAccessibleName(tr("OMP_SCHEDULE"));
  m_ompScheduleEdit->setPlaceholderText(tr("e.g., static, dynamic,16, guided"));

  m_ompWaitPolicyCombo = new QComboBox(m_openMpBody);
  m_ompWaitPolicyCombo->setObjectName(QStringLiteral("launchConfigOmpWaitPolicyCombo"));
  m_ompWaitPolicyCombo->setAccessibleName(tr("OMP_WAIT_POLICY"));
  m_ompWaitPolicyCombo->addItem(tr("Default (unset)"), QString());
  m_ompWaitPolicyCombo->addItem(QStringLiteral("ACTIVE"), QStringLiteral("ACTIVE"));
  m_ompWaitPolicyCombo->addItem(QStringLiteral("PASSIVE"), QStringLiteral("PASSIVE"));

  auto* schedRow = new QHBoxLayout();
  schedRow->setSpacing(6);
  schedRow->addWidget(m_ompScheduleEdit, 1);
  schedRow->addWidget(new QLabel(tr("Wait Policy:"), m_openMpBody));
  schedRow->addWidget(m_ompWaitPolicyCombo, 1);
  form->addRow(tr("OMP_SCHEDULE:"), schedRow);

  m_ompStackSizeEdit = new QLineEdit(m_openMpBody);
  m_ompStackSizeEdit->setObjectName(QStringLiteral("launchConfigOmpStackSizeEdit"));
  m_ompStackSizeEdit->setAccessibleName(tr("OMP_STACKSIZE"));
  m_ompStackSizeEdit->setPlaceholderText(tr("e.g., 8M"));

  m_ompDynamicCombo = new QComboBox(m_openMpBody);
  m_ompDynamicCombo->setObjectName(QStringLiteral("launchConfigOmpDynamicCombo"));
  m_ompDynamicCombo->setAccessibleName(tr("OMP_DYNAMIC"));
  m_ompDynamicCombo->addItem(tr("Default (unset)"), QString());
  m_ompDynamicCombo->addItem(QStringLiteral("true"), QStringLiteral("true"));
  m_ompDynamicCombo->addItem(QStringLiteral("false"), QStringLiteral("false"));

  auto* stackRow = new QHBoxLayout();
  stackRow->setSpacing(6);
  stackRow->addWidget(m_ompStackSizeEdit, 1);
  stackRow->addWidget(new QLabel(tr("OMP_DYNAMIC:"), m_openMpBody));
  stackRow->addWidget(m_ompDynamicCombo, 1);
  form->addRow(tr("OMP_STACKSIZE:"), stackRow);

  m_ompDisplayEnvCombo = new QComboBox(m_openMpBody);
  m_ompDisplayEnvCombo->setObjectName(QStringLiteral("launchConfigOmpDisplayEnvCombo"));
  m_ompDisplayEnvCombo->setAccessibleName(tr("OMP_DISPLAY_ENV"));
  m_ompDisplayEnvCombo->addItem(tr("Default (unset)"), QString());
  m_ompDisplayEnvCombo->addItem(QStringLiteral("TRUE"), QStringLiteral("TRUE"));
  m_ompDisplayEnvCombo->addItem(QStringLiteral("VERBOSE"), QStringLiteral("VERBOSE"));
  m_ompDisplayEnvCombo->addItem(QStringLiteral("FALSE"), QStringLiteral("FALSE"));

  m_ompDisplayAffinityCheck = new QCheckBox(tr("OMP_DISPLAY_AFFINITY=TRUE"), m_openMpBody);
  m_ompDisplayAffinityCheck->setObjectName(QStringLiteral("launchConfigOmpDisplayAffinityCheck"));
  m_ompDisplayAffinityCheck->setAccessibleName(tr("Display OpenMP Thread Affinity"));

  auto* dispRow = new QHBoxLayout();
  dispRow->setSpacing(8);
  dispRow->addWidget(m_ompDisplayEnvCombo, 1);
  dispRow->addWidget(m_ompDisplayAffinityCheck);
  form->addRow(tr("OMP_DISPLAY_ENV:"), dispRow);

  m_gompAffinityEdit = new QLineEdit(m_openMpBody);
  m_gompAffinityEdit->setObjectName(QStringLiteral("launchConfigGompAffinityEdit"));
  m_gompAffinityEdit->setAccessibleName(tr("Optional GOMP_CPU_AFFINITY override"));
  m_gompAffinityEdit->setPlaceholderText(tr("Optional GOMP_CPU_AFFINITY (empty = unset)"));
  m_kmpAffinityEdit = new QLineEdit(m_openMpBody);
  m_kmpAffinityEdit->setObjectName(QStringLiteral("launchConfigKmpAffinityEdit"));
  m_kmpAffinityEdit->setAccessibleName(tr("Optional KMP_AFFINITY override"));
  m_kmpAffinityEdit->setPlaceholderText(tr("Optional KMP_AFFINITY (empty = unset)"));

  auto* vendorRow = new QHBoxLayout();
  vendorRow->setSpacing(6);
  vendorRow->addWidget(m_gompAffinityEdit, 1);
  vendorRow->addWidget(m_kmpAffinityEdit, 1);
  form->addRow(tr("Vendor Affinity:"), vendorRow);

  lay->addWidget(m_openMpBody);
  bindToggle(m_openMpToggle, m_openMpBody);

  auto emitChanged = [this]() {
    if (!m_loading) emit settingsChanged();
  };
  connect(m_ompThreadsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, emitChanged);
  connect(m_ompProcBindCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, emitChanged);
  connect(m_ompPlacesCombo, &QComboBox::currentTextChanged, this, emitChanged);
  connect(m_ompScheduleEdit, &QLineEdit::textChanged, this, emitChanged);
  connect(m_ompWaitPolicyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, emitChanged);
  connect(m_ompStackSizeEdit, &QLineEdit::textChanged, this, emitChanged);
  connect(m_ompDynamicCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, emitChanged);
  connect(m_ompDisplayEnvCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, emitChanged);
  connect(m_ompDisplayAffinityCheck, &QCheckBox::toggled, this, emitChanged);
  connect(m_gompAffinityEdit, &QLineEdit::textChanged, this, emitChanged);
  connect(m_kmpAffinityEdit, &QLineEdit::textChanged, this, emitChanged);
}

void RunConfigParallelSections::buildPthreadsSection(QWidget* parent) {
  m_pthreadsGroup = new QFrame(parent);
  m_pthreadsGroup->setObjectName(QStringLiteral("launchConfigPthreadsGroup"));
  m_pthreadsGroup->setFrameShape(QFrame::StyledPanel);
  auto* lay = new QVBoxLayout(m_pthreadsGroup);
  lay->setContentsMargins(8, 6, 8, 8);
  lay->setSpacing(4);

  m_pthreadsToggle = makeParallelToggle(tr("Threading / Pthreads Settings"),
                                        QStringLiteral("launchConfigPthreadsToggle"), m_pthreadsGroup);
  lay->addWidget(m_pthreadsToggle);

  m_pthreadsBody = new QWidget(m_pthreadsGroup);
  auto* form = new QFormLayout(m_pthreadsBody);
  form->setContentsMargins(2, 4, 2, 2);
  form->setSpacing(6);

  m_pthreadsNoteLabel = new QLabel(
      tr("POSIX threads has no standard PTHREAD_NUM_THREADS environment variable. "
         "Control thread count and CPU affinity via Program Arguments or application code."),
      m_pthreadsBody);
  m_pthreadsNoteLabel->setObjectName(QStringLiteral("launchConfigPthreadsNoteLabel"));
  m_pthreadsNoteLabel->setWordWrap(true);
  form->addRow(m_pthreadsNoteLabel);

  m_pthreadsSchedLockCombo = new QComboBox(m_pthreadsBody);
  m_pthreadsSchedLockCombo->setObjectName(QStringLiteral("launchConfigPthreadsSchedulerLockCombo"));
  m_pthreadsSchedLockCombo->setAccessibleName(tr("Debugger scheduler-locking mode"));
  m_pthreadsSchedLockCombo->addItem(tr("Off (all threads run)"), QStringLiteral("off"));
  m_pthreadsSchedLockCombo->addItem(tr("Step (lock other threads while stepping)"), QStringLiteral("step"));
  m_pthreadsSchedLockCombo->addItem(tr("On (lock other threads)"), QStringLiteral("on"));
  m_pthreadsSchedLockCombo->addItem(tr("Replay"), QStringLiteral("replay"));

  m_pthreadsSchedLockHint = new QLabel(m_pthreadsBody);
  m_pthreadsSchedLockHint->setObjectName(QStringLiteral("launchConfigPthreadsSchedulerLockHintLabel"));
  m_pthreadsSchedLockHint->setWordWrap(true);
  auto* slRow = new QHBoxLayout();
  slRow->setSpacing(6);
  slRow->addWidget(m_pthreadsSchedLockCombo, 1);
  slRow->addWidget(m_pthreadsSchedLockHint, 1);
  form->addRow(tr("Scheduler Locking:"), slRow);

  m_pthreadsTsanEdit = new QLineEdit(m_pthreadsBody);
  m_pthreadsTsanEdit->setObjectName(QStringLiteral("launchConfigPthreadsTsanEdit"));
  m_pthreadsTsanEdit->setAccessibleName(tr("TSAN_OPTIONS"));
  m_pthreadsTsanEdit->setPlaceholderText(tr("Optional TSAN_OPTIONS (e.g., halt_on_error=1)"));
  form->addRow(tr("TSAN_OPTIONS:"), m_pthreadsTsanEdit);

  m_pthreadsAsanEdit = new QLineEdit(m_pthreadsBody);
  m_pthreadsAsanEdit->setObjectName(QStringLiteral("launchConfigPthreadsAsanEdit"));
  m_pthreadsAsanEdit->setAccessibleName(tr("ASAN_OPTIONS"));
  m_pthreadsAsanEdit->setPlaceholderText(tr("Optional ASAN_OPTIONS (e.g., detect_leaks=1)"));
  form->addRow(tr("ASAN_OPTIONS:"), m_pthreadsAsanEdit);

  m_pthreadsMallocArenaEdit = new QLineEdit(m_pthreadsBody);
  m_pthreadsMallocArenaEdit->setObjectName(QStringLiteral("launchConfigPthreadsMallocArenaEdit"));
  m_pthreadsMallocArenaEdit->setAccessibleName(tr("MALLOC_ARENA_MAX"));
  m_pthreadsMallocArenaEdit->setPlaceholderText(tr("Optional MALLOC_ARENA_MAX (e.g., 2 or 4)"));
  form->addRow(tr("MALLOC_ARENA_MAX:"), m_pthreadsMallocArenaEdit);

  lay->addWidget(m_pthreadsBody);
  bindToggle(m_pthreadsToggle, m_pthreadsBody);
  refreshSchedulerLockingAvailability();

  auto emitChanged = [this]() {
    if (!m_loading) emit settingsChanged();
  };
  connect(m_pthreadsSchedLockCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, emitChanged);
  connect(m_pthreadsTsanEdit, &QLineEdit::textChanged, this, emitChanged);
  connect(m_pthreadsAsanEdit, &QLineEdit::textChanged, this, emitChanged);
  connect(m_pthreadsMallocArenaEdit, &QLineEdit::textChanged, this, emitChanged);
}

void RunConfigParallelSections::buildPreviewSection(QWidget* parent) {
  m_previewGroup = new QFrame(parent);
  m_previewGroup->setObjectName(QStringLiteral("launchConfigParallelPreviewGroup"));
  m_previewGroup->setFrameShape(QFrame::StyledPanel);
  auto* lay = new QVBoxLayout(m_previewGroup);
  lay->setContentsMargins(8, 6, 8, 8);
  lay->setSpacing(4);

  auto* hdrRow = new QHBoxLayout();
  hdrRow->setContentsMargins(0, 0, 0, 0);
  hdrRow->setSpacing(6);
  auto* title = new QLabel(tr("Command & Runtime Env Preview"), m_previewGroup);
  title->setStyleSheet(QStringLiteral("font-weight: 600;"));
  m_resetDefaultsBtn = new QPushButton(tr("Reset to Template Defaults"), m_previewGroup);
  m_resetDefaultsBtn->setObjectName(QStringLiteral("launchConfigParallelResetBtn"));
  m_resetDefaultsBtn->setAccessibleName(tr("Reset parallel settings to template defaults"));
  m_resetDefaultsBtn->setToolTip(
      tr("Restore only MPI, OpenMP, and Pthreads settings to this template's defaults "
         "without modifying Name, Target, Build Settings, or custom Environment Variables."));
  m_resetDefaultsBtn->setAutoDefault(false);
  connect(m_resetDefaultsBtn, &QPushButton::clicked, this,
          &RunConfigParallelSections::resetToTemplateDefaults);
  hdrRow->addWidget(title, 1);
  hdrRow->addWidget(m_resetDefaultsBtn);
  lay->addLayout(hdrRow);

  m_previewEdit = new QPlainTextEdit(m_previewGroup);
  m_previewEdit->setObjectName(QStringLiteral("launchConfigParallelPreviewEdit"));
  m_previewEdit->setAccessibleName(tr("Launch command and runtime environment preview"));
  m_previewEdit->setReadOnly(true);
  m_previewEdit->setFrameShape(QFrame::StyledPanel);
  m_previewEdit->setMaximumHeight(68);
  lay->addWidget(m_previewEdit);

  m_oversubHintLabel = new QLabel(m_previewGroup);
  m_oversubHintLabel->setObjectName(QStringLiteral("launchConfigOversubscriptionHintLabel"));
  m_oversubHintLabel->setWordWrap(true);
  m_oversubHintLabel->setVisible(false);
  lay->addWidget(m_oversubHintLabel);
}

void RunConfigParallelSections::refreshSchedulerLockingAvailability() {
  if (!m_pthreadsSchedLockCombo || !m_pthreadsSchedLockHint) return;
  const QString engine = core::ConfigManager::instance().debuggerEngine().trimmed().toLower();
  const auto kind = (engine.contains(QLatin1String("dap")) || engine.contains(QLatin1String("lldb")))
                        ? core::execution::DebuggerBackendKind::LldbDap
                        : core::execution::DebuggerBackendKind::GdbMi3;
  const auto caps = core::execution::BackendCapabilities::query(kind);
  m_pthreadsSchedLockCombo->setEnabled(caps.schedulerLocking);
  m_pthreadsSchedLockHint->setText(
      caps.schedulerLocking
          ? tr("Applied via GDB set scheduler-locking on debug launch.")
          : tr("GDB only (not supported by active LLDB-DAP backend)."));
}

void RunConfigParallelSections::applyThemeStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QString toggleCss = QStringLiteral(
      "QToolButton { font-weight: 600; text-align: left; padding: 5px 8px; "
      "background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; } "
      "QToolButton:focus { border: 1.5px solid %4; outline: none; }")
                                .arg(pal.surfaceHex, pal.textHex, pal.borderHex, pal.accentHex);
  for (QToolButton* btn : {m_mpiToggle, m_openMpToggle, m_pthreadsToggle}) {
    if (btn) btn->setStyleSheet(toggleCss);
  }
  if (m_pthreadsNoteLabel) {
    m_pthreadsNoteLabel->setStyleSheet(QStringLiteral("color: %1;").arg(pal.mutedTextHex));
  }
  if (m_pthreadsSchedLockHint) {
    m_pthreadsSchedLockHint->setStyleSheet(QStringLiteral("color: %1;").arg(pal.mutedTextHex));
  }
  if (m_oversubHintLabel) {
    m_oversubHintLabel->setStyleSheet(
        QStringLiteral("color: %1; font-weight: 600;").arg(pal.warningHex));
  }
  if (m_previewEdit) {
    m_previewEdit->setStyleSheet(
        QStringLiteral(
            "QPlainTextEdit#launchConfigParallelPreviewEdit { "
            "background-color: %1; color: %2; border: 1px solid %3; "
            "border-radius: 3px; padding: 4px 6px; font-family: %4; }")
            .arg(pal.inputHex, pal.textHex, pal.borderHex, core::ThemeManager::codeFontCssStack()));
  }
}

void RunConfigParallelSections::setMode(core::ParallelRuntimeMode mode) {
  m_mode = mode;
  const bool showMpi = core::LaunchConfigParallel::hasMpiSection(mode);
  const bool showOmp = core::LaunchConfigParallel::hasOpenMpSection(mode);
  const bool showPt = core::LaunchConfigParallel::hasPthreadsSection(mode);
  const bool showAny = showMpi || showOmp || showPt;

  if (m_mpiGroup) m_mpiGroup->setVisible(showMpi);
  if (m_openMpGroup) m_openMpGroup->setVisible(showOmp);
  if (m_pthreadsGroup) {
    m_pthreadsGroup->setVisible(showPt);
    if (showPt) refreshSchedulerLockingAvailability();
  }
  if (m_previewGroup) m_previewGroup->setVisible(showAny);
  setVisible(showAny);
}

void RunConfigParallelSections::setRanksMirrored(int ranks) {
  if (!m_mpiRanksSpin) return;
  const QSignalBlocker b(m_mpiRanksSpin);
  m_mpiRanksSpin->setValue((std::max)(1, ranks));
}

void RunConfigParallelSections::setMpiArgsMirrored(const QString& args) {
  if (!m_mpiExtraArgsEdit) return;
  const QSignalBlocker b(m_mpiExtraArgsEdit);
  m_mpiExtraArgsEdit->setText(args);
}

void RunConfigParallelSections::loadFromConfig(const core::LaunchConfiguration& cfg) {
  m_loading = true;
  setMode(cfg.parallel.mode);

  const auto& mpi = cfg.parallel.mpi;
  m_mpiLauncherCombo->setCurrentText(
      mpi.launcherExecutable.trimmed().isEmpty() ? QStringLiteral("mpiexec")
                                                 : mpi.launcherExecutable.trimmed());
  selectComboByData(m_mpiFamilyCombo, mpi.launcherFamily);
  m_mpiRanksSpin->setValue((std::max)(1, cfg.mpiRanks));
  m_mpiHostfileEdit->setText(mpi.hostfile);
  m_mpiRankfileEdit->setText(mpi.rankfile);
  m_mpiBindCoreCheck->setChecked(mpi.bindToCore);
  m_mpiMapNodeCheck->setChecked(mpi.mapByNode);
  m_mpiOversubscribeCheck->setChecked(mpi.oversubscribe);
  m_mpiReportBindingsCheck->setChecked(mpi.reportBindings);
  m_mpiTagOutputCheck->setChecked(mpi.tagOutput);
  m_mpiExtraArgsEdit->setText(cfg.mpiArgs);

  const auto& omp = cfg.parallel.openmp;
  m_ompThreadsSpin->setValue((std::max)(0, omp.numThreads));
  selectComboByData(m_ompProcBindCombo, omp.procBind);
  if (omp.places.trimmed().isEmpty()) {
    m_ompPlacesCombo->setCurrentIndex(0);
  } else {
    selectComboByData(m_ompPlacesCombo, omp.places.trimmed(), true);
  }
  m_ompScheduleEdit->setText(omp.schedule);
  selectComboByData(m_ompWaitPolicyCombo, omp.waitPolicy);
  m_ompStackSizeEdit->setText(omp.stackSize);
  selectComboByData(m_ompDynamicCombo, omp.dynamicTeams);
  selectComboByData(m_ompDisplayEnvCombo, omp.displayEnv);
  m_ompDisplayAffinityCheck->setChecked(omp.displayAffinity);
  m_gompAffinityEdit->setText(omp.gompCpuAffinity);
  m_kmpAffinityEdit->setText(omp.kmpAffinity);

  const auto& pt = cfg.parallel.pthreads;
  selectComboByData(m_pthreadsSchedLockCombo,
                    core::LaunchConfigParallel::sanitizeSchedulerLocking(pt.schedulerLocking));
  m_pthreadsTsanEdit->setText(pt.tsanOptions);
  m_pthreadsAsanEdit->setText(pt.asanOptions);
  m_pthreadsMallocArenaEdit->setText(pt.mallocArenaMax);
  refreshSchedulerLockingAvailability();

  m_loading = false;
  updatePreview(cfg);
}

void RunConfigParallelSections::applyToConfig(core::LaunchConfiguration& cfg) const {
  cfg.parallel.mode = m_mode;

  if (core::LaunchConfigParallel::hasMpiSection(m_mode)) {
    cfg.mpiRanks = (std::max)(1, m_mpiRanksSpin->value());
    cfg.mpiArgs = m_mpiExtraArgsEdit->text().trimmed();
    cfg.parallel.mpi.launcherExecutable = m_mpiLauncherCombo->currentText().trimmed();
    cfg.parallel.mpi.launcherFamily = m_mpiFamilyCombo->currentData().toString();
    cfg.parallel.mpi.hostfile = m_mpiHostfileEdit->text().trimmed();
    cfg.parallel.mpi.rankfile = m_mpiRankfileEdit->text().trimmed();
    cfg.parallel.mpi.bindToCore = m_mpiBindCoreCheck->isChecked();
    cfg.parallel.mpi.mapByNode = m_mpiMapNodeCheck->isChecked();
    cfg.parallel.mpi.oversubscribe = m_mpiOversubscribeCheck->isChecked();
    cfg.parallel.mpi.reportBindings = m_mpiReportBindingsCheck->isChecked();
    cfg.parallel.mpi.tagOutput = m_mpiTagOutputCheck->isChecked();
  }

  if (core::LaunchConfigParallel::hasOpenMpSection(m_mode)) {
    cfg.parallel.openmp.numThreads = m_ompThreadsSpin->value();
    cfg.parallel.openmp.procBind = m_ompProcBindCombo->currentData().toString();
    const QString placesData = m_ompPlacesCombo->currentData().toString();
    const QString placesText = m_ompPlacesCombo->currentText().trimmed();
    cfg.parallel.openmp.places = (m_ompPlacesCombo->currentIndex() == 0 && placesData.isEmpty() &&
                                  placesText == tr("Default (unset)"))
                                     ? QString()
                                     : placesText;
    cfg.parallel.openmp.schedule = m_ompScheduleEdit->text().trimmed();
    cfg.parallel.openmp.waitPolicy = m_ompWaitPolicyCombo->currentData().toString();
    cfg.parallel.openmp.stackSize = m_ompStackSizeEdit->text().trimmed();
    cfg.parallel.openmp.dynamicTeams = m_ompDynamicCombo->currentData().toString();
    cfg.parallel.openmp.displayEnv = m_ompDisplayEnvCombo->currentData().toString();
    cfg.parallel.openmp.displayAffinity = m_ompDisplayAffinityCheck->isChecked();
    cfg.parallel.openmp.gompCpuAffinity = m_gompAffinityEdit->text().trimmed();
    cfg.parallel.openmp.kmpAffinity = m_kmpAffinityEdit->text().trimmed();
  }

  if (core::LaunchConfigParallel::hasPthreadsSection(m_mode)) {
    cfg.parallel.pthreads.schedulerLocking = core::LaunchConfigParallel::sanitizeSchedulerLocking(
        m_pthreadsSchedLockCombo->currentData().toString());
    cfg.parallel.pthreads.tsanOptions = m_pthreadsTsanEdit->text().trimmed();
    cfg.parallel.pthreads.asanOptions = m_pthreadsAsanEdit->text().trimmed();
    cfg.parallel.pthreads.mallocArenaMax = m_pthreadsMallocArenaEdit->text().trimmed();
  }
}

void RunConfigParallelSections::resetToTemplateDefaults() {
  if (m_mode == core::ParallelRuntimeMode::None) return;
  core::LaunchConfiguration defaultsCfg;
  core::LaunchConfigParallel::applyTemplateDefaults(defaultsCfg, m_mode);
  loadFromConfig(defaultsCfg);
  emit ranksChanged(defaultsCfg.mpiRanks);
  emit mpiArgsChanged(defaultsCfg.mpiArgs);
  emit settingsChanged();
}

void RunConfigParallelSections::updatePreview(const core::LaunchConfiguration& snapshot) {
  if (!m_previewEdit || !m_oversubHintLabel) return;
  QString oversubHint;
  const QString preview =
      core::LaunchConfigParallel::buildCommandAndEnvPreview(snapshot, 0, &oversubHint);
  m_previewEdit->setPlainText(preview);
  m_oversubHintLabel->setText(oversubHint);
  m_oversubHintLabel->setVisible(!oversubHint.isEmpty());
}

}  // namespace gridlock::ui
