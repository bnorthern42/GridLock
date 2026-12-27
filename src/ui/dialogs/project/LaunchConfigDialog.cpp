/**
 * @file LaunchConfigDialog.cpp
 * @brief UI construction and layout of the unified Run / Debug Configurations hub.
 */

#include "LaunchConfigDialog.hpp"

#include "../../../core/execution/ExecutionTargetRegistry.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "../../../core/project/providers/BuildSystemRegistry.hpp"
#include "../../utils/FileDialogHelper.hpp"
#include "BeforeLaunchStepsWidget.hpp"
#include "ContainerTargetSettingsWidget.hpp"
#include "EnvVarsEditorWidget.hpp"
#include "ExecutionTargetSettingsWidget.hpp"
#include "LxdLxcTargetSettingsWidget.hpp"
#include "MakeAutotoolsProviderSettingsWidget.hpp"
#include "NativeProviderSettingsWidget.hpp"
#include "ProjectDialogStyle.hpp"
#include "RemoteTargetSettingsWidget.hpp"
#include "RunConfigParallelSections.hpp"
#include "ToolchainProviderSettingsWidget.hpp"
#include "WorkspaceTrustBannerWidget.hpp"

#include <algorithm>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidgetAction>

namespace gridlock::ui {

namespace {

QToolButton* makeSectionToggle(const QString& title, const QString& objName, bool expanded, QWidget* parent) {
  auto* btn = new QToolButton(parent);
  btn->setObjectName(objName);
  btn->setAccessibleName(title);
  btn->setText(title);
  btn->setCheckable(true);
  btn->setChecked(expanded);
  btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  btn->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
  btn->setAutoRaise(true);
  btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  return btn;
}

void bindCollapsibleSection(QToolButton* toggle, QWidget* content) {
  content->setVisible(toggle->isChecked());
  QObject::connect(toggle, &QToolButton::toggled, content, [toggle, content](bool on) {
    toggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
    content->setVisible(on);
  });
}

QScrollArea* wrapInTabScrollArea(const QString& objName, QWidget* content, QWidget* parent) {
  auto* scroll = new QScrollArea(parent);
  scroll->setObjectName(objName);
  scroll->setWidgetResizable(true);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidget(content);
  return scroll;
}

}  // namespace

LaunchConfigDialog::LaunchConfigDialog(const QString& workspacePath,
                                       QWidget* parent,
                                       const QString& initialProviderId,
                                       const QString& targetPath)
    : QDialog(parent),
      m_workspacePath(workspacePath.trimmed()),
      m_targetPath(targetPath.trimmed()) {
  setObjectName(QStringLiteral("LaunchConfigDialog"));
  setWindowTitle(tr("Run / Debug Configurations"));

  int minW = 760, minH = 500;
  int targetW = 1040, targetH = 680;
  if (QGuiApplication::platformName() != QStringLiteral("offscreen")) {
    if (const QScreen* scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
      const QRect avail = scr->availableGeometry();
      if (avail.width() > 0 && avail.height() > 0) {
        minW = (std::min)(minW, (std::max)(600, avail.width() - 40));
        minH = (std::min)(minH, (std::max)(420, avail.height() - 40));
        targetW = (std::min)(targetW, (std::max)(minW, avail.width() - 40));
        targetH = (std::min)(targetH, (std::max)(minH, avail.height() - 40));
      }
    }
  }
  setMinimumSize(minW, minH);
  resize(targetW, targetH);

  m_templates = core::buildLaunchConfigTemplates(core::BuildSystemRegistry::instance());
  setupUi(parent);
  applyDialogStyle();
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
          this, [this](bool) { applyDialogStyle(); });
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeChanged,
          this, [this](const QString&) { applyDialogStyle(); });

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
    m_selectedIndex = activeRow;
    selectConfigIndexInTree(activeRow);
    loadCurrentSelectionToForm();
  }

  if (!initialProviderId.trimmed().isEmpty()) {
    selectOrCreateProviderConfig(initialProviderId.trimmed().toLower());
  }
  syncTrustStateAcrossProviders();
}

void LaunchConfigDialog::applyDialogStyle() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QString uiPt = QString::number(gridlock::core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
  const QString selBg = pal.accentHex.isEmpty() ? pal.selectionBgHex : pal.accentHex;
  const QColor bgCol(selBg);
  const bool lightBg = bgCol.isValid() && (0.2126 * bgCol.redF() + 0.7152 * bgCol.greenF() + 0.0722 * bgCol.blueF() > 0.45);
  const QString selFg = lightBg ? QStringLiteral("#111111") : QStringLiteral("#ffffff");
  setStyleSheet(
      workstationDialogStyleSheet() +
      QStringLiteral(
          "QTreeWidget#launchConfigTree { background-color: %1; color: %2; selection-background-color: %4; "
          "selection-color: %5; border: 1px solid %3; border-radius: 4px; font-size: %6pt; padding: 4px; outline: none; }"
          "QTreeWidget#launchConfigTree:focus { border: 1.5px solid %8; outline: none; }"
          "QTreeWidget#launchConfigTree::item { padding: 4px 6px; border-radius: 3px; }"
          "QTreeWidget#launchConfigTree::item:selected, "
          "QTreeWidget#launchConfigTree::item:selected:focus, "
          "QTreeWidget#launchConfigTree::item:selected:active, "
          "QTreeWidget#launchConfigTree::item:selected:!active { background-color: %4; color: %5; font-weight: 600; }"
          "QFrame#launchConfigTrustBanner { background-color: %7; border: 1px solid %9; border-radius: 4px; }"
          "QLabel#launchConfigStatusLabel[isError=\"true\"] { color: %10; font-weight: 600; }"
          "QPushButton#launchConfigOkBtn { background-color: %4; color: %5; border: 1px solid %4; font-weight: 600; }"
          "QPushButton#launchConfigOkBtn:hover { background-color: %4; color: %5; border: 1px solid %2; }"
          "QPushButton#launchConfigOkBtn:focus { border: 1.5px solid %2; outline: none; }"
          "QToolButton#launchConfigHpcToggle, QToolButton#launchConfigBeforeLaunchToggle { font-weight: 600; text-align: left; "
          "padding: 5px 8px; background-color: %7; color: %2; border: 1px solid %3; border-radius: 4px; }"
          "QToolButton#launchConfigHpcToggle:checked, QToolButton#launchConfigBeforeLaunchToggle:checked { background-color: %7; color: %2; border: 1px solid %3; }"
          "QToolButton#launchConfigHpcToggle:focus, QToolButton#launchConfigBeforeLaunchToggle:focus { border: 1.5px solid %8; outline: none; }")
          .arg(pal.inputHex, pal.textHex, pal.borderHex, selBg, selFg, uiPt,
               pal.surfaceHex, pal.accentHex, pal.warningHex, pal.errorHex));
  if (m_parallelSections) m_parallelSections->applyThemeStyle();
}

void LaunchConfigDialog::setupUi(QWidget* parent) {
  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(12, 10, 12, 10);
  rootLayout->setSpacing(8);

  auto* splitter = new QSplitter(Qt::Horizontal, this);
  splitter->setChildrenCollapsible(false);

  // --- Left Sidebar: mini-toolbar (+, Templates, -, Duplicate) + filter + configuration list ---
  auto* leftPane = new QWidget(splitter);
  leftPane->setObjectName(QStringLiteral("launchConfigLeftPane"));
  leftPane->setMinimumWidth((std::max)(220, fontMetrics().horizontalAdvance(tr("Configurations")) + 140));
  leftPane->setMaximumWidth(QWIDGETSIZE_MAX);
  auto* leftLayout = new QVBoxLayout(leftPane);
  leftLayout->setContentsMargins(0, 0, 6, 0);
  leftLayout->setSpacing(6);

  auto* listTitle = new QLabel(tr("Configurations"), leftPane);
  listTitle->setStyleSheet(QStringLiteral("font-weight: 600;"));
  leftLayout->addWidget(listTitle);

  auto* topBar = new QHBoxLayout();
  topBar->setSpacing(4);
  m_addBtn = new QPushButton(tr("+"), leftPane);
  m_addBtn->setObjectName(QStringLiteral("launchConfigAddBtn"));
  m_addBtn->setAccessibleName(tr("Add configuration"));
  m_addBtn->setToolTip(tr("Add a new configuration"));
  m_addBtn->setAutoDefault(false);
  configureFontScaledCompactButton(m_addBtn);

  m_templateMenuBtn = new QToolButton(leftPane);
  m_templateMenuBtn->setObjectName(QStringLiteral("launchConfigTemplateMenuBtn"));
  m_templateMenuBtn->setAccessibleName(tr("Add configuration from template"));
  m_templateMenuBtn->setText(tr("+ Template"));
  m_templateMenuBtn->setPopupMode(QToolButton::InstantPopup);
  m_templateMenuBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);

  m_dupBtn = new QPushButton(tr("Duplicate"), leftPane);
  m_dupBtn->setObjectName(QStringLiteral("launchConfigDuplicateBtn"));
  m_dupBtn->setAccessibleName(tr("Duplicate selected configuration"));
  m_dupBtn->setToolTip(tr("Duplicate selected configuration"));
  m_dupBtn->setAutoDefault(false);

  m_removeBtn = new QPushButton(tr("-"), leftPane);
  m_removeBtn->setObjectName(QStringLiteral("launchConfigRemoveBtn"));
  m_removeBtn->setAccessibleName(tr("Remove selected configuration"));
  m_removeBtn->setToolTip(tr("Remove selected configuration"));
  m_removeBtn->setAutoDefault(false);
  configureFontScaledCompactButton(m_removeBtn);

  topBar->addWidget(m_addBtn);
  topBar->addWidget(m_templateMenuBtn, 1);
  topBar->addWidget(m_dupBtn);
  topBar->addWidget(m_removeBtn);
  leftLayout->addLayout(topBar);

  setupTemplatePickerMenu();

  m_configFilterEdit = new QLineEdit(leftPane);
  m_configFilterEdit->setObjectName(QStringLiteral("launchConfigFilterEdit"));
  m_configFilterEdit->setAccessibleName(tr("Filter configurations"));
  m_configFilterEdit->setPlaceholderText(tr("Filter configurations..."));
  m_configFilterEdit->setClearButtonEnabled(true);
  leftLayout->addWidget(m_configFilterEdit);

  m_configTree = new QTreeWidget(leftPane);
  m_configTree->setObjectName(QStringLiteral("launchConfigTree"));
  m_configTree->setAccessibleName(tr("Run and Debug configurations tree"));
  m_configTree->setHeaderHidden(true);
  m_configTree->setRootIsDecorated(true);
  m_configTree->setIndentation(14);
  m_configTree->setUniformRowHeights(true);
  m_configTree->setExpandsOnDoubleClick(true);
  m_configTree->setSelectionMode(QAbstractItemView::SingleSelection);
  leftLayout->addWidget(m_configTree, 1);

  // --- Right Pane: Fixed trust banner + Name/Type header + Compact Section Tabs ---
  auto* rightPane = new QWidget(splitter);
  rightPane->setObjectName(QStringLiteral("launchConfigRightPane"));
  rightPane->setMinimumWidth(0);
  auto* rightLayout = new QVBoxLayout(rightPane);
  rightLayout->setContentsMargins(6, 2, 4, 2);
  rightLayout->setSpacing(6);

  // Shared Untrusted Workspace Banner across all providers.
  m_trustBanner = new WorkspaceTrustBannerWidget(rightPane);
  m_trustBanner->setWorkspaceRoot(m_workspacePath);
  rightLayout->addWidget(m_trustBanner);

  // Fixed compact header: Name + Type (always visible across tabs)
  auto* headerForm = new QFormLayout();
  headerForm->setContentsMargins(2, 0, 2, 0);
  headerForm->setSpacing(4);
  auto* nameBox = new QWidget(rightPane);
  auto* nameVBox = new QVBoxLayout(nameBox);
  nameVBox->setContentsMargins(0, 0, 0, 0);
  nameVBox->setSpacing(2);
  auto* nameTypeRow = new QHBoxLayout();
  nameTypeRow->setSpacing(8);
  m_nameEdit = new QLineEdit(nameBox);
  m_nameEdit->setObjectName(QStringLiteral("launchConfigNameEdit"));
  m_nameEdit->setAccessibleName(tr("Configuration name"));
  m_providerCombo = new QComboBox(nameBox);
  m_providerCombo->setObjectName(QStringLiteral("launchConfigProviderCombo"));
  m_providerCombo->setAccessibleName(tr("Build provider and configuration type"));
  populateProviderCombo();
  nameTypeRow->addWidget(m_nameEdit, 3);
  nameTypeRow->addWidget(new QLabel(tr("Type:"), nameBox));
  nameTypeRow->addWidget(m_providerCombo, 2);
  m_nameHintLabel = createInlineValidationHintLabel(
      QStringLiteral("launchConfigNameValidationHint"), nameBox);
  nameVBox->addLayout(nameTypeRow);
  nameVBox->addWidget(m_nameHintLabel);
  headerForm->addRow(tr("Name:"), nameBox);
  rightLayout->addLayout(headerForm);

  // Compact Tab Widget organizing General, Build, Parallel Runtime, Execution Target, Instrumentation
  m_sectionTabs = new QTabWidget(rightPane);
  m_sectionTabs->setObjectName(QStringLiteral("launchConfigSectionTabs"));
  m_sectionTabs->setAccessibleName(tr("Configuration Sections"));
  m_sectionTabs->setDocumentMode(false);

  // Tab 1: General (Target, Args, WorkDir, Run On, Environment Variables)
  auto* generalBody = new QWidget(m_sectionTabs);
  auto* generalForm = new QFormLayout(generalBody);
  generalForm->setContentsMargins(10, 10, 10, 8);
  generalForm->setSpacing(6);

  m_targetCombo = new QComboBox(generalBody);
  m_targetCombo->setObjectName(QStringLiteral("launchConfigTargetCombo"));
  m_targetCombo->setAccessibleName(tr("Target binary or source"));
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
  m_targetBrowseBtn = new QPushButton(tr("Browse..."), generalBody);
  m_targetBrowseBtn->setObjectName(QStringLiteral("launchConfigTargetBrowseBtn"));
  m_targetBrowseBtn->setAccessibleName(tr("Browse Target Executable"));
  m_targetBrowseBtn->setAutoDefault(false);
  auto* targetRow = new QHBoxLayout();
  targetRow->setSpacing(6);
  targetRow->addWidget(m_targetCombo, 1);
  targetRow->addWidget(m_targetBrowseBtn);
  generalForm->addRow(tr("Target Binary / Source:"), targetRow);

  m_argsEdit = new QLineEdit(generalBody);
  m_argsEdit->setObjectName(QStringLiteral("launchConfigArgsEdit"));
  m_argsEdit->setAccessibleName(tr("Program Arguments"));
  m_argsEdit->setPlaceholderText(tr("e.g., --mesh fine.msh --tol 1e-6"));
  generalForm->addRow(tr("Program Arguments:"), m_argsEdit);

  m_workDirEdit = new QLineEdit(generalBody);
  m_workDirEdit->setObjectName(QStringLiteral("launchConfigWorkDirEdit"));
  m_workDirEdit->setAccessibleName(tr("Working Directory"));
  m_workDirBrowseBtn = new QPushButton(tr("Browse..."), generalBody);
  m_workDirBrowseBtn->setObjectName(QStringLiteral("launchConfigWorkDirBrowseBtn"));
  m_workDirBrowseBtn->setAccessibleName(tr("Browse Working Directory"));
  m_workDirBrowseBtn->setAutoDefault(false);
  auto* wdRow = new QHBoxLayout();
  wdRow->setSpacing(6);
  wdRow->addWidget(m_workDirEdit, 1);
  wdRow->addWidget(m_workDirBrowseBtn);
  generalForm->addRow(tr("Working Directory:"), wdRow);

  m_execTargetCombo = new QComboBox(generalBody);
  m_execTargetCombo->setObjectName(QStringLiteral("launchConfigExecutionTargetCombo"));
  m_execTargetCombo->setAccessibleName(tr("Execution target (Run On)"));
  populateExecutionTargetCombo();
  generalForm->addRow(tr("Run On:"), m_execTargetCombo);

  m_envEditor = new EnvVarsEditorWidget(generalBody);
  m_envEditor->setMaximumHeight(160);
  generalForm->addRow(tr("Environment Variables:"), m_envEditor);
  m_tabGeneral = wrapInTabScrollArea(QStringLiteral("launchConfigTabGeneral"), generalBody, m_sectionTabs);
  m_sectionTabs->addTab(m_tabGeneral, tr("General"));

  // Tab 2: Build (dynamic per provider)
  auto* buildBody = new QWidget(m_sectionTabs);
  auto* buildBodyLay = new QVBoxLayout(buildBody);
  buildBodyLay->setContentsMargins(10, 8, 10, 8);
  buildBodyLay->setSpacing(6);
  m_buildSettingsSection = new QWidget(buildBody);
  m_buildSettingsSection->setObjectName(QStringLiteral("launchConfigBuildSettingsSection"));
  auto* buildSecLay = new QVBoxLayout(m_buildSettingsSection);
  buildSecLay->setContentsMargins(0, 0, 0, 0);
  m_providerStack = new QStackedWidget(m_buildSettingsSection);
  m_providerStack->setObjectName(QStringLiteral("launchConfigProviderStack"));
  m_providerStack->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_nativeSettings = new NativeProviderSettingsWidget(m_providerStack);
  m_toolchainSettings = new ToolchainProviderSettingsWidget(m_workspacePath, m_targetPath, m_providerStack);
  m_makeAutotoolsSettings = new MakeAutotoolsProviderSettingsWidget(m_workspacePath, m_targetPath, m_providerStack);
  m_providerStack->addWidget(m_nativeSettings);
  m_providerStack->addWidget(m_toolchainSettings);
  m_providerStack->addWidget(m_makeAutotoolsSettings);
  buildSecLay->addWidget(m_providerStack);
  buildBodyLay->addWidget(m_buildSettingsSection);
  buildBodyLay->addStretch(1);
  m_tabBuild = wrapInTabScrollArea(QStringLiteral("launchConfigTabBuild"), buildBody, m_sectionTabs);
  m_sectionTabs->addTab(m_tabBuild, tr("Build"));

  // Tab 3: Parallel Runtime (contextual: visible for MPI / OpenMP / Hybrid / Pthreads)
  auto* parallelBody = new QWidget(m_sectionTabs);
  auto* parallelBodyLay = new QVBoxLayout(parallelBody);
  parallelBodyLay->setContentsMargins(10, 8, 10, 8);
  parallelBodyLay->setSpacing(6);
  m_parallelSections = new RunConfigParallelSections(parallelBody);
  parallelBodyLay->addWidget(m_parallelSections);
  parallelBodyLay->addStretch(1);
  m_tabParallel = wrapInTabScrollArea(QStringLiteral("launchConfigTabParallel"), parallelBody, m_sectionTabs);
  m_sectionTabs->addTab(m_tabParallel, tr("Parallel Runtime"));

  // Tab 4: Execution Target (contextual: visible when Run On != Local Host)
  auto* execBody = new QWidget(m_sectionTabs);
  auto* execBodyLay = new QVBoxLayout(execBody);
  execBodyLay->setContentsMargins(10, 8, 10, 8);
  execBodyLay->setSpacing(6);
  auto* execGroup = new QFrame(execBody);
  execGroup->setObjectName(QStringLiteral("launchConfigExecTargetGroup"));
  execGroup->setFrameShape(QFrame::NoFrame);
  auto* execGroupLay = new QVBoxLayout(execGroup);
  execGroupLay->setContentsMargins(0, 0, 0, 0);
  execGroupLay->setSpacing(4);
  m_execTargetStack = new QStackedWidget(execGroup);
  m_execTargetStack->setObjectName(QStringLiteral("launchConfigExecTargetStack"));
  auto& execReg = core::execution::ExecutionTargetRegistry::instance();
  execReg.registerWidgetFactory(QStringLiteral("container"), [](QWidget* p) -> QWidget* {
    return new ContainerTargetSettingsWidget(p);
  });
  execReg.registerWidgetFactory(QStringLiteral("lxd_lxc"), [](QWidget* p) -> QWidget* {
    return new LxdLxcTargetSettingsWidget(p);
  });
  execReg.registerWidgetFactory(QStringLiteral("remote"), [](QWidget* p) -> QWidget* {
    return new RemoteTargetSettingsWidget(p);
  });
  for (const auto& prov : execReg.providers()) {
    if (!prov) continue;
    QWidget* rawWidget = execReg.createSettingsWidget(prov->id(), m_execTargetStack);
    if (auto* tw = qobject_cast<ExecutionTargetSettingsWidget*>(rawWidget)) {
      tw->setWorkspaceRoot(m_workspacePath);
      m_execTargetStack->addWidget(tw);
      m_execTargetWidgets.insert(prov->id().trimmed().toLower(), tw);
      connect(tw, &ExecutionTargetSettingsWidget::beforeLaunchHintChanged, this,
              &LaunchConfigDialog::syncTargetBeforeLaunchSteps);
      connect(tw, &ExecutionTargetSettingsWidget::statusMessageChanged, this,
              &LaunchConfigDialog::showStatusMessage);
    } else if (rawWidget) {
      m_execTargetStack->addWidget(rawWidget);
    }
  }
  execGroupLay->addWidget(m_execTargetStack);
  m_execTargetGroup = execGroup;
  m_execTargetGroup->setVisible(false);
  execBodyLay->addWidget(execGroup);
  execBodyLay->addStretch(1);
  m_tabExecTarget = wrapInTabScrollArea(QStringLiteral("launchConfigTabExecTarget"), execBody, m_sectionTabs);
  m_sectionTabs->addTab(m_tabExecTarget, tr("Execution Target"));

  // Tab 5: Instrumentation & Before Launch (collapsible drawers, collapsed by default)
  auto* instBody = new QWidget(m_sectionTabs);
  auto* instBodyLay = new QVBoxLayout(instBody);
  instBodyLay->setContentsMargins(10, 8, 10, 8);
  instBodyLay->setSpacing(8);

  auto* hpcGroup = new QFrame(instBody);
  hpcGroup->setFrameShape(QFrame::StyledPanel);
  auto* hpcGroupLay = new QVBoxLayout(hpcGroup);
  hpcGroupLay->setContentsMargins(8, 6, 8, 8);
  hpcGroupLay->setSpacing(4);
  m_hpcToggle = makeSectionToggle(tr("HPC & Instrumentation (MPI / Threads / Replay)"),
                                  QStringLiteral("launchConfigHpcToggle"), false, hpcGroup);
  hpcGroupLay->addWidget(m_hpcToggle);

  m_hpcSection = new QWidget(hpcGroup);
  m_hpcSection->setObjectName(QStringLiteral("launchConfigHpcSection"));
  auto* hpcForm = new QFormLayout(m_hpcSection);
  hpcForm->setContentsMargins(2, 4, 2, 2);
  hpcForm->setSpacing(6);

  m_hpcMpiRowLabel = new QLabel(tr("MPI Ranks (-np):"), m_hpcSection);
  m_hpcMpiRowLabel->setObjectName(QStringLiteral("launchConfigHpcMpiRowLabel"));
  m_hpcMpiRowWidget = new QWidget(m_hpcSection);
  m_hpcMpiRowWidget->setObjectName(QStringLiteral("launchConfigHpcMpiRowWidget"));
  auto* mpiRow = new QHBoxLayout(m_hpcMpiRowWidget);
  mpiRow->setContentsMargins(0, 0, 0, 0);
  mpiRow->setSpacing(6);
  m_ranksSpin = new QSpinBox(m_hpcMpiRowWidget);
  m_ranksSpin->setObjectName(QStringLiteral("launchConfigRanksSpin"));
  m_ranksSpin->setAccessibleName(tr("MPI Rank Count"));
  m_ranksSpin->setRange(1, gridlock::core::mpi::kMaxMpiRanks);
  m_mpiArgsEdit = new QLineEdit(m_hpcMpiRowWidget);
  m_mpiArgsEdit->setObjectName(QStringLiteral("launchConfigMpiArgsEdit"));
  m_mpiArgsEdit->setAccessibleName(tr("MPI Launcher Arguments"));
  m_mpiArgsEdit->setPlaceholderText(tr("e.g., --oversubscribe --bind-to core"));
  mpiRow->addWidget(m_ranksSpin);
  mpiRow->addWidget(new QLabel(tr("MPI Args:"), m_hpcMpiRowWidget));
  mpiRow->addWidget(m_mpiArgsEdit, 1);
  hpcForm->addRow(m_hpcMpiRowLabel, m_hpcMpiRowWidget);

  m_pmpiSidecarCheck = new QCheckBox(
      tr("Preload MPI Message Queue & Request Inspector (libgridlock_pmpi.so)"), m_hpcSection);
  m_pmpiSidecarCheck->setObjectName(QStringLiteral("launchConfigPmpiSidecarCheck"));
  m_pmpiSidecarCheck->setAccessibleName(tr("Preload MPI Message Queue Sidecar"));
  hpcForm->addRow(tr("MPI Queue Sidecar:"), m_pmpiSidecarCheck);

  m_pthreadTraceCheck = new QCheckBox(
      tr("Enable pthread contention tracing (libgridlock_pthread.so)"), m_hpcSection);
  m_pthreadTraceCheck->setObjectName(QStringLiteral("launchConfigPthreadTraceCheck"));
  m_pthreadTraceCheck->setAccessibleName(tr("Enable Pthread Contention Tracing"));
  hpcForm->addRow(tr("OS Thread Tracing:"), m_pthreadTraceCheck);

  m_replayModeCombo = new QComboBox(m_hpcSection);
  m_replayModeCombo->setObjectName(QStringLiteral("launchConfigReplayModeCombo"));
  m_replayModeCombo->setAccessibleName(tr("MPI Wildcard Replay Mode"));
  m_replayModeCombo->addItem(tr("Off"), QStringLiteral("off"));
  m_replayModeCombo->addItem(tr("Record Wildcards (.gridlock/mpi_replay_rank_*.bin)"), QStringLiteral("record"));
  m_replayModeCombo->addItem(tr("Deterministic Replay"), QStringLiteral("replay"));
  hpcForm->addRow(tr("Wildcard Replay:"), m_replayModeCombo);

  hpcGroupLay->addWidget(m_hpcSection);
  bindCollapsibleSection(m_hpcToggle, m_hpcSection);
  instBodyLay->addWidget(hpcGroup);

  auto* beforeGroup = new QFrame(instBody);
  beforeGroup->setFrameShape(QFrame::StyledPanel);
  auto* beforeGroupLay = new QVBoxLayout(beforeGroup);
  beforeGroupLay->setContentsMargins(8, 6, 8, 8);
  beforeGroupLay->setSpacing(4);
  m_beforeLaunchToggle = makeSectionToggle(tr("Before Launch Pipeline"),
                                           QStringLiteral("launchConfigBeforeLaunchToggle"), false, beforeGroup);
  beforeGroupLay->addWidget(m_beforeLaunchToggle);
  m_beforeLaunchWidget = new BeforeLaunchStepsWidget(beforeGroup);
  beforeGroupLay->addWidget(m_beforeLaunchWidget);
  bindCollapsibleSection(m_beforeLaunchToggle, m_beforeLaunchWidget);
  instBodyLay->addWidget(beforeGroup);
  instBodyLay->addStretch(1);

  m_tabInstrumentation =
      wrapInTabScrollArea(QStringLiteral("launchConfigTabInstrumentation"), instBody, m_sectionTabs);
  m_sectionTabs->addTab(m_tabInstrumentation, tr("Instrumentation && Before Launch"));

  rightLayout->addWidget(m_sectionTabs, 1);

  splitter->addWidget(leftPane);
  splitter->addWidget(rightPane);
  splitter->setStretchFactor(0, 0);
  splitter->setStretchFactor(1, 1);
  splitter->setSizes({255, 785});
  rootLayout->addWidget(splitter, 1);

  // --- Consistent Footer: Status + inline Undo | Debug | Run (dropdown) | OK / Cancel / Apply ---
  auto* footerRow = new QHBoxLayout();
  footerRow->setSpacing(8);
  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("launchConfigStatusLabel"));
  m_statusLabel->setWordWrap(true);
  footerRow->addWidget(m_statusLabel, 1);

  m_undoDeleteBtn = new QPushButton(tr("Undo"), this);
  m_undoDeleteBtn->setObjectName(QStringLiteral("launchConfigUndoDeleteBtn"));
  m_undoDeleteBtn->setAccessibleName(tr("Undo Delete Configuration"));
  m_undoDeleteBtn->setToolTip(tr("Restore the most recently removed configuration"));
  m_undoDeleteBtn->setAutoDefault(false);
  m_undoDeleteBtn->setVisible(false);
  footerRow->addWidget(m_undoDeleteBtn);

  m_debugBtn = new QPushButton(tr("Debug"), this);
  m_debugBtn->setObjectName(QStringLiteral("launchConfigDebugBtn"));
  m_debugBtn->setAccessibleName(tr("Debug selected configuration"));
  m_debugBtn->setToolTip(tr("Save and start debugging the selected configuration"));
  m_debugBtn->setAutoDefault(false);
  m_debugBtn->setDefault(false);
  footerRow->addWidget(m_debugBtn);

  m_runBtn = new QToolButton(this);
  m_runBtn->setObjectName(QStringLiteral("launchConfigRunBtn"));
  m_runBtn->setAccessibleName(tr("Run selected configuration"));
  m_runBtn->setText(tr("Run"));
  m_runBtn->setPopupMode(QToolButton::MenuButtonPopup);
  m_runBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
  auto* runMenu = new QMenu(m_runBtn);
  runMenu->setObjectName(QStringLiteral("launchConfigRunModeMenu"));
  QAction* runAct = runMenu->addAction(tr("Run without Debugger"));
  runAct->setObjectName(QStringLiteral("actionLaunchConfigRun"));
  QAction* dbgAct = runMenu->addAction(tr("Debug"));
  dbgAct->setObjectName(QStringLiteral("actionLaunchConfigDebug"));
  QAction* buildAct = runMenu->addAction(tr("Build Only"));
  buildAct->setObjectName(QStringLiteral("actionLaunchConfigBuildOnly"));
  m_runBtn->setMenu(runMenu);
  footerRow->addWidget(m_runBtn);

  auto* buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);
  buttons->setObjectName(QStringLiteral("launchConfigButtonBox"));
  m_okBtn = buttons->button(QDialogButtonBox::Ok);
  if (m_okBtn) {
    m_okBtn->setObjectName(QStringLiteral("launchConfigOkBtn"));
    m_okBtn->setAccessibleName(tr("Save and close Run and Debug Configurations"));
    m_okBtn->setDefault(true);
    m_okBtn->setAutoDefault(true);
  }
  if (auto* cancelBtn = buttons->button(QDialogButtonBox::Cancel)) {
    cancelBtn->setAutoDefault(false);
    cancelBtn->setDefault(false);
  }
  m_applyBtn = buttons->button(QDialogButtonBox::Apply);
  if (m_applyBtn) {
    m_applyBtn->setObjectName(QStringLiteral("launchConfigApplyBtn"));
    m_applyBtn->setAccessibleName(tr("Apply launch configuration changes"));
    m_applyBtn->setAutoDefault(false);
    m_applyBtn->setDefault(false);
  }
  footerRow->addWidget(buttons);
  rootLayout->addLayout(footerRow);

  // Signal wiring
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  if (m_applyBtn) {
    connect(m_applyBtn, &QPushButton::clicked, this, [this]() {
      persistAllChanges();
      showStatusMessage(tr("Saved configuration settings to .gridlock/settings.toml."));
    });
  }
  connect(m_undoDeleteBtn, &QPushButton::clicked, this, &LaunchConfigDialog::undoRemoveConfiguration);
  connect(m_debugBtn, &QPushButton::clicked, this, [this]() { triggerFooterAction(LaunchDialogAction::Debug); });
  connect(m_runBtn, &QToolButton::clicked, this, [this]() { triggerFooterAction(LaunchDialogAction::Run); });
  connect(runAct, &QAction::triggered, this, [this]() { triggerFooterAction(LaunchDialogAction::Run); });
  connect(dbgAct, &QAction::triggered, this, [this]() { triggerFooterAction(LaunchDialogAction::Debug); });
  connect(buildAct, &QAction::triggered, this, [this]() { triggerFooterAction(LaunchDialogAction::BuildOnly); });

  connect(m_configTree, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
            if (m_loadingForm || !current) return;
            const int idx = current->data(0, Qt::UserRole + 1).toInt();
            if (idx < 0 || idx >= m_configs.size()) return;
            commitFormToSelected();
            m_selectedIndex = idx;
            loadCurrentSelectionToForm();
          });
  connect(m_configTree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) {
    if (item && item->parent() == nullptr) {
      m_groupCollapsedState.insert(item->text(0), true);
    }
  });
  connect(m_configTree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
    if (item && item->parent() == nullptr) {
      m_groupCollapsedState.insert(item->text(0), false);
    }
  });
  connect(m_addBtn, &QPushButton::clicked, this, &LaunchConfigDialog::addNewConfiguration);
  connect(m_dupBtn, &QPushButton::clicked, this, &LaunchConfigDialog::duplicateSelectedConfiguration);
  connect(m_removeBtn, &QPushButton::clicked, this, &LaunchConfigDialog::removeSelectedConfiguration);
  connect(m_configFilterEdit, &QLineEdit::textChanged, this, &LaunchConfigDialog::applyConfigListFilter);
  connect(m_nameEdit, &QLineEdit::textChanged, this, [this](const QString& txt) {
    updateNameValidationHint();
    if (m_loadingForm || m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
    m_configs[m_selectedIndex].name = txt.trimmed().isEmpty() ? tr("Unnamed") : txt.trimmed();
    if (QTreeWidgetItem* item = treeItemForConfigIndex(m_selectedIndex)) {
      const QString badge = core::providerDisplayBadge(m_configs.at(m_selectedIndex).providerId);
      item->setText(0, QStringLiteral("[%1] %2").arg(badge, m_configs.at(m_selectedIndex).name));
    }
  });
  connect(m_providerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (m_loadingForm || idx < 0 || m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
    const QString pid = m_providerCombo->itemData(idx).toString().trimmed().toLower();
    m_configs[m_selectedIndex].providerId = pid.isEmpty() ? QStringLiteral("native") : pid;
    const auto mode = core::LaunchConfigParallel::modeFromProviderId(m_configs.at(m_selectedIndex).providerId);
    m_configs[m_selectedIndex].parallel.mode = mode;
    if (m_parallelSections) {
      m_parallelSections->setMode(mode);
    }
    syncHpcMpiRowVisibility(mode);
    syncActiveProviderPage(m_configs.at(m_selectedIndex).providerId);
    syncContextualTabs(mode != core::ParallelRuntimeMode::None, false);
    refreshParallelPreview();
    refreshListLabels();
    selectConfigIndexInTree(m_selectedIndex);
  });
  if (m_parallelSections) {
    connect(m_parallelSections, &RunConfigParallelSections::ranksChanged, this, [this](int r) {
      if (m_loadingForm || !m_ranksSpin) return;
      const QSignalBlocker b(m_ranksSpin);
      m_ranksSpin->setValue(r);
    });
    connect(m_parallelSections, &RunConfigParallelSections::mpiArgsChanged, this, [this](const QString& a) {
      if (m_loadingForm || !m_mpiArgsEdit) return;
      const QSignalBlocker b(m_mpiArgsEdit);
      m_mpiArgsEdit->setText(a);
    });
    connect(m_parallelSections, &RunConfigParallelSections::settingsChanged, this,
            &LaunchConfigDialog::refreshParallelPreview);
  }
  connect(m_ranksSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int r) {
    if (m_loadingForm) return;
    if (m_parallelSections) m_parallelSections->setRanksMirrored(r);
    refreshParallelPreview();
  });
  connect(m_mpiArgsEdit, &QLineEdit::textChanged, this, [this](const QString& a) {
    if (m_loadingForm) return;
    if (m_parallelSections) m_parallelSections->setMpiArgsMirrored(a);
    refreshParallelPreview();
  });
  connect(m_targetCombo, &QComboBox::currentTextChanged, this, [this]() {
    if (!m_loadingForm) refreshParallelPreview();
  });
  connect(m_argsEdit, &QLineEdit::textChanged, this, [this]() {
    if (!m_loadingForm) refreshParallelPreview();
  });
  connect(m_envEditor, &EnvVarsEditorWidget::environmentChanged, this, [this]() {
    if (!m_loadingForm) refreshParallelPreview();
  });
  connect(m_execTargetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (m_loadingForm || idx < 0 || m_selectedIndex < 0 || m_selectedIndex >= m_configs.size()) return;
    const QString tid = m_execTargetCombo->itemData(idx).toString().trimmed().toLower();
    const QString effectiveTid = tid.isEmpty() ? QStringLiteral("local") : tid;
    m_configs[m_selectedIndex].executionTarget.targetId = effectiveTid;
    syncActiveExecutionTargetPage(effectiveTid);
    syncContextualTabs(false, effectiveTid != QLatin1String("local"));
    syncTargetBeforeLaunchSteps();
  });
  connect(m_replayModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
    if (!m_loadingForm && idx > 0 && m_pmpiSidecarCheck && !m_pmpiSidecarCheck->isChecked()) {
      m_pmpiSidecarCheck->setChecked(true);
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
  connect(m_trustBanner, &WorkspaceTrustBannerWidget::workspaceTrusted, this, [this](const QString& root) {
    syncTrustStateAcrossProviders();
    showStatusMessage(tr("Trusted workspace %1 in global config.toml.").arg(root));
  });
  core::ConfigManager::instance().registerWorkspaceTrustListener(
      this, [this](const QString&, bool) { syncTrustStateAcrossProviders(); });
  connect(m_toolchainSettings, &ToolchainProviderSettingsWidget::runBuildCommandRequested, this,
          [this](const core::BuildCommandSpec& spec, const QString& label, const QString& bin) {
            emit runBuildCommandRequested(spec, label, bin, false);
          });
  connect(m_toolchainSettings, &ToolchainProviderSettingsWidget::statusMessageChanged, this,
          &LaunchConfigDialog::showStatusMessage);
  connect(m_makeAutotoolsSettings, &MakeAutotoolsProviderSettingsWidget::runBuildCommandRequested, this,
          [this](const core::BuildCommandSpec& spec, const QString& label, const QString& compileDbDir) {
            emit runBuildCommandRequested(spec, label, compileDbDir, !compileDbDir.isEmpty());
          });
  connect(m_makeAutotoolsSettings, &MakeAutotoolsProviderSettingsWidget::jumpToFileLineRequested, this,
          &LaunchConfigDialog::jumpToFileLineRequested);
  connect(m_makeAutotoolsSettings, &MakeAutotoolsProviderSettingsWidget::statusMessageChanged, this,
          &LaunchConfigDialog::showStatusMessage);
}

}  // namespace gridlock::ui
